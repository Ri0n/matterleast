// SPDX-License-Identifier: LGPL-3.0-or-later
#include "ChannelTree.h"
#include "ChannelItemDelegate.h"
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
MLOptionObject* collapsedOption(const QString& account)
{
    return MLOptions::instance()->optionObject<QStringList>(
        QStringLiteral("sidebar/collapsedThreads/") + QString::fromLatin1(account.toUtf8().toHex()));
}

MLOptionObject* disabledOption(const QString& account)
{
    return MLOptions::instance()->optionObject<QStringList>(
        QStringLiteral("sidebar/disabledThreadTrees/") + QString::fromLatin1(account.toUtf8().toHex()));
}

QSet<QString> disabledChannels(const QString& account)
{
    const auto ids = disabledOption(account)->value().toStringList();
    return QSet<QString>(ids.cbegin(), ids.cend());
}

quint64 cutoff()
{
    const int days = qBound(0, MLOptions::instance()->value<int>(CHANNEL_TREE_DAYS, 7), 60);
    return QDateTime::currentMSecsSinceEpoch() - (days ? days : 60) * 86400000LL;
}

using TreeEntry = SidebarChannelSources::ThreadRow;
}

bool ChannelTree::threadTreeDisabled(const QString& account, const QString& channel) const
{
    return disabledOption(account)->value().toStringList().contains(channel);
}

void ChannelTree::setThreadTreeEnabled(const QString& account, const QString& channel, bool enabled)
{
    auto* owner = accountForId(account);
    if (!threadMode_ || !owner || !owner->storage()->getChannelById(channel) || owner->inlineThreads(channel)) return;
    auto disabled = disabledChannels(account);
    if (enabled) disabled.remove(channel);
    else disabled.insert(channel);
    disabledOption(account)->setValue(QStringList(disabled.values()));
    if (!threadUpdate_->isActive() || !changedThreadChannels_.isEmpty())
        changedThreadChannels_.insert({account, channel});
    threadUpdate_->start(0);
    if (threadMode_ == 1 && !threadUnreadOnly_ && !historyPaused_) historyDelay_->start(400);
}

void ChannelTree::toggleThreadBranch(const QString& account, const QString& channel)
{
    auto* owner = accountForId(account);
    if (!threadMode_ || !owner || owner->inlineThreads(channel) || sidebarDragActive) return;
    auto* option = collapsedOption(account);
    auto ids = option->value().toStringList();
    if (!ids.removeAll(channel)) ids.append(channel);
    option->setValue(ids);
    if (!threadUpdate_->isActive() || !changedThreadChannels_.isEmpty())
        changedThreadChannels_.insert({account, channel});
    threadUpdate_->start(0);
}

void ChannelTree::pauseHistory()
{
    if (!threadMode_ || historyPaused_) return;
    historyPaused_ = true;
    historyDelay_->stop();
    for (const auto& id : _sources.ids())
        if (auto* owner = accountForId(id))
            owner->following().requestTreeHistory({}, cutoff());
}

void ChannelTree::refreshHistoryError()
{
    for (const auto& id : _sources.ids()) {
        auto* owner = accountForId(id);
        if (owner && accountVisible(id) && owner->following().treeHistoryFailed()) {
            emit threadHistoryFailed(true);
            return;
        }
    }
    emit threadHistoryFailed(false);
}

void ChannelTree::requestHistory()
{
    if (historyPaused_ || threadMode_ != 1 || threadUnreadOnly_ || !isVisible()) return;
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

void ChannelTree::startThreadTrees()
{
    // All observers and timers below share the lifetime of this activation.
    threadUpdate_ = new QTimer(this);
    historyDelay_ = new QTimer(threadUpdate_);
    threadExpiry_ = new QTimer(threadUpdate_);
    _channelDelegate->watchThreadBranches(threadUpdate_);
    for (auto* timer : {historyDelay_, threadUpdate_, threadExpiry_})
        timer->setSingleShot(true);
    connect(historyDelay_, &QTimer::timeout, this, &ChannelTree::requestHistory);
    connect(threadExpiry_, &QTimer::timeout, threadUpdate_, [this] {
        changedThreadChannels_.clear();
        updateThreadRows();
    });
    connect(threadUpdate_, &QTimer::timeout, this, &ChannelTree::updateThreadRows);
    const auto schedule = [this] {
        changedThreadChannels_.clear();
        if (!threadUpdate_->isActive()) threadUpdate_->start(0);
    };
    connect(&_sources, &SidebarChannelSources::threadAuthorNamesChanged, threadUpdate_, [this] {
        if (!_channelDelegate->compact) viewport()->update();
    });
    connect(&_sources, &SidebarChannelSources::threadSnapshotReady, threadUpdate_, [this](const QString& id) {
        if (!accountVisible(id)) return;
        refreshHistoryError();
        if (!historyPaused_ && !historyDelay_->isActive()) historyDelay_->start(400);
    });
    connect(&_sources, &SidebarChannelSources::threadProjectionChanged, threadUpdate_,
            [this](const QString& account, const QSet<QString>& channels, bool history, bool failed) {
        if (!accountVisible(account)) return;
        if (history) {
            refreshHistoryError();
            if (failed && channels.isEmpty()) return;
        } else if (channels.isEmpty() && !historyPaused_ && !historyDelay_->isActive()) {
            historyDelay_->start(400);
        }
        if (channels.isEmpty()) changedThreadChannels_.clear();
        else if (!threadUpdate_->isActive() || !changedThreadChannels_.isEmpty())
            for (const auto& channel : channels) changedThreadChannels_.insert({account, channel});
        if (!threadUpdate_->isActive()) threadUpdate_->start(history ? 32 : 0);
    });
    connect(this, &ChannelTree::teamSelectionChanged, threadUpdate_, [this, schedule] {
        schedule();
        if (!historyPaused_) historyDelay_->start(400);
    });
    connect(this, &ChannelTree::categoryPresentationChanged, threadUpdate_, schedule);
    connect(this, &SidebarTreeView::itemExpanded, threadUpdate_, schedule);
    connect(this, &SidebarTreeView::itemCollapsed, threadUpdate_, schedule);
    connect(&_sources, &SidebarChannelSources::conversationSearchChanged, threadUpdate_, schedule);
    connect(&_sources, &SidebarChannelSources::catalogReady, threadUpdate_, schedule);
    connect(model(), &QAbstractItemModel::rowsInserted, threadUpdate_, [this, schedule](const QModelIndex& index) {
        if (index.data(ItemKindRole).toInt() != ChannelItemKind) schedule();
    });
    connect(MLOptions::instance()->optionObject<int>(CHANNEL_TREE_DAYS, 7),
            &MLOptionObject::changed, threadUpdate_, [this, schedule] {
        schedule();
        if (!historyPaused_) historyDelay_->start(400);
    });
    _sources.setThreadTreesEnabled(true);
    emit threadTreesStarted();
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
    const bool starting = !threadMode_;
    threadMode_ = mode;
    threadUnreadOnly_ = unreadOnly;
    if (!mode) {
        changedThreadChannels_.clear();
        delete threadUpdate_;
        threadUpdate_ = historyDelay_ = threadExpiry_ = nullptr;
        historyPaused_ = true;
        _sources.setThreadTreesEnabled(false);
        _channelDelegate->setBranchHover({});
        branchPress_ = QModelIndex();
        viewport()->unsetCursor();
        updateThreadRows();
        threadArea_.clear();
        threadSelected_ = false;
        activeThreadChannel_ = {};
        return;
    }
    if (starting) startThreadTrees();
    else pauseHistory();
    changedThreadChannels_.clear();
    refreshHistoryError();
    if (mode == 1 && !unreadOnly) {
        historyPaused_ = false;
        historyDelay_->start(400);
    }
    threadUpdate_->start(0);
}

void ChannelTree::setThreadArea(ChatArea* area, bool select)
{
    if (!threadMode_ || (!threadArea_ && !area && !threadSelected_)) return;
    const ScopedId next = area && area->account()
        ? ScopedId{area->account()->id(), area->getChannel().id} : ScopedId{};
    if (!threadUpdate_->isActive() || !changedThreadChannels_.isEmpty()) {
        if (!activeThreadChannel_.first.isEmpty()) changedThreadChannels_.insert(activeThreadChannel_);
        if (!next.first.isEmpty()) changedThreadChannels_.insert(next);
    }
    activeThreadChannel_ = next;
    threadArea_ = area;
    threadSelected_ = area && select;
    threadUpdate_->start(0);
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
        if (threadMode_) threadUpdate_->start(60);
        else QTimer::singleShot(60, this, [this] {
            if (!threadMode_) updateThreadRows();
        });
        return;
    }
    auto dirty = std::exchange(changedThreadChannels_, {});
    if (dirty.isEmpty() && threadMode_) threadExpiry_->stop();
    const auto since = threadMode_ ? cutoff() : 0;
    quint64 next = 0;
    const bool includeRead = threadMode_ == 1 && !threadUnreadOnly_;
    QHash<QString, QSet<QString>> requested;
    for (const auto& key : std::as_const(dirty))
        requested[key.first].insert(key.second);
    QHash<QString, QSet<QString>> directs;
    if (dirty.isEmpty()) unreadParents_.clear();
    else directs = _sources.threadParents;
    QMap<ScopedId, QVector<TreeEntry>> groups;
    QHash<QString, QSet<QString>> folded;
    const auto accounts = dirty.isEmpty() ? _sources.ids()
        : QSet<QString>(requested.keyBegin(), requested.keyEnd());
    for (const auto& account : accounts) {
        auto* owner = accountForId(account);
        if (!owner || !accountVisible(account) || !threadMode_) continue;
        const auto ids = collapsedOption(account)->value().toStringList();
        folded.insert(account, QSet<QString>(ids.cbegin(), ids.cend()));
        const auto disabled = disabledChannels(account);
        auto channels = requested.value(account);
        if (dirty.isEmpty()) {
            owner->following().pruneTreeHistory(since);
            channels = owner->following().threadChannels(includeRead);
            if (activeThreadChannel_.first == account) channels.insert(activeThreadChannel_.second);
        }
        for (const auto& channel : std::as_const(channels)) {
            const ScopedId key{account, channel};
            const auto active = threadArea_ && activeThreadChannel_ == key ? threadArea_->root_id : QString();
            auto branch = disabled.contains(channel) ? SidebarChannelSources::ThreadBranch{}
                : SidebarChannelSources::threadBranch(*owner, channel, since, includeRead, active, threadSelected_);
            if (branch.oldest && (!next || branch.oldest < next)) next = branch.oldest;
            if (branch.unread) unreadParents_[account].insert(channel);
            else if (!dirty.isEmpty()) unreadParents_[account].remove(channel);
            if (branch.direct) directs[account].insert(channel);
            else if (!dirty.isEmpty() && directs.value(account).contains(channel)) {
                directs[account].remove(channel);
                if (directs.value(account).isEmpty()) directs.remove(account);
            }
            if (!branch.rows.isEmpty()) groups.insert(key, std::move(branch.rows));
        }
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
        for (const auto& id : _sources.ids()) {
            if (old.value(id) == directs.value(id)) continue;
            if (auto* account = accountForId(id))
                _sources.reconcileDirectCategories(id, *sidebarModel(), currentChannelFor(*account->storage()));
        }
        refreshMergedConversations();
    }
    SidebarTreeNode* selected = nullptr;
    const auto& allParents = sidebarModel()->channelRows();
    SidebarTreeModel::ChannelRows affected;
    for (const auto& key : std::as_const(dirty))
        affected.insert(key, allParents.value(key));
    const auto& parents = dirty.isEmpty() ? allParents : affected;
    for (auto it = parents.cbegin(); it != parents.cend(); ++it) {
        const auto& key = it.key();
        auto rows = groups.take(key);
        const bool fold = folded.value(key.first).contains(key.second);
        if (!fold) std::sort(rows.begin(), rows.end(), [](const TreeEntry& a, const TreeEntry& b) {
            return a.time == b.time ? a.id < b.id : a.time > b.time;
        });
        for (auto* parent : it.value()) {
            if (rows.isEmpty()) {
                if (!parent->childCount()) continue;
                if (currentItem() && currentItem()->parentNode() == parent) projectSelection(parent);
                if (isNodeExpanded(parent)) setNodeExpanded(parent, false);
                parent->truncateChildren(0);
                continue;
            }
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
            if (fold && admitted) {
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
                    const auto stamp = entry.time ? QLocale().toString(
                        QDateTime::fromMSecsSinceEpoch(qint64(entry.time)), QLocale::ShortFormat) : QString();
                    child->setData(SidebarItem::ThreadTitleRole, stamp);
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
    if (!threadMode_) return;
    QMetaObject::invokeMethod(threadUpdate_, [this, dirty] {
        if (dirty.isEmpty()) emit threadRowsChanged({}, {});
        else for (const auto& key : dirty) emit threadRowsChanged(key.first, key.second);
    }, Qt::QueuedConnection);
}
} // namespace Mattermost
