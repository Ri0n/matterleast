/**
 * @file ChannelTree.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Dec 18, 2021
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "backend/ActiveDirectory.h"
#include "ChannelTree.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "SidebarUnreadPreview.h"
#include "backend/AccountManager.h"

#include <QAbstractItemModel>
#include <algorithm>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QCursor>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLocale>
#include <QToolTip>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QStackedWidget>
#include <QTimer>
#include <utility>
#include <QItemSelectionModel>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSignalBlocker>

#include "backend/Backend.h"
#include "backend/UserProfileService.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "ui/UserStatusEmoji.h"
#include "channel-tree/SidebarStatusEmoji.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/ChatArea.h"
#include "navigation/ChannelPageHost.h"
#include "channel-tree/ChannelIcons.h"
#include "SidebarTeamReconcile.h"
#include "RecentMentionsIcon.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/SidebarChannelMovePolicy.h"
#include "ui/IconUtils.h"
#include "ui/ConversationActionsMenu.h"
#include "channel-tree/SidebarDragScrollPolicy.h"
#include "log.h"
#include "Settings.h"
#include "options/MLOptions.h"

namespace Mattermost {

namespace {

QPoint dropEventPosition(const QDropEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->position().toPoint();
#else
    return event->pos();
#endif
}

bool channelDropChangesPosition(SidebarTreeNode* source,
                                SidebarTreeNode* targetCategory,
                                const QString& targetChannelId,
                                bool afterTarget)
{
    if (!source || !targetCategory) {
        return false;
    }
    if (source->parentNode() != targetCategory) {
        return true;
    }

    QStringList channelIds;
    for (int i = 0; i < targetCategory->childCount(); ++i) {
        SidebarTreeNode* row = targetCategory->childNode(i);
        if (row && row->data(SidebarItem::KindRole).toInt() == SidebarItem::Channel) {
            channelIds.push_back(row->data(SidebarItem::IdRole).toString());
        }
    }
    return reorderSidebarChannel(channelIds,
                                 source->data(SidebarItem::IdRole).toString(),
                                 targetChannelId, afterTarget);
}

bool categoryDropChangesPosition(SidebarTreeNode* source,
                                 SidebarTreeNode* targetCategory,
                                 bool afterTarget)
{
    if (!source || !targetCategory || source->parentNode() != targetCategory->parentNode()) {
        return false;
    }

    SidebarTreeNode* team = source->parentNode();
    QStringList categoryIds;
    for (int i = 0; team && i < team->childCount(); ++i) {
        SidebarTreeNode* row = team->childNode(i);
        if (row && row->data(SidebarItem::KindRole).toInt() == SidebarItem::Category) {
            categoryIds.push_back(row->data(SidebarItem::IdRole).toString());
        }
    }
    return reorderSidebarCategory(categoryIds,
                                  source->data(SidebarItem::IdRole).toString(),
                                  targetCategory->data(SidebarItem::IdRole).toString(),
                                  afterTarget);
}

// Qt allows enabled rows to become current even without ItemIsSelectable.
class ChannelSelectionModel final : public QItemSelectionModel
{
public:
    using QItemSelectionModel::QItemSelectionModel;
    void setCurrentIndex(const QModelIndex& index, SelectionFlags command) override
    {
        if (index.data(SidebarItem::KindRole).toInt() != SidebarItem::ThreadBranch
            && !SidebarItem::isCategory(index.data(SidebarItem::KindRole).toInt()))
            QItemSelectionModel::setCurrentIndex(index, command);
    }
};

} // namespace

ChannelTree::ChannelTree (QWidget* parent)
:SidebarTreeView (parent)
,_sources(this)
,renderingSidebar(false)
{
    // Give ordinary rows click focus explicitly, after hit testing.
    setFocusPolicy(Qt::TabFocus);
    historyDelay_ = new QTimer(this);
    threadUpdate_ = new QTimer(this);
    threadExpiry_ = new QTimer(this);
    for (auto* timer : {historyDelay_, threadUpdate_, threadExpiry_})
        timer->setSingleShot(true);
    connect(historyDelay_, &QTimer::timeout, this, &ChannelTree::requestHistory);
    connect(threadExpiry_, &QTimer::timeout, this, [this] {
        changedThreadChannels_.clear();
        updateThreadRows();
    });
    connect(threadUpdate_, &QTimer::timeout, this, &ChannelTree::updateThreadRows);
    const auto schedule = [this] {
        changedThreadChannels_.clear();
        if (threadMode_ && !threadUpdate_->isActive()) threadUpdate_->start(0);
    };
    connect(&_sources, &SidebarChannelSources::threadSnapshotReady, this, [this](const QString& id) {
        if (!threadMode_ || !accountVisible(id)) return;
        refreshHistoryError();
        if (!historyPaused_ && !historyDelay_->isActive()) historyDelay_->start(400);
    });
    connect(&_sources, &SidebarChannelSources::threadProjectionChanged, this,
            [this](const QString& account, const QSet<QString>& channels, bool history, bool failed) {
        if (!threadMode_ || !accountVisible(account)) return;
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
    connect(this, &ChannelTree::teamSelectionChanged, this, [this, schedule] {
        schedule();
        if (threadMode_) historyDelay_->start(400);
    });
    connect(this, &ChannelTree::categoryPresentationChanged, this, schedule);
    connect(this, &SidebarTreeView::itemExpanded, this, schedule);
    connect(this, &SidebarTreeView::itemCollapsed, this, schedule);
    connect(&_sources, &SidebarChannelSources::conversationSearchChanged, this, schedule);
    connect(&_sources, &SidebarChannelSources::catalogReady, this, schedule);
    connect(model(), &QAbstractItemModel::rowsInserted, this, [this, schedule](const QModelIndex& index) {
        if (index.data(ItemKindRole).toInt() != ChannelItemKind) schedule();
    });
    connect(MLOptions::instance()->optionObject<int>(CHANNEL_TREE_DAYS, 7),
            &MLOptionObject::changed, this, [this, schedule] {
        schedule();
        if (threadMode_) historyDelay_->start(400);
    });
    auto* originalSelection = selectionModel();
    setSelectionModel(new ChannelSelectionModel(model(), this));
    delete originalSelection;

	connect (this, &SidebarTreeView::customContextMenuRequested, this, &ChannelTree::showContextMenu);

	connect (this, &SidebarTreeView::currentItemChanged, this,
             [this] (SidebarTreeNode* item, SidebarTreeNode*) {
        // Reconciliation can temporarily change selection while moving rows;
        // never interpret those internal updates as user navigation.
        if (!renderingSidebar) {
            activateChannelItem(item);
        }
    });

    connect(this, &SidebarTreeView::itemExpanded, this, [this](SidebarTreeNode* item) {
        if (!renderingSidebar && item->data(ItemKindRole).toInt() != ChannelItemKind) {
            setCategoryCollapsed(item, false);
            projectOpenConversation();
        }
    });
    connect(this, &SidebarTreeView::itemCollapsed, this, [this](SidebarTreeNode* item) {
        if (!renderingSidebar) {
            if (item->data(ItemKindRole).toInt() == ChannelItemKind) {
                setNodeExpanded(item, true);
                return;
            }
            if (categoryShowsUnread(item)) {
                toggleUnreadCategory(item);
            } else {
                setCategoryCollapsed(item, true);
                projectOpenConversation();
            }
        }
    });

    connect(&_sources, &SidebarChannelSources::catalogReady, this, [this](const QString& id) {
        if (_visibleAccountRootIds.contains(id)) {
            synchronizeAccountSidebar(id);
            refreshMergedConversations();
        }
    });
    _sources.bindActivity(*sidebarModel());
    // A missed status_change otherwise leaves the badge stale until the DM opens.
    auto* presenceTimer = new QTimer(this);
    presenceTimer->setTimerType(Qt::VeryCoarseTimer);
    connect(presenceTimer, &QTimer::timeout, this, &ChannelTree::refreshVisiblePresence);
    presenceTimer->start(60000);
    const auto refreshMerged = [this] {
        if (!applyingConversationSearch)
            refreshMergedConversations();
    };
    connect(&_sources, &SidebarChannelSources::directConversationsChanged, this, refreshMerged);
    connect(&_sources, &SidebarChannelSources::conversationSearchChanged, this, refreshMerged);
    connect(&_sources, &SidebarChannelSources::categoriesChanged,
            this, &ChannelTree::onSidebarCategoriesChanged);
    // Type changes are semantic model events; repaint the desktop icon only
    // when the role changes, not for every channel/profile update.
    connect(sidebarModel(), &QAbstractItemModel::dataChanged, this,
        [this](const QModelIndex& first, const QModelIndex& last, const QVector<int>& roles) {
            if (!roles.contains(ItemChannelTypeRole))
                return;
            for (int row = first.row(); row <= last.row(); ++row) {
                auto* node = sidebarModel()->node(sidebarModel()->index(row, 0, first.parent()));
                if (!node || node->data(ItemKindRole).toInt() != ChannelItemKind)
                    continue;
                auto* account = accountForId(node->data(ItemAccountIdRole).toString());
                auto* channel = account ? account->storage()->getChannelById(
                    node->data(ItemIdRole).toString()) : nullptr;
                if (channel)
                    decorateChannelItem(*node, *channel);
            }
        });
    connect(&_sources, &SidebarChannelSources::teamMembershipChanged,
            this, &ChannelTree::onTeamMembershipChanged);
    connect(&_sources, &SidebarChannelSources::teamLeft,
            this, &ChannelTree::onTeamLeft);
    connect(&_sources, &SidebarChannelSources::channelChanged,
            this, &ChannelTree::handleChannelUpdated);
    connect(&_sources, &SidebarChannelSources::channelLeft,
            this, &ChannelTree::handleChannelLeaveForAccount);

    connect(&_sources, &SidebarChannelSources::profileResolved, this,
        [this](const QString& id, const QString& userId) {
            if (threadMode_ && !_channelDelegate->compact) viewport()->update();
            auto* owner = backendForAccount(id);
            auto* user = owner ? owner->getStorage().getUserById(userId) : nullptr;
            const auto* channel = user ? owner->getStorage().getDirectChannelByUserId(userId) : nullptr;
            if (!channel || !sidebarModel()->channelRows().contains({id, channel->id}))
                return;
            if (auto* account = accountForId(id); account)
                AvatarService::forAccount(*account)->ensureAvatar(*user);
            updateDirectUserVisuals(id, *user);
            updateDirectCustomStatusForAccount(id, *user);
        });
    connect(&_sources, &SidebarChannelSources::userAvatarChanged, this,
        [this](const QString& id, const QString& userId) {
            auto* account = accountForId(id);
            const auto* user = account ? account->storage()->getUserById(userId) : nullptr;
            if (!user)
                return;
            if (account->storage()->loginUser == user)
                refreshPersonalItems(id);
            updateDirectUserVisuals(id, *user);
        });
    connect(&_sources, &SidebarChannelSources::userCustomStatusChanged, this,
        [this](const QString& id, const QString& userId) {
            auto* account = accountForId(id);
            if (const auto* user = account ? account->storage()->getUserById(userId) : nullptr)
                updateDirectCustomStatusForAccount(id, *user);
        });
    connect(&_sources, &SidebarChannelSources::customEmojiAdded, this,
        [this](const QString& id, const QString& name) {
            auto* account = accountForId(id);
            if (!account)
                return;
            for (const QString& userId : _sources.observedUserIds(id)) {
                const auto* user = account->storage()->getUserById(userId);
                if (user && UserStatusEmoji::name(*user) == name)
                    updateDirectCustomStatusForAccount(id, *user);
            }
        });

    _channelDelegate = new ChannelItemDelegate(this);
    _channelDelegate->threadTitle = [this](const QModelIndex& index) {
        auto* account = accountForId(index.data(ItemAccountIdRole).toString());
#ifdef MATTERLEAST_HAS_DIRECTORY
        if (account) {
            if (auto* directory = ActiveDirectory::forSession(account->backend()))
                connect(directory, &ActiveDirectory::changed, viewport(),
                        qOverload<>(&QWidget::update), Qt::UniqueConnection);
        }
#endif
        const auto* user = account ? account->storage()->getUserById(
            index.data(SidebarItem::UserIdRole).toString()) : nullptr;
        const auto name = user ? user->getDisplayName(false) : tr("Thread");
        const auto stamp = index.data(SidebarItem::ThreadTitleRole).toString();
        return stamp.isEmpty() ? name : name + QStringLiteral(" · ") + stamp;
    };
#ifdef MATTERLEAST_HAS_DIRECTORY
    _channelDelegate->directoryName = [this](const QModelIndex& index, bool request) -> QString {
        auto* account = accountForId(index.data(ItemAccountIdRole).toString());
        if (!account) return {};
        if (auto* directory = ActiveDirectory::forSession(account->backend()))
            connect(directory, &ActiveDirectory::changed, viewport(),
                    qOverload<>(&QWidget::update), Qt::UniqueConnection);
        const auto* channel = account->storage()->getChannelById(index.data(ItemIdRole).toString());
        return channel ? channel->localDisplayName(request) : QString();
    };
#endif
    _channelDelegate->conversationPreview = [this](const QModelIndex& index) {
        return sidebarConversationPreview(accountForId(index.data(ItemAccountIdRole).toString()),
                                    index.data(ItemIdRole).toString());
    };
    _channelDelegate->previewEmojiRegistry = [this](const QModelIndex& index) -> EmojiRegistry* {
        auto* account = accountForId(index.data(ItemAccountIdRole).toString());
        return account ? &account->emojiRegistry() : nullptr;
    };
    connect(&_sources, &SidebarChannelSources::customEmojiAdded, this, [this] {
        if (threadMode_ || !_channelDelegate->compact) viewport()->update();
    });
    _channelDelegate->branchOpen = [this](const QModelIndex& index) {
        return isExpanded(index) && !categoryIsCollapsed(itemFromIndex(index));
    };
    setItemDelegate(_channelDelegate);
    setIndentation(0);
    const auto refreshPreviews = [this] {
        if (!_channelDelegate->compact) viewport()->update();
    };
    connect(&_sources, &SidebarChannelSources::channelActivityChanged, this, refreshPreviews);
    connect(&_sources, &SidebarChannelSources::channelActivityReset, this, refreshPreviews);
    setExpandsOnDoubleClick(false);
    connect(_channelDelegate, &ChannelItemDelegate::categoryToggleRequested,
            this, &ChannelTree::toggleBranch);
    connect(_channelDelegate, &ChannelItemDelegate::categoryMenuRequested,
            this, &ChannelTree::showCategoryMenu);
    connect(MLOptions::instance()->optionObject<bool>(SHOW_UNREAD_IN_COLLAPSED, false),
            &MLOptionObject::changed, this, [this] { updateCategoryPresentation(); });
    setMouseTracking(true);
    setDragEnabled(true);
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);
    setDropIndicatorShown(false);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::MoveAction);
}

bool ChannelTree::setVisibleAccountRoots(const QStringList& accountIds,
                                         const QHash<QString, QString>& labels)
{
    // An active drag owns the tree structure until drop/cancel.
    if (sidebarDragActive)
        return false;
    QSet<QString> seen;
    for (const QString& id : accountIds) {
        if (id.isEmpty() || seen.contains(id))
            return false;
        seen.insert(id);
    }
    if (_visibleAccountRootIds == accountIds) {
        updateSidebarAccountLabels(*sidebarModel(), labels);
        const QScopedValueRollback<bool> guard(renderingSidebar, true);
        auto* root = sidebarModel()->rootNode();
        for (int i = 0; root && i < root->childCount(); ++i) {
            auto* row = root->childNode(i);
            setNodeExpanded(row, branchExpandedForPresentation(*row));
        }
        for (auto* team : sidebarModel()->teamRows()) {
            setNodeExpanded(team, !SidebarChannelSources::branchCollapsed(_accountManager, *team));
            for (int i = 0; i < team->childCount(); ++i) {
                auto* row = team->childNode(i);
                if (row->data(ItemKindRole).toInt() == CategoryItemKind)
                    setNodeExpanded(row, branchExpandedForPresentation(*row));
            }
        }
        return true;
    }

    // Preserve the semantic selection across structural moves. Group headings
    // and the shared DM branch are presentation-only and may be retired.
    const auto* selectedRow = currentItem();
    const bool retainSelection = selectedRow
        && selectedRow->data(ItemKindRole).toInt() != AccountRootItemKind
        && selectedRow != _sharedConversationsRoot
        && (!_sharedConversationsRoot || selectedRow->parentNode() != _sharedConversationsRoot);
    const QPersistentModelIndex selectedIndex(retainSelection
        ? indexFromItem(selectedRow) : QModelIndex());
    const bool selectedBefore = retainSelection && isNodeSelected(selectedRow);
    const QSignalBlocker selectionBlock(this);
    const QScopedValueRollback<bool> renderGuard(renderingSidebar, true);

    _visibleAccountRootIds = accountIds;
    if (threadMode_) {
        changedThreadChannels_.clear();
        threadUpdate_->start(0);
        historyDelay_->start(400);
    }
    const auto roots = reconcileSidebarAccountRoots(*sidebarModel(), accountIds, labels,
        tr("Direct Messages"));
    _sharedConversationsRoot = roots.sharedConversations;
    for (auto* row : roots.created) {
        QFont bold;
        bold.setBold(true);
        row->setData(Qt::FontRole, bold);
        setNodeExpanded(row, branchExpandedForPresentation(*row));
    }
    for (auto* team : roots.teams)
        setNodeHidden(team, !teamRootVisible(team->data(ItemAccountIdRole).toString(),
            team->data(ItemTeamIdRole).toString()));

    auto* selected = itemFromIndex(selectedIndex);
    bool stillVisible = selected && selected->ownerModel() == sidebarModel();
    for (SidebarTreeNode* ancestor = selected; stillVisible && ancestor;
         ancestor = ancestor->parentNode()) {
        if (isNodeHidden(ancestor))
            stillVisible = false;
    }
    if (stillVisible) {
        setCurrentItem(selected, 0, selectedBefore
            ? QItemSelectionModel::ClearAndSelect : QItemSelectionModel::NoUpdate);
    } else {
        // Switching Views must not leave an invisible conversation selected.
        setCurrentItem(nullptr, 0, QItemSelectionModel::Clear);
    }
    // This can remove server DM category rows; do it only after the saved
    // selection pointer above has been inspected, never before.
    for (const QString& id : accountIds)
        if (_sources.contains(id))
            synchronizeAccountSidebar(id);
    refreshMergedConversations();
    return true;
}

bool ChannelTree::teamRootVisible(const QString& accountId, const QString& teamId) const
{
    return accountVisible(accountId) && (_visibleAccountRootIds.size() < 2
        || selectedTeamForAccount(accountId).isEmpty()
        || selectedTeamForAccount(accountId) == teamId);
}

bool ChannelTree::setSelectedTeamForAccount(const QString& accountId, const QString& teamId)
{
    if (sidebarDragActive || !accountVisible(accountId)
        || !sidebarModel()->teamRows().contains({accountId, teamId}))
        return false;
    const bool changed = selectedTeamForAccount(accountId) != teamId;
    _selectedTeams.insert(accountId, teamId);
    if (_visibleAccountRootIds.size() < 2) {
        if (changed && threadMode_) {
            changedThreadChannels_.clear();
            threadUpdate_->start(0);
            historyDelay_->start(400);
        }
        return true;
    }
    {
        const QScopedValueRollback<bool> rendering(renderingSidebar, true);
        const QSignalBlocker blocker(this);
        for (auto it = sidebarModel()->teamRows().cbegin(); it != sidebarModel()->teamRows().cend(); ++it) {
            if (it.key().first == accountId && (changed || it.key().second != teamId))
                setNodeHidden(it.value(), it.key().second != teamId);
        }
        for (auto* node = currentItem(); node; node = node->parentNode()) {
            if (isNodeHidden(node)) {
                setCurrentItem(nullptr, 0, QItemSelectionModel::Clear);
                break;
            }
        }
    }
    if (changed) {
        refreshMergedConversations();
        emit teamSelectionChanged();
    }
    return true;
}

void ChannelTree::attachTeamToAccountRoot(SidebarTreeNode* team)
{
    if (!team || team->data(ItemKindRole).toInt() != TeamItemKind)
        return;
    attachSidebarTeamToAccountRoot(*sidebarModel(), *team);
    setNodeHidden(team, !teamRootVisible(team->data(ItemAccountIdRole).toString(),
        team->data(ItemTeamIdRole).toString()));
}

bool ChannelTree::registerAccount(Account& account)
{
    if (_accountManager)
        return _accountManager->account(account.id()) == &account && _sources.admitAccount(account);
    // Standalone sidebar fixtures have no catalog; record their explicit owner.
    auto existing = _attachedAccounts.value(account.id());
    if (existing && existing != &account)
        return false;
    _attachedAccounts.insert(account.id(), &account);
    if (auto* backend = account.backend())
        return registerAccountBackend(account.id(), *backend);
    return true;
}

bool ChannelTree::registerAccountBackend(const QString& accountId, Backend& backend)
{
    auto* account = accountForId(accountId);
    return account && account->id() == accountId && _sources.attach(*account, backend);
}

void ChannelTree::unregisterAccountBackend(const QString& accountId,
                                            const Backend* expected, bool retainAccountData)
{
    if (!_sources.contains(accountId) || (expected && _sources.backend(accountId) != expected))
        return;
    // Suspension retires only the session. Keep the same row objects and the
    // account key; a null session cannot be used for network operations.
    if (retainAccountData && accountForId(accountId)) {
        _sources.detach(accountId, true);
        refreshMergedConversations();
        return;
    }
    // Logout invalidates Storage. Retire subscriptions and pending intents
    // before cancelling an active drag; no callback may repopulate this branch.
    _sources.detach(accountId, false);
    deferredChanges.discardAccount(accountId);
    if (sidebarDragActive)
        finishInternalDrag(QPoint(), false);
    const QSignalBlocker suppressNavigation(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);
    const QList<ScopedId> keys = sidebarModel()->teamRows().keys();
    for (const ScopedId& key : keys)
        if (key.first == accountId)
            removeTeamSidebar(key);
    if (_sharedConversationsRoot) {
        for (int row = _sharedConversationsRoot->childCount() - 1; row >= 0; --row) {
            SidebarTreeNode* item = _sharedConversationsRoot->childNode(row);
            if (item->data(ItemAccountIdRole).toString() == accountId)
                delete _sharedConversationsRoot->takeChild(row);
        }
    }
    refreshMergedConversations();
}

void ChannelTree::setAccountManager(AccountManager& manager)
{
    _accountManager = &manager;
}

Account* ChannelTree::accountForId(const QString& accountId) const
{
    const QString id = accountId.isEmpty() ? boundAccountId() : accountId;
    if (_accountManager) {
        if (auto* account = _accountManager->account(id))
            return account;
    }
    return _attachedAccounts.value(id).data();
}

QString ChannelTree::boundAccountId() const
{
    if (_visibleAccountRootIds.size() == 1)
        return _visibleAccountRootIds.front();
    if (_visibleAccountRootIds.isEmpty()) {
        const auto ids = _sources.ids();
        if (ids.size() == 1)
            return *ids.cbegin();
    }
    return {};
}

Backend* ChannelTree::backendForAccount(const QString& accountId) const
{
    const QString id = accountId.isEmpty() ? boundAccountId() : accountId;
    return id.isEmpty() ? nullptr : _sources.backend(id);
}

Backend* ChannelTree::backendForRow(const SidebarTreeNode* row) const
{
    if (row) {
        const QString id = row->data(ItemAccountIdRole).toString();
        if (!id.isEmpty())
            return backendForAccount(id);
    }
    // Legacy/unbound single-account presentation before account adoption.
    return backendForAccount({});
}

QString ChannelTree::accountIdForBackend(const Backend* backend) const
{
    return _sources.accountId(backend);
}

ChannelTree::~ChannelTree()
{
    // A sidebar can be destroyed by a workspace/window change while a mouse
    // drag is active. The preview belongs to the top-level window, not to the
    // tree, and must not linger after the source view disappears.
    if (dragScrollTimer) {
        dragScrollTimer->stop();
    }
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    delete dragPreview.data();
}

bool ChannelTree::isChannelActive (const BackendChannel& channel)
{
	return getCurrentPage () && &getCurrentPage()->getChannel() == &channel;
}

void ChannelTree::addTeam (Backend& backend, BackendTeam& team)
{
    const ScopedId key {accountIdForBackend(&backend), team.id};
    auto* account = accountForId(key.first);
    if (!account || account->backend() != &backend)
        return;
    projectTeam(key.first, team);
}

void ChannelTree::projectTeam(const QString& accountId, BackendTeam& team)
{
    const ScopedId key{accountId, team.id};
    if (sidebarDragActive) {
        deferredChanges.accountSnapshots.insert(key.first);
        _sources.observeTeam(key.first, team);
        return;
    }
    const auto result = ensureSidebarTeam(*sidebarModel(), key.first, key.second, team.display_name);
    auto* teamList = result.first;
    if (!teamList)
        return;
    if (result.second) {
        QFont teamFont;
        teamFont.setBold(true);
        teamList->setData(Qt::FontRole, teamFont);
        setNodeExpanded(teamList, !SidebarChannelSources::branchCollapsed(_accountManager, *teamList));
        header()->setSectionResizeMode(0, QHeaderView::Stretch);
    }
    setNodeHidden(teamList, !teamRootVisible(key.first, key.second));

    _sources.observeTeam(key.first, team);

    // Backend loads the account-wide channel catalog after announcing teams.
    // Team members are still fetched only by dialogs that need them.
}

void ChannelTree::onTeamMembershipChanged(const QString& accountId, const QString& teamId)
{
    auto* owner = backendForAccount(accountId);
    auto* team = owner ? owner->getStorage().getTeamById(teamId) : nullptr;
    if (!team)
        return;
    if (_visibleAccountRootIds.size() > 1 && !_channelPages) {
        // The account's primary presenter requests categories; merged views
        // consume the cached snapshot without duplicating network requests.
        if (auto* sidebar = sidebarContext(accountId).model)
            if (const auto* state = sidebar->teamState(teamId))
                if (auto* row = sidebarModel()->teamRows().value({accountId, teamId}))
                    reconcileTeamSidebar(*owner, *row, *state);
        refreshMergedConversations();
    } else {
        _sources.refreshTeam(accountId, teamId);
    }
}

void ChannelTree::onTeamLeft(const QString& accountId, const QString& teamId)
{
    const ScopedId key{accountId, teamId};
    if (sidebarDragActive) {
        deferredChanges.teamRefreshes.insert(key);
        return;
    }
    removeTeamSidebar(key);
}

void ChannelTree::synchronizeAccountSidebar(const QString& accountId)
{
    if (sidebarDragActive) {
        deferredChanges.accountSnapshots.insert(accountId);
        return;
    }
    auto* owner = _sources.account(accountId);
    if (!owner)
        return;
    auto& storage = *owner->storage();
    // Idempotent and scoped: do not re-query teams/channels, and do not
    // iterate an unrelated account's storage on a view switch.
    for (auto& entry : storage.teams)
        projectTeam(accountId, entry.second);

    const QList<ScopedId> keys = sidebarModel()->teamRows().keys();
    for (const ScopedId& key : keys) {
        if (key.first == accountId && !storage.getTeamById(key.second))
            removeTeamSidebar(key);
    }

    // Account startup owns retrieval; the View only consumes cached data.
    auto* sidebar = sidebarContext(accountId).model;
    if (!sidebar)
        return;
    for (auto it = sidebarModel()->teamRows().cbegin(); it != sidebarModel()->teamRows().cend(); ++it) {
        if (it.key().first != accountId || !it.value())
            continue;
        if (const SidebarTeamState* state = sidebar->teamState(it.key().second)) {
            reconcileTeamSidebar(accountId, *sidebar, *it.value(), *state);
            emit teamSidebarPopulated(it.key().second);
        }
    }
}

bool ChannelTree::setMergedConversationSorting(const QString& sorting)
{
    if (sorting != QLatin1String("recent") && sorting != QLatin1String("alpha"))
        return false;
    if (_mergedConversationSorting == sorting)
        return true;
    _mergedConversationSorting = sorting;
    refreshMergedConversations();
    return true;
}

void ChannelTree::refreshMergedConversations()
{
    if (!_sharedConversationsRoot || _visibleAccountRootIds.size() < 2)
        return;
    if (sidebarDragActive) {
        deferredChanges.mergedRefresh = true;
        return;
    }

    auto* page = getCurrentPage();
    const auto* selected = currentItem();
    const QPersistentModelIndex beforeRefresh(currentIndex());
    const bool projectPage = page && (!selected
        || (selected->data(ItemIdRole).toString() == page->getChannel().id
            && selected->data(ItemAccountIdRole).toString() == page->account()->id()));
    const QSignalBlocker suppressSelectionSignals(this);
    const QScopedValueRollback<bool> restoring(renderingSidebar, true);
    const auto changes = _sources.reconcileMerged(*_sharedConversationsRoot, _visibleAccountRootIds,
        _mergedConversationSorting == QLatin1String("alpha"), page ? &page->getChannel() : nullptr,
        [this](const QString& accountId, const QString& channelId) {
            // A favorite on another team must not hide the only reachable DM.
            const auto& rows = sidebarModel()->channelRows();
            const auto found = rows.constFind({accountId, channelId});
            if (found == rows.cend()) return false;
            for (const auto* row : found.value()) {
                const auto* parent = row->parentNode();
                if (parent && parent->data(SidebarItem::CategoryTypeRole).toString() == QLatin1String("favorites")
                    && teamRootVisible(accountId, row->data(ItemTeamIdRole).toString()))
                    return true;
            }
            return false;
        });
    for (auto* row : changes.created) {
        const auto context = sidebarContext(row->data(ItemAccountIdRole).toString());
        if (auto* channel = context.storage
                ? context.storage->getChannelById(row->data(ItemIdRole).toString()) : nullptr)
            decorateChannelItem(*row, *channel);
    }
    setNodeExpanded(_sharedConversationsRoot,
        !SidebarChannelSources::branchCollapsed(_accountManager, *_sharedConversationsRoot));
    // A background refresh must not navigate to another occurrence of the
    // open conversation or scroll a surviving selection back into view.
    if (projectPage && (!beforeRefresh.isValid() || currentIndex() != beforeRefresh))
        selectChannelForAccount(page->getChannel().id, page->account()->id());
}

QSet<QString> ChannelTree::sidebarAccountIds() const
{
    return _sources.ids();
}

ChannelTree::SidebarContext ChannelTree::sidebarContext(const QString& accountId) const
{
    if (auto* account = accountForId(accountId))
        return {account->id(), account->storage(), &account->conversations()};
    return {};
}

bool ChannelTree::categoryShowsUnread(const SidebarTreeNode* row) const
{
    return row && row->data(ItemKindRole).toInt() == CategoryItemKind
        && MLOptions::instance()->value<bool>(SHOW_UNREAD_IN_COLLAPSED, false);
}

bool ChannelTree::categoryIsCollapsed(const SidebarTreeNode* row) const
{
    return row && SidebarChannelSources::branchCollapsed(_accountManager, *row);
}

bool ChannelTree::branchExpandedForPresentation(const SidebarTreeNode& row) const
{
    return categoryShowsUnread(&row) || !SidebarChannelSources::branchCollapsed(_accountManager, row);
}

void ChannelTree::toggleBranch(const QModelIndex& index)
{
    if (renderingSidebar || sidebarDragActive || index.model() != model() || !model()->hasChildren(index))
        return;
    auto* row = itemFromIndex(index);
    if (row && row->data(ItemKindRole).toInt() == ChannelItemKind) return;
    if (categoryShowsUnread(row))
        toggleUnreadCategory(row);
    else
        setExpanded(index, !isExpanded(index));
}

void ChannelTree::toggleUnreadCategory(SidebarTreeNode* row)
{
    if (!categoryShowsUnread(row))
        return;
    const QPersistentModelIndex category(indexFromItem(row));
    const int scroll = verticalScrollBar()->value();
    // In unread-while-collapsed mode, "collapsed" is a logical filtering
    // state. Never collapse the physical tree branch: that would remove
    // every child (and clamp the scrollbar) before unread rows reappear.
    setCategoryCollapsed(row, !categoryIsCollapsed(row));
    {
        const QScopedValueRollback<bool> guard(renderingSidebar, true);
        if (category.isValid() && !isExpanded(category))
            setExpanded(category, true); // Recovery for external native collapse requests.
        projectOpenConversation();
    }
    // Selection projection and the delayed row-hidden layout must not
    // scroll to a different open chat. The toggled header and everything
    // above it are unchanged; keep the scroll offset, clamping at the end
    // only if the remaining content is genuinely shorter.
    executeDelayedItemsLayout();
    verticalScrollBar()->setValue(scroll);
    viewport()->update();
}

void ChannelTree::updateCategoryPresentation()
{
    const QScopedValueRollback<bool> guard(renderingSidebar, true);
    for (auto* row : allItems()) {
        if (row->data(ItemKindRole).toInt() == CategoryItemKind)
            setNodeExpanded(row, branchExpandedForPresentation(*row));
    }
    emit categoryPresentationChanged();
    projectOpenConversation();
    viewport()->update();
}

void ChannelTree::projectOpenConversation()
{
    if (auto* page = getCurrentPage())
        selectChannelForAccount(page->getChannel().id, page->account()->id());
    else if (!projectedChannelId_.isEmpty() && !projectedAccountId_.isEmpty()
             && (!currentItem() || currentItem()->data(ItemKindRole).toInt() != VirtualDestinationItemKind))
        selectChannelForAccount(projectedChannelId_, projectedAccountId_);
}

void ChannelTree::setConversationSearchTerm(const QString& term)
{
    const QScopedValueRollback<bool> batching(applyingConversationSearch, true);
    bool changed = false;
    for (const QString& id : sidebarAccountIds()) {
        if (!accountVisible(id))
            continue;
        const auto context = sidebarContext(id);
        if (!context.model || !context.storage)
            continue;
        auto& sidebar = *context.model;
        if (!sidebar.setConversationSearchTerm(term))
            continue;
        changed = true;

        for (auto it = sidebarModel()->teamRows().cbegin(); it != sidebarModel()->teamRows().cend(); ++it) {
            auto* team = it.value();
            if (it.key().first != context.accountId || !team)
                continue;
            if (const auto* state = sidebar.teamState(it.key().second))
                reconcileTeamSidebar(context.accountId, sidebar, *team, *state);
        }
    }
    if (changed)
        refreshMergedConversations();
}

void ChannelTree::onSidebarCategoriesChanged(const QString& accountId, const QString& teamId)
{
    const auto context = sidebarContext(accountId);
    if (!context.model)
        return;
    auto* team = sidebarModel()->teamRows().value({context.accountId, teamId}, nullptr);
    const auto* state = context.model->teamState(teamId);
    if (team && state && context.storage) {
        if (sidebarDragActive) {
            deferredChanges.reconcileTeam({accountId, teamId}, true);
            return;
        }
        reconcileTeamSidebar(context.accountId, *context.model, *team, *state);
        emit teamSidebarPopulated(teamId);
    }
}

void ChannelTree::populateSidebars(Backend& backend)
{
    const QString accountId = accountIdForBackend(&backend);
    if (accountId.isEmpty())
        return;

    // Multiple servers can legitimately use the same remote team ID.
    const auto keys = sidebarModel()->teamRows().keys();
    for (const auto& key : keys) {
        if (key.first == accountId)
            _sources.refreshTeam(accountId, key.second);
    }
}

void ChannelTree::refreshServerSnapshot()
{
    if (_visibleAccountRootIds.size() > 1)
        return;
    refreshServerSnapshotForAccount(boundAccountId());
}

void ChannelTree::refreshServerSnapshotForAccount(const QString& accountId)
{
    if (auto* model = sidebarContext(accountId).model)
        model->refreshAccountSnapshot();
}

void ChannelTree::refreshSidebarTeam(const ScopedId& teamKey)
{
    const auto context = sidebarContext(teamKey.first);
    if (!context.storage || !context.storage->getTeamById(teamKey.second)) {
        removeTeamSidebar(teamKey);
        return;
    }
    if (backendForAccount(teamKey.first))
        onTeamMembershipChanged(teamKey.first, teamKey.second);
}

void ChannelTree::removeTeamSidebar(const ScopedId& teamKey)
{
    SidebarTreeNode* teamItem = sidebarModel()->teamRows().value(teamKey);
    _sources.forgetTeam(teamKey.first, teamKey.second);
    if (!teamItem) {
        return;
    }

    const QSignalBlocker selectionGuard(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);
    // The current row belongs to the retiring branch even when it has no
    // account/team roles (e.g. a partially populated startup row). Clear it
    // before removing any children. Otherwise QAbstractItemView attempts to
    // select a replacement while handling rowsAboutToBeRemoved.
    for (auto* current = currentItem(); current; current = current->parentNode()) {
        if (current == teamItem) {
            selectionModel()->clear();
            break;
        }
    }
    // Detach before destruction so model observers see a live node.
    if (auto* parent = teamItem->parentNode()) {
        parent->takeChild(parent->indexOfChild(teamItem));
    } else if (const int index = indexOfTopLevelItem(teamItem); index >= 0) {
        takeTopLevelItem(index);
    }
    delete teamItem;
}

void ChannelTree::decorateVirtualDestination(SidebarTreeNode& row)
{
    switch (row.data(ItemDestinationRole).toInt()) {
    case SidebarItem::PersonalDestination: {
        auto* account = accountForId(row.data(ItemAccountIdRole).toString());
        auto* self = account ? account->storage()->loginUser : nullptr;
        if (!self)
            return;
        if (!self->avatar.isNull())
            row.setData(Qt::DecorationRole, QIcon(avatarPixmap(self->avatar)));
        AvatarService::forAccount(*account)->ensureAvatar(*self);
        break;
    }
    case SidebarItem::SavedDestination:
        row.setData(Qt::DecorationRole, QIcon(QStringLiteral(":/icons/bookmark")));
        break;
    case SidebarItem::DraftsDestination:
        row.setData(Qt::DecorationRole, QIcon(QStringLiteral(":/icons/edit")));
        break;
    case SidebarItem::RecentMentionsDestination:
        row.setData(Qt::DecorationRole, recentMentionsIcon(palette()));
        break;
    case SidebarItem::SavedSearchDestination:
        // ChannelItemDelegate resolves the symbolic icon from the live palette.
        break;
    default:
        break;
    }
}

SidebarTreeNode* ChannelTree::personalItemForTeam(const QString& teamId,
                                                  const QString& accountId) const
{
    const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId, teamId};
    auto* team = sidebarModel()->teamRows().value(key, nullptr);
    return team ? sidebarPersonalRow(*team) : nullptr;
}

void ChannelTree::refreshPersonalItems(const QString& accountId)
{
    for (auto it = sidebarModel()->teamRows().cbegin(); it != sidebarModel()->teamRows().cend(); ++it) {
        if (!accountId.isEmpty() && it.key().first != accountId)
            continue;
        const auto context = sidebarContext(it.key().first);
        if (!context.storage)
            continue;
        const auto& storage = *context.storage;
        if (!storage.loginUser)
            continue;
        const BackendUser& self = *storage.loginUser;
        SidebarTreeNode* row = personalItemForTeam(it.key().second, it.key().first);
        if (!row)
            continue;
        const QPixmap pixmap = avatarPixmap(self.avatar);
        if (!pixmap.isNull() || self.avatar.isNull())
            row->setData(Qt::DecorationRole, QIcon(pixmap));
    }
}

SidebarTreeNode* ChannelTree::createChannelItem(const QString& accountId, SidebarTreeNode* teamItem,
                                            SidebarTreeNode& categoryItem, BackendChannel& channel)
{
    auto* item = _sources.insertChannel(accountId,
        teamItem ? teamItem->data(ItemTeamIdRole).toString() : QString(),
        categoryItem, channel);
    if (item)
        decorateChannelItem(*item, channel);
    return item;
}

void ChannelTree::refreshVisiblePresence()
{
    if (!isVisible() || window()->isMinimized() || viewport()->visibleRegion().isEmpty())
        return;

    QHash<QString, QStringList> peers;
    const QRect viewportRect = viewport()->rect();
    for (auto index = indexAt(viewportRect.topLeft()); index.isValid(); index = indexBelow(index)) {
        if (visualRect(index).top() > viewportRect.bottom()) break;
        if (index.data(ItemKindRole).toInt() != ChannelItemKind
            || index.data(ItemChannelTypeRole).toInt() != BackendChannel::directChannel)
            continue;
        const auto id = index.data(ItemAccountIdRole).toString();
        const auto peer = index.data(SidebarItem::UserIdRole).toString();
        auto* account = _sources.account(id);
        if (!account || peer.isEmpty()
            || account->storage()->channelMembershipUnconfirmed(index.data(ItemIdRole).toString()))
            continue;
        peers[id].append(peer);
    }
    // The profile service deduplicates favorites and merged rows and rejects
    // stale replies if a newer WebSocket status arrived during the request.
    for (auto it = peers.cbegin(); it != peers.cend(); ++it) {
        auto* account = _sources.account(it.key());
        auto* session = _sources.backend(it.key());
        if (account && session && account->backend() == session && account->storage()->loginUser)
            UserProfileService::instance(*session).ensureStatuses(it.value());
    }
}

QString ChannelTree::customStatusToolTip(const QModelIndex& index) const
{
    // The semantic row roles identify the user even when its emoji is not
    // yet resolved or does not fit. Never route through the selected server.
    const auto accountId = index.data(ItemAccountIdRole).toString();
    const auto userId = index.data(SidebarItem::UserIdRole).toString();
    const auto* account = accountId.isEmpty() ? nullptr : accountForId(accountId);
    const auto* user = account && !userId.isEmpty()
        ? account->storage()->getUserById(userId) : nullptr;
    if (!user || UserCustomStatus::isExpired(*user))
        return {};

    const auto name = UserCustomStatus::name(*user);
    const auto text = UserCustomStatus::text(*user).trimmed();
    if (name.isEmpty() && text.isEmpty())
        return {};

    // Qt tooltips recognize rich text. Escape all server-provided content.
    // Embed only the already-materialized, account-scoped sidebar pixmap.
    // Never resolve an unknown emoji or load an arbitrary image on hover.
    QString content;
    if (!name.isEmpty()) {
        if (index.data(SidebarItem::CustomStatusNameRole).toString() == name) {
            const auto pixmap = index.data(SidebarItem::CustomStatusEmojiRole).value<QPixmap>();
            QByteArray png;
            QBuffer buffer(&png);
            if (!pixmap.isNull() && buffer.open(QIODevice::WriteOnly) && pixmap.save(&buffer, "PNG")) {
                content = QStringLiteral("<img src=\"data:image/png;base64,%1\" width=\"24\" height=\"24\">")
                    .arg(QString::fromLatin1(png.toBase64()));
            }
        }
        if (content.isEmpty())
            content = QStringLiteral(":") + name.toHtmlEscaped() + QLatin1Char(':');
    }
    if (!text.isEmpty()) {
        if (!content.isEmpty())
            content += QStringLiteral("<br>");
        auto escaped = text.toHtmlEscaped();
        escaped.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
        content += escaped;
    }
    const auto& expiresAt = user->props.customStatus.expiresAt;
    if (!expiresAt.isEmpty() && !expiresAt.startsWith(QStringLiteral("0001-01-01"))) {
        const auto deadline = QDateTime::fromString(expiresAt, Qt::ISODate);
        if (deadline.isValid()) {
            const auto local = QLocale().toString(deadline.toLocalTime(), QLocale::ShortFormat);
            content += QStringLiteral("<br>") + tr("Until %1").arg(local).toHtmlEscaped();
        }
    }
    return QStringLiteral("<p>%1</p>").arg(content);
}

bool ChannelTree::viewportEvent(QEvent* event)
{
    if (threadMode_ && event->type() == QEvent::Hide)
        pauseHistory();
    if (threadMode_ && event->type() == QEvent::Show) {
        changedThreadChannels_.clear();
        threadUpdate_->start(0);
        if (threadMode_ == 1 && !threadUnreadOnly_) {
            historyPaused_ = false;
            historyDelay_->start(400);
        }
    }
    if (event->type() == QEvent::ToolTip && !sidebarDragActive) {
        const auto* help = static_cast<QHelpEvent*>(event);
        const auto index = indexAt(help->pos());
        if (index.data(ItemKindRole).toInt() == SidebarItem::Thread
            && threadBranchAt(help->pos()).isValid()) {
            QToolTip::showText(help->globalPos(), tr("Collapse threads"), viewport(), visualRect(index));
            return true;
        }
        const auto tip = customStatusToolTip(index);
        if (!tip.isEmpty()) {
            QToolTip::showText(help->globalPos(), tip, viewport(), visualRect(index));
            event->accept();
            return true;
        }
    }
    return SidebarTreeView::viewportEvent(event);
}

void ChannelTree::decorateChannelItem(SidebarTreeNode& row, BackendChannel& channel)
{
    auto* account = accountForId(row.data(ItemAccountIdRole).toString());
    if (!account || account->storage() != &channel.storage)
        return;
    if (channel.type == BackendChannel::directChannel) {
        if (auto* user = account->storage()->getUserById(channel.name)) {
            AvatarService::forAccount(*account)->ensureAvatar(*user);
            row.setData(Qt::DecorationRole, QIcon(avatarPixmap(user->avatar)));
            setSidebarStatusEmoji(row, &account->emojiRegistry(), user, font());
        } else {
            row.setData(Qt::DecorationRole, QVariant());
            setSidebarStatusEmoji(row, nullptr, nullptr, font());
        }
    } else {
        row.setData(Qt::DecorationRole, ChannelIcons::conversation(channel.type));
        setSidebarStatusEmoji(row, nullptr, nullptr, font());
    }
}

void ChannelTree::updateDirectUserVisuals(const QString& accountId, const BackendUser& user)
{
    auto* account = accountForId(accountId);
    if (!account || account->storage()->getUserById(user.id) != &user)
        return;
    const auto* channel = account->storage()->getDirectChannelByUserId(user.id);
    if (!channel)
        return;
    const QPixmap pixmap = avatarPixmap(user.avatar);
    if (pixmap.isNull() && !user.avatar.isNull())
        return; // Keep materialized icons on a residency miss.
    const QIcon avatar(pixmap);
    for (SidebarTreeNode* row : sidebarModel()->channelRows().value(
             {accountId, channel->id})) {
        if (row && row->data(ItemKindRole).toInt() == ChannelItemKind) {
            row->setData(Qt::DecorationRole, avatar);
        }
    }
}

void ChannelTree::updateDirectCustomStatusForAccount(const QString& accountId, const BackendUser& user)
{
    auto* account = accountForId(accountId);
    if (!account || account->storage()->getUserById(user.id) != &user)
        return;
    const auto* channel = account->storage()->getDirectChannelByUserId(user.id);
    if (!channel)
        return;
    const auto emoji = sidebarStatusEmoji(&account->emojiRegistry(), &user, font());
    for (SidebarTreeNode* row : sidebarModel()->channelRows().value(
             {accountId, channel->id})) {
        if (row && row->data(ItemKindRole).toInt() == ChannelItemKind) {
            setSidebarStatusEmoji(*row, emoji);
        }
    }
}

void ChannelTree::handleChannelLeaveForAccount(const QString& accountId,
                                               const QString& channelId)
{
    const ScopedId key {accountId, channelId};
    // ChannelPageHost retires the chat independently of sidebar rows.
    const QList<SidebarTreeNode*> items = sidebarModel()->channelRows().value(key);
    if (sidebarDragActive) {
        deferredChanges.channelLeaves.insert(key);
        if (_sharedConversationsRoot)
            deferredChanges.mergedRefresh = true;
        for (SidebarTreeNode* item : items) {
            SidebarTreeNode* category = item ? item->parentNode() : nullptr;
            if (!category) {
                continue;
            }
            const QString teamId = category->data(ItemTeamIdRole).toString();
            if (!teamId.isEmpty()) {
                deferredChanges.teamRefreshes.insert({accountId, teamId});
            }
        }
        return;
    }

    const QSignalBlocker selectionGuard(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);
    for (SidebarTreeNode* item : items) {
        delete item;
    }
}

bool ChannelTree::activateConversation(const QString& channelId, const QString& teamId,
                                       const QString& accountId, bool selectRow)
{
    if (accountId.isEmpty() && _visibleAccountRootIds.size() > 1) return false;
    const QString id = accountId.isEmpty() ? boundAccountId() : accountId;
    auto* account = accountForId(id);
    auto* channel = account ? account->storage()->getChannelById(channelId) : nullptr;
    if (!channel || !accountVisible(id) || account->storage()->channelMembershipUnconfirmed(channelId))
        return false;

    const auto context = selectRow ? selectChannelForAccount(channelId, id) : teamId;
    // A tree without a page host delegates activation through conversationOpenRequested.
    const bool delegated = !_channelPages;
    return activateConversation(*account, *channel, context) || delegated;
}

ChatArea* ChannelTree::activateConversation(Account& account, BackendChannel& channel,
                                            const QString& teamId, const ChannelPostTarget* target)
{
    if (!_channelPages) {
        emit conversationOpenRequested(account.id(), channel.id);
        return nullptr;
    }
    QPointer<ChatArea> page = _channelPages->activate(
        account, channel, teamContextFor(channel, teamId), target);
    if (page)
        emit channelActivated();
    return page.data();
}

bool ChannelTree::stepConversation(int direction, bool unreadOnly, bool firstMatch)
{
    // Walk in visual order, from the view root. Keep collapsed categories
    // collapsed even when an unread shortcut targets one of their children.
    QVector<SidebarTreeNode*> rows;
    const auto collect = [&](auto&& visit, SidebarTreeNode* parent) -> void {
        for (int i = 0; i < parent->childCount(); ++i) {
            auto* row = parent->childNode(i);
            if (isNodeHidden(row)) continue;
            if (row->data(ItemKindRole).toInt() == ChannelItemKind)
                rows.append(row);
            else if (isNodeExpanded(row) || unreadOnly || firstMatch)
                visit(visit, row);
            if (firstMatch && !rows.isEmpty()) return;
        }
    };
    auto* root = itemFromIndex(rootIndex());
    collect(collect, root ? root : sidebarModel()->rootNode());
    const int count = int(rows.size());
    const auto current = [this](const SidebarTreeNode* row) {
        return row->data(ItemIdRole).toString() == projectedChannelId_
            && row->data(ItemAccountIdRole).toString() == projectedAccountId_;
    };
    int position = direction > 0 ? -1 : count;
    if (!firstMatch) {
        for (int i = 0; i < count; ++i) {
            if (rows[i] == currentItem()) { position = i; break; }
            if (current(rows[i])) position = i;
        }
    }
    for (int i = 0; i < count; ++i) {
        position = (position + direction + count) % count;
        auto* row = rows[position];
        if (!firstMatch && (current(row) || row == currentItem())) continue;
        if (unreadOnly && !row->data(ItemUnreadRole).toBool()) continue;
        return openChannelForAccount(row->data(ItemIdRole).toString(), row->data(ItemAccountIdRole).toString());
    }
    return false;
}

bool ChannelTree::activateChannelItem(SidebarTreeNode* item)
{
    if (!item) return false;

    const int kind = item->data(ItemKindRole).toInt();
    if (kind == SidebarItem::Thread) return activateThread(item);
    if (threadMode_ && threadSelected_ && (kind == ChannelItemKind || kind == VirtualDestinationItemKind))
        setThreadArea(threadArea_, false);
    if (kind == VirtualDestinationItemKind) {
        projectedChannelId_.clear();
        projectedAccountId_.clear();
        activateVirtualDestination(item);
        return true;
    }
    if (kind != ChannelItemKind || item->data(ItemIdRole).toString().isEmpty()) return false;

    Backend* owner = backendForRow(item);
    const QString accountId = item->data(ItemAccountIdRole).toString();
    if (owner) {
        BackendChannel* personal = owner->getStorage().getDirectChannelByUserId(
            owner->getLoginUser().id);
        if (personal && item->data(ItemIdRole).toString() == personal->id) {
            if (SidebarTreeNode* alias = personalItemForTeam(
                    item->data(ItemTeamIdRole).toString(), accountId)) {
                setCurrentItem(alias);
                return true;
            }
        }
    }

    // Selecting a search result never changes the persistent category.

    return activateConversation(item->data(ItemIdRole).toString(),
                                item->data(ItemTeamIdRole).toString(), accountId);
}

SidebarTreeNode* ChannelTree::destinationRow(const QString& accountId, int destination) const
{
    if (accountId.isEmpty() || !accountVisible(accountId))
        return nullptr;
    const auto& teams = sidebarModel()->teamRows();
    auto* team = teams.value({accountId, selectedTeamForAccount(accountId)});
    if (!team) {
        for (auto it = teams.cbegin(); it != teams.cend(); ++it) {
            if (it.key().first == accountId) {
                team = it.value();
                break;
            }
        }
    }
    for (int i = 0; team && i < team->childCount(); ++i) {
        auto* row = team->childNode(i);
        if (row->data(ItemKindRole).toInt() == VirtualDestinationItemKind
            && row->data(ItemDestinationRole).toInt() == destination)
            return row;
    }
    return nullptr;
}

void ChannelTree::openDestination(const QString& accountId, int destination)
{
    auto* row = destinationRow(accountId, destination);
    if (!row || sidebarDragActive)
        return;
    // Retain the logical selection for the asynchronous self-DM creation guard.
    if (currentItem() == row)
        activateChannelItem(row);
    else
        setCurrentItem(row);
}

void ChannelTree::activateVirtualDestination(SidebarTreeNode* item)
{
    if (!item || item->data(ItemKindRole).toInt() != VirtualDestinationItemKind)
        return;
    const QString accountId = item->data(ItemAccountIdRole).toString();
    auto* account = accountForId(accountId);
    if (!account || !account->storage()->loginUser)
        return;
    const int destination = item->data(ItemDestinationRole).toInt();
    if (destination == SidebarItem::SavedSearchDestination) {
        emit savedSearchRequested(accountId, item->data(ItemIdRole).toString());
        return;
    }
    if (destination == SidebarItem::SavedDestination
        || destination == SidebarItem::DraftsDestination
        || destination == SidebarItem::RecentMentionsDestination) {
        const QString teamId = item->data(ItemTeamIdRole).toString();
        emit virtualDestinationRequestedForAccount(
            accountId.isEmpty() ? boundAccountId() : accountId, destination, teamId);
        return;
    }
    if (destination != SidebarItem::PersonalDestination) {
        return;
    }

    BackendChannel* channel = account->storage()->getDirectChannelByUserId(
        account->storage()->loginUser->id);
    if (!channel) {
        auto* owner = backendForRow(item);
        if (!owner) return;
        const QString teamId = item->data(ItemTeamIdRole).toString();
        QPointer<ChannelTree> guard(this);
        QPointer<Backend> ownerGuard(owner);
        owner->createDirectChannel(owner->getLoginUser(),
            [guard, ownerGuard, teamId, accountId](BackendChannel&) {
                if (!guard || !ownerGuard
                    || guard->backendForAccount(accountId) != ownerGuard.data())
                    return;
                SidebarTreeNode* currentPersonal = guard->personalItemForTeam(
                    teamId, accountId);
                if (!currentPersonal)
                    return;
                guard->_sources.refreshPersonalRows(*guard->sidebarModel(), accountId);
                // Only the selected destination may activate after a reply.
                if (guard->currentItem() == currentPersonal)
                    guard->activateVirtualDestination(currentPersonal);
            });
        return;
    }

    _sources.refreshPersonalRows(*sidebarModel(), accountId);
    activateConversation(channel->id, item->data(ItemTeamIdRole).toString(),
                         accountId);
}

void ChannelTree::setChatAreaStackedWidget (QStackedWidget* stackedWidget)
{
    _channelPages = stackedWidget ? &ChannelPageHost::instance(*stackedWidget) : nullptr;
}

void ChannelTree::openChannel(QString channelID)
{
    if (_visibleAccountRootIds.size() > 1)
        return;
    openChannelForAccount(std::move(channelID), boundAccountId());
}

bool ChannelTree::openChannelForAccount(QString channelID, const QString& accountId)
{
    return activateConversation(channelID, {}, accountId, true);
}

QString ChannelTree::selectChannelForAccount(const QString& channelID, const QString& accountId)
{
    if (accountId.isEmpty() && _visibleAccountRootIds.size() > 1) return {};
    const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId, channelID};
    if (!accountVisible(key.first)) return {};
    if (sidebarDragActive) {
        deferredChanges.openChannel(key);
        return {};
    }
    projectedChannelId_ = channelID;
    projectedAccountId_ = key.first;
    Backend* owner = backendForAccount(key.first);
    auto it = sidebarModel()->channelRows().constFind(key);
    SidebarTreeNode* item = nullptr;

    if (it != sidebarModel()->channelRows().cend() && !it.value().isEmpty()) {
        item = it.value().front();
        if (_visibleAccountRootIds.size() > 1) {
            const QString selected = selectedTeamForAccount(key.first);
            for (auto* candidate : it.value()) {
                if (candidate && candidate->data(ItemTeamIdRole).toString() == selected) {
                    item = candidate;
                    break;
                }
            }
        }
        if (owner) {
            if (auto* root = itemFromIndex(rootIndex()); root && backendForRow(root) == owner) {
                const QString teamId = root->data(ItemTeamIdRole).toString();
                for (auto* candidate : it.value()) {
                    if (candidate && candidate->data(ItemTeamIdRole).toString() == teamId) {
                        item = candidate;
                        break;
                    }
                }
            }
        }
        auto* current = currentItem();
        if (_sharedConversationsRoot && current && it.value().contains(current)
            && (current->parentNode() == _sharedConversationsRoot
                || teamRootVisible(key.first, current->data(ItemTeamIdRole).toString()))) {
            item = current;
        } else if (_sharedConversationsRoot) {
            for (SidebarTreeNode* candidate : it.value()) {
                if (candidate && candidate->parentNode() == _sharedConversationsRoot) {
                    item = candidate;
                    break;
                }
            }
        }
    } else if (owner) {
        BackendChannel* personal = owner->getStorage().getDirectChannelByUserId(
            owner->getLoginUser().id);
        if (personal && personal->id == channelID) {
            // Programmatic navigation (permalinks, Saved/Search results, etc.)
            // must resolve the self-DM even when its ordinary server row is
            // absent or suppressed in Favorites. Prefer the currently selected
            // team's Personal row, otherwise use the first available one.
            SidebarTreeNode* current = currentItem();
            SidebarTreeNode* teamItem = current;
            while (teamItem && teamItem->data(ItemKindRole).toInt()
                        != TeamItemKind) {
                teamItem = teamItem->parentNode();
            }
            if (teamItem && teamItem->data(ItemKindRole).toInt() == TeamItemKind
                && teamItem->data(ItemAccountIdRole).toString() == key.first) {
                item = personalItemForTeam(
                    teamItem->data(ItemTeamIdRole).toString(), key.first);
            }
            if (!item) {
                for (auto teamIt = sidebarModel()->teamRows().cbegin(); teamIt != sidebarModel()->teamRows().cend(); ++teamIt) {
                    if (teamIt.key().first != key.first)
                        continue;
                    item = personalItemForTeam(teamIt.key().second, key.first);
                    if (item)
                        break;
                }
            }
        }
    }

    // Reflect semantic navigation without triggering another activation.
    // A missing or filtered-out row is a valid state for an open conversation.
    const QString teamId = item ? item->data(ItemTeamIdRole).toString() : QString();
    projectSelection(item);
    return teamId;
}

void ChannelTree::projectSelection(SidebarTreeNode* item)
{
    // Never let QTreeView::setCurrentIndex expand a collapsed ancestor.
    for (auto* ancestor = item; ancestor; ancestor = ancestor->parentNode()) {
        if (indexFromItem(ancestor) == rootIndex() || !indexFromItem(ancestor).isValid())
            break;
        if (isNodeHidden(ancestor)) {
            item = nullptr;
            continue;
        }
        if (ancestor->data(ItemKindRole).toInt() == CategoryItemKind
            && SidebarChannelSources::branchCollapsed(_accountManager, *ancestor)
            && (!categoryShowsUnread(ancestor) || !item))
            item = ancestor;
        else if (ancestor != item && !isNodeExpanded(ancestor))
            item = ancestor;
    }
    if (item && SidebarItem::isCategory(item->data(ItemKindRole).toInt()))
        item = nullptr;
    const QScopedValueRollback<bool> projecting(renderingSidebar, true);
    setCurrentItem(item, 0, item ? QItemSelectionModel::ClearAndSelect : QItemSelectionModel::Clear);
}

void ChannelTree::showContextMenu (const QPoint& pos)
{
	SidebarTreeNode* item = itemAt(pos);
    if (item && item->data(ItemKindRole).toInt() == SidebarItem::ThreadBranch)
        item = item->parentNode();
    if (!item) {
        return;
    }
    if (item->data(ItemKindRole).toInt() == CategoryItemKind) {
        showCategoryMenu(item->data(ItemAccountIdRole).toString(),
                         item->data(ItemTeamIdRole).toString(),
                         item->data(ItemIdRole).toString());
        return;
    }

    const int kind = item->data(ItemKindRole).toInt();
    if (kind == VirtualDestinationItemKind
        && item->data(ItemDestinationRole).toInt() == SidebarItem::SavedSearchDestination) {
        const QPointer<Account> owner(accountForId(item->data(ItemAccountIdRole).toString()));
        const auto id = item->data(ItemIdRole).toString();
        QMenu menu(this);
        menu.addAction(tr("Remove from Favorites"), [owner, id] {
            if (owner)
                owner->removeSavedSearch(id);
        });
        menu.exec(viewport()->mapToGlobal(pos));
        return;
    }
    if (kind != TeamItemKind && kind != ChannelItemKind && kind != SidebarItem::Thread) {
        return;
    }

    const QPoint globalPos = mapToGlobal(pos) + QPoint(25, 15);
    if (kind == TeamItemKind)
        showTeamContextMenu(*item, globalPos);
    else
        showConversationContextMenu(*item, globalPos);
}

bool ChannelTree::hasChannelPage(const QString& accountId, const QString& channelId) const
{
    if (!_channelPages)
        return false;
    auto* account = accountForId(accountId);
    auto* channel = account ? account->storage()->getChannelById(channelId) : nullptr;
    return channel && _channelPages->pageFor(*channel);
}

ChatArea* ChannelTree::getCurrentPage ()
{
    return _channelPages ? _channelPages->currentPage() : nullptr;
}

QString ChannelTree::teamContextFor(const BackendChannel& channel, const QString& preferred) const
{
    if (channel.team)
        return channel.team->id;
    const auto& storage = channel.storage;
    if (!preferred.isEmpty() && storage.getTeamById(preferred))
        return preferred;
    // The root is scoped to a specific account, even when remote IDs collide.
    if (auto* root = itemFromIndex(rootIndex())) {
        auto* owner = backendForRow(root);
        const QString teamId = root->data(ItemTeamIdRole).toString();
        if (owner && &owner->getStorage() == &storage && storage.getTeamById(teamId))
            return teamId;
    }
    if (_channelPages) {
        if (auto* page = _channelPages->pageFor(channel)) {
            const QString teamId = page->teamContextId();
            if (!teamId.isEmpty())
                return teamId;
        }
        if (auto* page = _channelPages->currentPage()) {
            if (page->account()->storage() == &storage) {
                const QString teamId = page->teamContextId();
                if (!teamId.isEmpty())
                    return teamId;
            }
        }
    }
    if (_visibleAccountRootIds.size() > 1) {
        for (const auto& id : _visibleAccountRootIds) {
            auto* account = accountForId(id);
            const QString selected = selectedTeamForAccount(id);
            if (account && account->storage() == &storage && storage.getTeamById(selected))
                return selected;
        }
    }
    // A merged DM/GM row has no team of its own. Choose a team from its
    // own account when no more specific navigation context exists.
    return storage.teams.empty() ? QString() : storage.teams.begin()->second.id;
}

const BackendChannel* ChannelTree::currentChannelFor(const Storage& storage)
{
    auto* page = getCurrentPage();
    return page && &page->getChannel().storage == &storage ? &page->getChannel() : nullptr;
}

void ChannelTree::showCategoryMenu(const QString& accountId, const QString& teamId,
                                   const QString& categoryId)
{
    Backend* owner = backendForAccount(accountId);
    if (!owner || teamId.isEmpty() || categoryId.isEmpty())
        return;
    QPointer<Backend> ownerGuard(owner);
    auto* model = sidebarContext(accountId).model;
    if (!model)
        return;
    auto& sidebar = *model;
    const SidebarTeamState* state = sidebar.teamState(teamId);
    const SidebarCategory* category = state ? state->category(categoryId) : nullptr;
    if (!category) {
        return;
    }

    const bool custom = category->isCustom();
    auto categoryRow = [&]() -> SidebarTreeNode* {
        auto* team = sidebarModel()->teamRows().value(
            {accountId.isEmpty() ? boundAccountId() : accountId, teamId}, nullptr);
        for (int i = 0; team && i < team->childCount(); ++i) {
            auto* row = team->childNode(i);
            if (row->data(ItemKindRole).toInt() == CategoryItemKind
                && row->data(ItemIdRole).toString() == categoryId)
                return row;
        }
        return nullptr;
    };
    const auto* categoryNode = categoryRow();
    const bool collapsed = categoryNode ? SidebarChannelSources::branchCollapsed(_accountManager, *categoryNode)
                               : category->collapsed;
    const QString currentSorting = category->effectiveSorting();

    QMenu menu(this);
    QAction* read = menu.addAction(
        IconUtils::menuIcon(QStringLiteral(":/icons/text-check")),
        tr("Mark category as read"));
    if (auto* account = accountForId(accountId))
        ConversationActionsMenu::addNotifications(menu, *account, categoryId, teamId);
    QAction* collapse = menu.addAction(
        collapsed ? tr("Expand category") : tr("Collapse category"));
    if (custom) {
        menu.addSeparator();
    }
    QAction* rename = custom
        ? menu.addAction(IconUtils::menuIcon(QStringLiteral(":/icons/edit")),
                         tr("Rename category")) : nullptr;
    QAction* remove = custom
        ? menu.addAction(IconUtils::menuIcon(QStringLiteral(":/icons/trash")),
                         tr("Delete category")) : nullptr;

    menu.addSeparator();
    const QString sortLabel = currentSorting == QLatin1String("manual")
        ? tr("Manually") : currentSorting == QLatin1String("recent")
            ? tr("Recent activity") : tr("Alphabetically");
    QMenu* sortMenu = menu.addMenu(tr("Sort: %1").arg(sortLabel));
    QAction* alpha = sortMenu->addAction(tr("Alphabetically"));
    QAction* recent = sortMenu->addAction(tr("Recent activity"));
    QAction* manual = !category->supportsManualSort()
        ? nullptr : sortMenu->addAction(tr("Manually"));
    for (QAction* action : {alpha, recent}) {
        action->setCheckable(true);
    }
    if (manual) {
        manual->setCheckable(true);
    }
    alpha->setChecked(currentSorting == QLatin1String("alpha"));
    recent->setChecked(currentSorting == QLatin1String("recent"));
    if (manual) {
        manual->setChecked(currentSorting == QLatin1String("manual"));
    }

    menu.addSeparator();
    QAction* create = menu.addAction(
        IconUtils::menuIcon(QStringLiteral(":/icons/add")),
        tr("Create category"));

    QAction* chosen = menu.exec(QCursor::pos());
    // Modal menus run a nested event loop: the owning account can disconnect
    // while it is open. Never apply its choice to another server.
    if (!chosen || !ownerGuard || backendForAccount(accountId) != ownerGuard.data())
        return;

    // The server may have delivered a new category snapshot while the menu's
    // modal event loop was running. Resolve again by stable category id.
    SidebarTeamState* liveState = sidebar.teamState(teamId);
    const SidebarCategory* liveCategory = liveState
        ? liveState->category(categoryId) : nullptr;
    if (!liveCategory) {
        return;
    }
    const auto updateFinished = [guard = QPointer<ChannelTree>(this)](bool success) {
        if (!success && guard)
            QMessageBox::warning(guard, QObject::tr("Category update"),
                                 QObject::tr("Could not update this category."));
    };
    const auto update = [&sidebar, updateFinished](SidebarCategory changed) {
        sidebar.updateCategory(changed, {}, [updateFinished] { updateFinished(false); });
    };

    if (chosen == read) {
        QPointer<ChannelTree> guard(this);
        sidebar.markCategoryRead(teamId, categoryId, [guard](bool success) {
            if (!success && guard) {
                QMessageBox::warning(guard, QObject::tr("Mark category as read"),
                                     QObject::tr("Could not mark the category as read."));
            }
        });
    } else if (chosen == collapse) {
        if (auto* target = categoryRow()) {
            if (categoryShowsUnread(target)) {
                toggleUnreadCategory(target);
            } else {
                const bool wasCollapsed = categoryIsCollapsed(target);
                setCategoryCollapsed(target, !wasCollapsed);
                // Updating server categories may reconcile the tree synchronously.
                if (auto* current = categoryRow()) {
                    const QScopedValueRollback<bool> guard(renderingSidebar, true);
                    setNodeExpanded(current, branchExpandedForPresentation(*current));
                }
            }
        } else {
            SidebarCategory changed = *liveCategory;
            changed.collapsed = !changed.collapsed;
            update(std::move(changed));
        }
    } else if (chosen == rename && custom) {
        bool accepted = false;
        const QString name = QInputDialog::getText(
            this, tr("Rename category"), tr("Category name:"),
            QLineEdit::Normal, liveCategory->displayName, &accepted).trimmed();
        if (accepted && !name.isEmpty() && name != liveCategory->displayName) {
            SidebarCategory changed = *liveCategory;
            changed.displayName = name;
            update(std::move(changed));
        }
    } else if (chosen == remove && custom) {
        // A visually empty category can still own hidden/capped conversations.
        // Skip confirmation only when the SERVER membership list is empty.
        const bool empty = liveCategory->channelIds.isEmpty();
        if (empty || QMessageBox::question(
                this, tr("Delete category"),
                tr("Delete this category? Its conversations will return to their default categories."))
            == QMessageBox::Yes) {
            QPointer<ChannelTree> guard(this);
            sidebar.deleteCategory(teamId, categoryId, [guard](bool success) {
                if (!success && guard) {
                    QMessageBox::warning(guard, QObject::tr("Delete category"),
                                         QObject::tr("Could not delete this category."));
                }
            });
        }
    } else if (chosen == alpha || chosen == recent
               || (manual && chosen == manual)) {
        const QString sorting = chosen == alpha ? QStringLiteral("alpha")
            : chosen == recent ? QStringLiteral("recent")
                               : QStringLiteral("manual");
        sidebar.setCategorySorting(teamId, categoryId, sorting, updateFinished);
    } else if (chosen == create) {
        bool accepted = false;
        const QString name = QInputDialog::getText(
            this, tr("Create category"), tr("Category name:"),
            QLineEdit::Normal, QString(), &accepted).trimmed();
        if (accepted && !name.isEmpty()) {
            QPointer<ChannelTree> guard(this);
            // The category is placed above the one whose menu was used,
            // and that order is persisted with the server's /order endpoint.
            sidebar.createCategory(teamId, name, {}, categoryId, [guard] {
                if (guard) {
                    QMessageBox::warning(
                        guard, QObject::tr("Create category"),
                        QObject::tr("Could not create or position this category."));
                }
            });
        }
    }
}

void ChannelTree::setCategoryCollapsed(SidebarTreeNode* item, bool collapsed)
{
    if (!item)
        return;
    SidebarChannelSources::saveBranchCollapsed(_accountManager, *item, collapsed);
    if (item->data(ItemKindRole).toInt() != CategoryItemKind)
        return;
    // The View's logical state is usable even while its account is offline.
    // Persist to the server when a live owner is available.
    if (auto* owner = backendForRow(item)) {
        const QString teamId = item->data(ItemTeamIdRole).toString();
        const QString categoryId = item->data(ItemIdRole).toString();
        if (auto* model = sidebarContext(accountIdForBackend(owner)).model)
            model->setCategoryCollapsed(teamId, categoryId, collapsed);
    }
    emit categoryPresentationChanged();
}

bool ChannelTree::moveChannel(SidebarTreeNode* item,
                              const QString& targetCategoryId,
                              const QString& targetChannelId,
                              bool afterTarget,
                              bool explicitPosition)
{
    if (!item || !item->parentNode() || targetCategoryId.isEmpty())
        return false;
    auto* owner = backendForRow(item);
    if (!owner)
        return false;
    const auto* parent = item->parentNode();
    const QString teamId = parent->data(ItemTeamIdRole).toString();
    auto* model = sidebarContext(scopedId(teamId, item).first).model;
    if (!model)
        return false;
    const auto* current = currentChannelFor(owner->getStorage());
    return model->moveChannelRelative(teamId, parent->data(ItemIdRole).toString(),
        targetCategoryId, item->data(ItemIdRole).toString(), targetChannelId,
        afterTarget, explicitPosition, current ? current->id : QString());
}

bool ChannelTree::resolveChannelDropTarget(SidebarTreeNode* source,
                                           const QPoint& pos,
                                           SidebarTreeNode*& targetCategoryItem,
                                           QString& targetChannelId,
                                           bool& afterTarget) const
{
    targetCategoryItem = nullptr;
    targetChannelId.clear();
    afterTarget = false;
    if (!source || source->data(ItemKindRole).toInt() != ChannelItemKind) {
        return false;
    }

    SidebarTreeNode* target = itemAt(pos);
    if (!target || target == source) {
        return false;
    }

    if (target->data(ItemKindRole).toInt() == SidebarItem::Thread
        || target->data(ItemKindRole).toInt() == SidebarItem::ThreadBranch)
        target = target->parentNode();
    if (!target || target == source) return false;
    const int targetKind = target->data(ItemKindRole).toInt();
    if (targetKind == ChannelItemKind) {
        targetCategoryItem = target->parentNode();
        targetChannelId = target->data(ItemIdRole).toString();
        QRect rect = visualItemRect(target);
        const auto geometry = _channelDelegate->dragGeometry(indexFromItem(target));
        rect.adjust(0, geometry.before, 0, -geometry.after);
        afterTarget = rect.isValid() && pos.y() >= rect.center().y();
    } else if (targetKind == CategoryItemKind) {
        targetCategoryItem = target;
    } else if (targetKind == VirtualDestinationItemKind) {
        // The leading local block has no server category ordinal. A drop on a
        // destination is therefore rejected rather than translated into a
        // Mattermost category/channel mutation.
        return false;
    } else {
        return false;
    }

    SidebarTreeNode* sourceCategoryItem = source->parentNode();
    SidebarTreeNode* sourceTeamItem = sourceCategoryItem ? sourceCategoryItem->parentNode() : nullptr;
    return targetCategoryItem
        && targetCategoryItem->data(ItemKindRole).toInt() == CategoryItemKind
        && backendForRow(targetCategoryItem) == backendForRow(source)
        && backendForRow(source) != nullptr
        && sourceTeamItem
        && targetCategoryItem->parentNode() == sourceTeamItem;
}

bool ChannelTree::moveCategory(SidebarTreeNode* item,
                               const QString& targetCategoryId,
                               bool afterTarget)
{
    if (!item || targetCategoryId.isEmpty()
        || item->data(ItemKindRole).toInt() != CategoryItemKind
        || !backendForRow(item))
        return false;
    const QString teamId = item->data(ItemTeamIdRole).toString();
    if (auto* model = sidebarContext(scopedId(teamId, item).first).model)
        return model->moveCategoryRelative(teamId, item->data(ItemIdRole).toString(),
                                    targetCategoryId, afterTarget);
    return false;
}

bool ChannelTree::resolveCategoryDropTarget(SidebarTreeNode* source,
                                            const QPoint& pos,
                                            SidebarTreeNode*& targetCategoryItem,
                                            bool& afterTarget) const
{
    targetCategoryItem = nullptr;
    afterTarget = false;
    if (!source || source->data(ItemKindRole).toInt() != CategoryItemKind
        || !source->parentNode() || categoryDragBoundaries.isEmpty()) {
        return false;
    }

    // Match AnyKeep's GenericReorderController: compare the dragged block's
    // leading edge against insertion boundaries computed after removing the
    // source. Nearest-boundary selection means a neighbour moves once the
    // leading edge has crossed half of that neighbour's extent. Moving up and
    // down therefore naturally use the two different half-overlap thresholds.
    const int probe = SidebarDragScrollPolicy::categoryProbe(
        draggedBlockStartLogicalY, pos.y(), dragStartPointerY,
        dragViewportScrollPixels);
    const CategoryDragBoundary* boundary = nearestCategoryDragBoundary(probe);
    if (!boundary || !boundary->targetCategory.isValid()) {
        return false;
    }

    targetCategoryItem = itemFromIndex(boundary->targetCategory);
    afterTarget = boundary->afterTarget;
    return targetCategoryItem
        && targetCategoryItem->data(ItemKindRole).toInt() == CategoryItemKind
        && backendForRow(targetCategoryItem) == backendForRow(source)
        && backendForRow(source) != nullptr
        && targetCategoryItem->parentNode() == source->parentNode();
}

bool ChannelTree::updateDragTargetAt(const QPoint& pos)
{
    // Called for both native dragMove events and scrolling driven by our own
    // timer/wheel handler. Do not call SidebarTreeView::dragMoveEvent(): its
    // internal drop indicator would conflict with our animated structural gap.
    if (!sidebarDragActive) {
        return false;
    }

    SidebarTreeNode* source = nullptr;
    if (!dragSourceIndexes.isEmpty() && dragSourceIndexes.front().isValid()) {
        source = itemFromIndex(dragSourceIndexes.front());
    }
    if (!source) {
        const auto selected = selectedItems();
        source = selected.size() == 1 ? selected.front() : currentItem();
    }

    if (source && source->data(ItemKindRole).toInt() == CategoryItemKind) {
        SidebarTreeNode* targetCategoryItem = nullptr;
        bool afterTarget = false;
        if (!resolveCategoryDropTarget(source, pos, targetCategoryItem, afterTarget)) {
            restoreSourceDropGap(true);
            return false;
        }
        if (!categoryDropChangesPosition(source, targetCategoryItem, afterTarget)) {
            ensureDragSourceVisuals(source);
            restoreSourceDropGap(true);
            return true;
        }
        bool gapAfter = afterTarget;
        SidebarTreeNode* anchor = categoryDropGapAnchor(
            targetCategoryItem, afterTarget, gapAfter);
        updateDragVisuals(source, anchor, gapAfter);
        return true;
    }

    SidebarTreeNode* targetCategoryItem = nullptr;
    QString targetChannelId;
    bool afterTarget = false;
    if (!resolveChannelDropTarget(source, pos, targetCategoryItem,
                                  targetChannelId, afterTarget)) {
        restoreSourceDropGap(true);
        return false;
    }

    if (!channelDropChangesPosition(source, targetCategoryItem,
                                    targetChannelId, afterTarget)) {
        ensureDragSourceVisuals(source);
        restoreSourceDropGap(true);
        return true;
    }
    bool gapAfter = afterTarget;
    SidebarTreeNode* anchor = channelDropGapAnchor(
        source, targetCategoryItem, targetChannelId, afterTarget, gapAfter);
    updateDragVisuals(source, anchor, gapAfter);
    return true;
}

void ChannelTree::dragMoveEvent(QDragMoveEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint pos = event->position().toPoint();
#else
    const QPoint pos = event->pos();
#endif
    if (updateDragTargetAt(pos)) {
        event->setDropAction(Qt::MoveAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void ChannelTree::dropEvent(QDropEvent* event)
{
    SidebarTreeNode* source = nullptr;
    if (!dragSourceIndexes.isEmpty() && dragSourceIndexes.front().isValid()) {
        source = itemFromIndex(dragSourceIndexes.front());
    }
    if (!source) {
        const auto selected = selectedItems();
        source = selected.size() == 1 ? selected.front() : currentItem();
    }
    const QPoint pos = dropEventPosition(event);

    if (source && source->data(ItemKindRole).toInt() == CategoryItemKind) {
        SidebarTreeNode* targetCategoryItem = nullptr;
        bool afterTarget = false;
        if (!resolveCategoryDropTarget(source, pos, targetCategoryItem, afterTarget)) {
            resetDragVisuals(false);
            event->ignore();
            return;
        }

        const QString targetCategoryId = targetCategoryItem->data(ItemIdRole).toString();
        if (!categoryDropChangesPosition(source, targetCategoryItem, afterTarget)) {
            resetDragVisuals(false);
            event->setDropAction(Qt::MoveAction);
            event->accept();
            return;
        }
        resetDragVisuals(false);
        if (!moveCategory(source, targetCategoryId, afterTarget)) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
        return;
    }

    SidebarTreeNode* targetCategoryItem = nullptr;
    QString targetChannelId;
    bool afterTarget = false;
    if (!resolveChannelDropTarget(source, pos, targetCategoryItem,
                                  targetChannelId, afterTarget)) {
        resetDragVisuals(false);
        event->ignore();
        return;
    }

    const QString targetCategoryId = targetCategoryItem->data(ItemIdRole).toString();
    if (!channelDropChangesPosition(source, targetCategoryItem,
                                    targetChannelId, afterTarget)) {
        resetDragVisuals(false);
        event->setDropAction(Qt::MoveAction);
        event->accept();
        return;
    }
    resetDragVisuals(false);
    if (!moveChannel(source, targetCategoryId, targetChannelId,
                     afterTarget, !targetChannelId.isEmpty())) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::MoveAction);
    event->accept();
}


} // namespace Mattermost
