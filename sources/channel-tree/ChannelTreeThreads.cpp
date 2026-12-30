// SPDX-License-Identifier: LGPL-3.0-or-later
#include "ChannelTree.h"
#include "FollowingNavigation.h"
#include "Settings.h"
#include "backend/Account.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendUser.h"
#include "chat-area/ChatArea.h"
#include "navigation/AppNavigationService.h"
#include "options/MLOptions.h"

#include <QJsonArray>
#include <QTextDocument>
#include <QDateTime>
#include <QLocale>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QTimer>
#include <algorithm>
#include <utility>

namespace Mattermost {
namespace {
QString collapsedKey(const QString& account)
{
    return QStringLiteral("sidebar/collapsedThreads/") + QString::fromLatin1(account.toUtf8().toHex());
}

QString disabledKey(const QString& account)
{
    return QStringLiteral("sidebar/disabledThreadTrees/") + QString::fromLatin1(account.toUtf8().toHex());
}

QSet<QString> disabledChannels(const QString& account)
{
    const auto ids = MLOptions::instance()->value<QStringList>(disabledKey(account), {});
    return QSet<QString>(ids.cbegin(), ids.cend());
}

quint64 cutoff()
{
    const int days = qBound(0, MLOptions::instance()->value<int>(CHANNEL_TREE_DAYS, 7), 60);
    return QDateTime::currentMSecsSinceEpoch() - (days ? days : 60) * 86400000LL;
}

struct TreeEntry {
    QString id, author, text;
    quint64 time;
    int mentions;
    bool unread, active;
};
}

bool ChannelTree::threadTreeDisabled(const QString& account, const QString& channel) const
{
    return MLOptions::instance()->value<QStringList>(disabledKey(account), {}).contains(channel);
}

void ChannelTree::setThreadTreeEnabled(const QString& account, const QString& channel, bool enabled)
{
    auto* owner = accountForId(account);
    if (!owner || !owner->storage()->getChannelById(channel) || owner->inlineThreads(channel)) return;
    auto disabled = disabledChannels(account);
    if (enabled) disabled.remove(channel);
    else disabled.insert(channel);
    MLOptions::instance()->setValue(disabledKey(account), QStringList(disabled.values()));
    changedThreadChannels_.clear();
    threadUpdate_->start(0);
    if (threadMode_ == 1 && !threadUnreadOnly_ && !historyPaused_) historyDelay_->start(400);
}

void ChannelTree::toggleThreadBranch(const QString& account, const QString& channel)
{
    auto* owner = accountForId(account);
    if (!threadMode_ || !owner || owner->inlineThreads(channel) || sidebarDragActive) return;
    auto* options = MLOptions::instance();
    const auto key = collapsedKey(account);
    auto ids = options->value<QStringList>(key, {});
    if (!ids.removeAll(channel)) ids.append(channel);
    options->setValue(key, ids);
    if (!threadUpdate_->isActive() || !changedThreadChannels_.isEmpty())
        changedThreadChannels_.insert({account, channel});
    threadUpdate_->start(0);
}

void ChannelTree::pauseHistory()
{
    historyPaused_ = true;
    historyDelay_->stop();
    for (const auto& id : _sources.ids())
        if (auto* owner = accountForId(id))
            owner->following().requestTreeHistory({}, cutoff());
}

void ChannelTree::requestHistory()
{
    if (historyPaused_ || historyError_ || threadMode_ != 1 || threadUnreadOnly_ || !isVisible()) return;
    QHash<QString, QSet<QString>> teams;
    for (const auto& key : sidebarModel()->teamRows().keys()) {
        if (!teamRootVisible(key.first, key.second)) continue;
        auto* root = itemFromIndex(rootIndex());
        if (root && root->data(ItemKindRole).toInt() == TeamItemKind
            && root != sidebarModel()->teamRows().value(key)) continue;
        auto* owner = accountForId(key.first);
        if (!owner) continue;
        const auto disabled = disabledChannels(key.first);
        const auto& channels = owner->storage()->channels;
        for (const auto* channel : channels) {
            if (!channel || channel->delete_at || disabled.contains(channel->id)) continue;
            if (channel->type != BackendChannel::directChannel && channel->type != BackendChannel::groupChannel
                && channel->team != owner->storage()->getTeamById(key.second)) continue;
            if (!owner->inlineThreads(channel->id)) {
                teams[key.first].insert(key.second);
                break;
            }
        }
    }
    for (const auto& id : _sources.ids())
        if (auto* owner = accountForId(id))
            owner->following().requestTreeHistory(teams.value(id), cutoff());
}

void ChannelTree::setThreadFilter(int mode, bool unreadOnly)
{
    if (!threadMode_ && !mode) return;
    if (threadMode_ == mode && threadUnreadOnly_ == unreadOnly) {
        if (historyPaused_ && mode == 1 && !unreadOnly) {
            historyPaused_ = false;
            historyDelay_->start(400);
        }
        return;
    }
    changedThreadChannels_.clear();
    threadMode_ = mode;
    threadUnreadOnly_ = unreadOnly;
    pauseHistory();
    historyError_ = false;
    if (!mode) {
        for (const auto& id : _sources.ids())
            if (auto* owner = accountForId(id)) owner->following().releaseTreeHistory();
    } else if (mode == 1 && !unreadOnly) {
        historyPaused_ = false;
        historyDelay_->start(400);
    }
    threadUpdate_->start(0);
}

void ChannelTree::setThreadArea(ChatArea* area, bool select)
{
    if (!threadArea_ && !area && !threadSelected_) return;
    changedThreadChannels_.clear();
    threadArea_ = area;
    threadSelected_ = area && select;
    if (threadMode_) threadUpdate_->start(0);
}

bool ChannelTree::hasUnreadThread(const QString& account, const QString& channel) const
{
    return threadMode_ && unreadParents_.value(account).contains(channel);
}

bool ChannelTree::retainedThreadParent(const QString& account, const QString& channel) const
{
    return threadMode_ && threadSelected_ && threadArea_ && threadArea_->account()
        && threadArea_->account()->id() == account && threadArea_->getChannel().id == channel
        && !threadArea_->account()->inlineThreads(channel) && !threadTreeDisabled(account, channel);
}

bool ChannelTree::activateThread(SidebarTreeNode* row)
{
    auto* owner = accountForId(row->data(ItemAccountIdRole).toString());
    const auto channel = row->data(SidebarItem::ChannelIdRole).toString();
    const auto root = row->data(SidebarItem::ThreadIdRole).toString();
    if (!owner || channel.isEmpty() || root.isEmpty()) return false;
    if (const auto* entry = owner->following().findEntry(channel, root)) {
        const auto copy = *entry;
        openFollowingThread(*owner, copy);
        return true;
    }
    owner->navigation().openThread(channel, root);
    return true;
}

void ChannelTree::updateThreadRows()
{
    if (sidebarDragActive || renderingSidebar) {
        threadUpdate_->start(60);
        return;
    }
    auto dirty = std::exchange(changedThreadChannels_, {});
    if (dirty.isEmpty()) threadExpiry_->stop();
    const auto since = cutoff();
    quint64 next = 0;
    QHash<QString, QSet<QString>> directs;
    if (dirty.isEmpty()) {
        unreadParents_.clear();
    } else {
        directs = _sources.threadParents;
        for (const auto& key : std::as_const(dirty)) {
            unreadParents_[key.first].remove(key.second);
            directs[key.first].remove(key.second);
        }
    }
    QMap<ScopedId, QVector<TreeEntry>> groups;
    QHash<QString, QSet<QString>> folded;
    for (const auto& account : _sources.ids()) {
        auto* owner = accountForId(account);
        if (!owner || !accountVisible(account) || !threadMode_) continue;
        auto& model = owner->following();
        auto& storage = *owner->storage();
        const auto ids = MLOptions::instance()->value<QStringList>(collapsedKey(account), {});
        folded.insert(account, QSet<QString>(ids.cbegin(), ids.cend()));
        const auto disabled = disabledChannels(account);
        QHash<QString, bool> inlineMode;
        QSet<QString> seen;
        const auto add = [&](const QString& channel, const QString& root, QString author,
                             QString text, quint64 time, int mentions, bool unread, bool attachment = false) {
            if (!dirty.isEmpty() && !dirty.contains({account, channel})) return;
            if (disabled.contains(channel) || seen.contains(root)) return;
            seen.insert(root);
            if (!inlineMode.contains(channel)) inlineMode.insert(channel, owner->inlineThreads(channel));
            if (inlineMode.value(channel)) return;
            auto* parent = storage.getChannelById(channel);
            if (!parent || parent->delete_at || parent == storage.sidebarPersonalChannel()) return;
            const bool active = threadArea_ && threadArea_->account() == owner
                && threadArea_->getChannel().id == channel && threadArea_->root_id == root;
            if (const auto* post = parent->postIdToPost.value(root)) {
                if (post->isDeleted || post->delete_at) return;
                text = post->message;
                attachment = attachment || !post->files.empty()
                    || !post->props.toObject().value("attachments").toArray().isEmpty();
                author = post->user_id;
                time = std::max<quint64>(time, std::max(post->last_reply_at, post->create_at));
            }
            if (time < since && !active) return;
            if (time >= since) {
                if (!next || time < next) next = time;
                if (unread) unreadParents_[account].insert(channel);
            }
            if (((unread && time >= since) || (active && threadSelected_))
                && (parent->type == BackendChannel::directChannel || parent->type == BackendChannel::groupChannel))
                directs[account].insert(channel);
            if (!active && !unread && (threadUnreadOnly_ || threadMode_ == 2)) return;
            if (attachment && text.trimmed().isEmpty()) text = tr("Attachment");
            groups[{account, channel}].append(TreeEntry{root, author, text, time, mentions, unread, active});
        };
        for (const auto& row : model.entries()) {
            if (!row.isThread() || (row.synthetic && !model.manuallyUnread(row.channelId, row.threadId)))
                continue;
            add(row.channelId, row.threadId, row.authorId, row.message, row.lastReplyAt,
                row.unreadMentions, row.requiresAttention(), row.hasAttachment);
        }
        if (threadMode_ == 1 && !threadUnreadOnly_)
            for (const auto& row : model.treeHistory())
                add(row.channelId, row.id, row.authorId, row.message, row.lastReplyAt, 0, false, row.hasAttachment);
        if (threadArea_ && threadArea_->account() == owner)
            add(threadArea_->getChannel().id, threadArea_->root_id, {}, {}, 0, 0, false);
    }
    if (next) {
        const int interval = int(std::min<quint64>(next - since + 1, 3600000));
        if (!threadExpiry_->isActive() || threadExpiry_->remainingTime() > interval)
            threadExpiry_->start(interval);
    }
    const int scroll = verticalScrollBar()->value();
    const QSignalBlocker block(this);
    const QScopedValueRollback<bool> guard(renderingSidebar, true);
    if (_sources.threadParents != directs) {
        const auto old = _sources.threadParents;
        _sources.threadParents = directs;
        for (const auto& id : _sources.ids())
            if (old.value(id) != directs.value(id))
                _sources.reconcileDirectCategories(id, *sidebarModel(), nullptr);
        refreshMergedConversations();
    }
    SidebarTreeNode* selected = nullptr;
    const auto& parents = sidebarModel()->channelRows();
    for (auto it = parents.cbegin(); it != parents.cend(); ++it) {
        const auto& key = it.key();
        if (!dirty.isEmpty() && !dirty.contains(key)) continue;
        auto rows = groups.take(key);
        const bool fold = folded.value(key.first).contains(key.second);
        if (!fold) std::sort(rows.begin(), rows.end(), [](const TreeEntry& a, const TreeEntry& b) {
            return a.time == b.time ? a.id < b.id : a.time > b.time;
        });
        for (auto* parent : it.value()) {
            if (rows.isEmpty() && !parent->childCount()) continue;
            const auto* category = parent->parentNode();
            auto* owner = accountForId(key.first);
            const bool collapsed = owner && categoryShowsUnread(category) && categoryIsCollapsed(category)
                && !owner->conversations().conversationSearchActive();
            const auto* viewRoot = itemFromIndex(rootIndex());
            const bool admitted = category && isNodeExpanded(category)
                && (!viewRoot || viewRoot->data(ItemKindRole).toInt() != TeamItemKind
                    || category->parentNode() == viewRoot)
                && (category->data(ItemKindRole).toInt() == SidebarItem::SharedConversations
                    || teamRootVisible(key.first, parent->data(ItemTeamIdRole).toString()));
            const bool wasBranch = parent->childCount()
                && parent->childNode(0)->data(ItemKindRole).toInt() == SidebarItem::ThreadBranch;
            const bool wasSelected = currentItem() && currentItem()->parentNode() == parent;
            if (fold && admitted && !rows.isEmpty()) {
                int count = 0, unread = 0;
                bool active = false;
                for (const auto& entry : std::as_const(rows)) {
                    if (collapsed && !entry.unread && !entry.active) continue;
                    ++count;
                    unread += entry.unread;
                    active |= entry.active;
                }
                if (count) {
                    if (wasSelected) projectSelection(parent);
                    if (!wasBranch) parent->truncateChildren(0);
                    auto* branch = wasBranch ? parent->childNode(0) : new SidebarTreeNode;
                    branch->setFlags(Qt::ItemIsEnabled);
                    branch->setData(ItemKindRole, SidebarItem::ThreadBranch);
                    branch->setData(ItemAccountIdRole, key.first);
                    branch->setData(ItemChannelIdRole, key.second);
                    branch->setData(ItemUnreadRole, unread > 0);
                    const auto tip = tr("Expand threads (%1 total, %2 unread)").arg(count).arg(unread);
                    branch->setData(Qt::ToolTipRole, tip);
                    branch->setData(Qt::AccessibleTextRole, tip);
                    if (!wasBranch) parent->addChild(branch);
                    if (!isNodeExpanded(parent)) setNodeExpanded(parent, true);
                    if (active && threadSelected_ && (!selected || wasSelected || currentItem() == parent))
                        selected = parent;
                    continue;
                }
            }
            if (wasSelected && rows.isEmpty()) projectSelection(parent);
            if (wasBranch) parent->truncateChildren(0);
            QHash<QString, SidebarTreeNode*> existing;
            for (int i = 0; i < parent->childCount(); ++i) {
                auto* child = parent->childNode(i);
                existing.insert(child->data(ItemIdRole).toString(), child);
            }
            QVector<SidebarTreeNode*> appended;
            int position = 0;
            for (const auto& entry : std::as_const(rows)) {
                if (!admitted || (collapsed && !entry.unread && !entry.active)) continue;
                auto* child = existing.value(entry.id);
                if (!child) {
                    child = new SidebarTreeNode;
                    child->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                    child->setData(ItemKindRole, SidebarItem::Thread);
                    child->setData(ItemAccountIdRole, key.first);
                    child->setData(ItemIdRole, entry.id);
                    child->setData(SidebarItem::ThreadIdRole, entry.id);
                    child->setData(SidebarItem::ChannelIdRole, key.second);
                }
                child->setData(ItemTeamIdRole, parent->data(ItemTeamIdRole));
                child->setData(ItemUnreadRole, entry.unread);
                child->setData(SidebarItem::UnreadMentionCountRole, entry.mentions);
                if (child->data(SidebarItem::LifetimeRole).toULongLong() != entry.time
                    || !child->data(SidebarItem::ThreadTitleRole).isValid()
                    || child->data(SidebarItem::UserIdRole).toString() != entry.author) {
                    child->setData(SidebarItem::LifetimeRole, entry.time);
                    child->setData(SidebarItem::UserIdRole, entry.author);
                    const auto* user = owner->storage()->getUserById(entry.author);
                    auto title = user ? user->getDisplayName(false) : tr("Thread");
                    if (entry.time)
                        title += " · " + QLocale().toString(QDateTime::fromMSecsSinceEpoch(qint64(entry.time)), QLocale::ShortFormat);
                    child->setData(SidebarItem::ThreadTitleRole, title);
                }
                auto snippet = entry.text.left(256).simplified();
                if (snippet.isEmpty()) snippet = tr("Thread");
                if (child->text() != snippet) {
                    child->setText(snippet);
                    child->setData(SidebarItem::ThreadSnippetRole, snippet);
                    child->setData(Qt::ToolTipRole, Qt::convertFromPlainText(snippet));
                }
                if (position >= parent->childCount()) appended.append(child);
                else if (parent->childNode(position) != child) parent->insertChild(position, child);
                ++position;
                if (entry.active && threadSelected_ && (!selected || currentItem() == child || currentItem() == parent))
                    selected = child;
            }
            parent->appendChildren(appended);
            parent->truncateChildren(position);
            if (position && !isNodeExpanded(parent)) setNodeExpanded(parent, true);
        }
    }
    if (selected) projectSelection(selected);
    else if (!threadMode_ && threadArea_ && threadSelected_ && threadArea_->account())
        selectChannelForAccount(threadArea_->getChannel().id, threadArea_->account()->id());
    verticalScrollBar()->setValue(scroll);
    QMetaObject::invokeMethod(this, [this] { emit threadRowsChanged(); }, Qt::QueuedConnection);
}
} // namespace Mattermost
