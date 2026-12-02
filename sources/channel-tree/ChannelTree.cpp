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

#include "ChannelTree.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"

#include <QAbstractItemModel>
#include <algorithm>
#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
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
#include <QSignalBlocker>

#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "ui/UserStatusEmoji.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/ChatArea.h"
#include "navigation/ChannelPageHost.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/SidebarChannelMovePolicy.h"
#include "channel-tree/SidebarManualOrder.h"
#include "ui/IconUtils.h"
#include "channel-tree/SidebarDragScrollPolicy.h"
#include "log.h"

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

QRect dragContentRect(const SidebarTreeNode* item, QRect rect)
{
    if (!item) {
        return rect;
    }
    rect.adjust(0, qMax(0, item->data(SidebarItem::DropGapBeforeRole).toInt()),
                0, -qMax(0, item->data(SidebarItem::DropGapAfterRole).toInt()));
    return rect;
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

} // namespace

ChannelTree::ChannelTree (QWidget* parent)
:SidebarTreeView (parent)
,renderingSidebar(false)
{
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
        if (!renderingSidebar) {
            setCategoryCollapsed(item, false);
        }
    });
    connect(this, &SidebarTreeView::itemCollapsed, this, [this](SidebarTreeNode* item) {
        if (!renderingSidebar) {
            setCategoryCollapsed(item, true);
        }
    });

    auto* categoryDelegate = new ChannelItemDelegate(this);
    setItemDelegate(categoryDelegate);
    connect(categoryDelegate, &ChannelItemDelegate::categoryMenuRequested,
            this, &ChannelTree::showCategoryMenu);
    setMouseTracking(true);
    setDragEnabled(true);
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);
    setDropIndicatorShown(false);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::MoveAction);

    // New server categories, DMs and virtual destinations can arrive long
    // after the MainWindow is bound to a durable account. Stamp inserted
    // SidebarTreeView rows in place; this does not change their identity within
    // the existing tree or replace its Qt item model.
    connect(model(), &QAbstractItemModel::rowsInserted, this,
            [this](const QModelIndex& parent, int first, int last) {
        const QString accountId = parent.isValid()
            ? parent.data(ItemAccountIdRole).toString() : boundAccountId();
        if (accountId.isEmpty())
            return;
        for (int row = first; row <= last; ++row) {
            SidebarTreeNode* item = itemFromIndex(model()->index(row, 0, parent));
            if (item)
                tagAccount(item, accountId);
        }
    });
}

void ChannelTree::tagAccount(SidebarTreeNode* item, const QString& accountId)
{
    if (!item)
        return;
    // Retained rows may already be explicitly bound to another account.
    QString actualId = item->data(ItemAccountIdRole).toString();
    if (actualId.isEmpty()) {
        actualId = accountId;
        item->setData(ItemAccountIdRole, actualId);
    }
    for (int i = 0; i < item->childCount(); ++i)
        tagAccount(item->childNode(i), actualId);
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
        _accountRootLabels = labels;
        for (auto it = _accountRootItems.cbegin(); it != _accountRootItems.cend(); ++it) {
            const QString name = labels.value(it.key(), it.key());
            if (it.value()->text() != name)
                it.value()->setText(name);
        }
        return true;
    }

    // Qt item ownership/parenting changes; channel, team, page and model
    // addresses remain stable. Suppress temporary selection-as-navigation.
    SidebarTreeNode* const selectedRow = currentItem();
    // Account headers are destroyed when switching presentation modes.
    // Never keep their raw pointers alive across the reparenting.
    SidebarTreeNode* const selected = selectedRow
        && selectedRow->data(ItemKindRole).toInt() != AccountRootItemKind
        && selectedRow != _sharedConversationsRoot
        && selectedRow->parentNode() != _sharedConversationsRoot
        ? selectedRow : nullptr;
    const bool selectedBefore = selected && isNodeSelected(selected);
    const QSignalBlocker selectionBlock(this);
    const QScopedValueRollback<bool> renderGuard(renderingSidebar, true);

    // QHash iteration would scramble account groups. Retire roots in the
    // View's defined order, preserving each account's team ordering.
    for (const QString& accountId : _visibleAccountRootIds) {
        SidebarTreeNode* root = _accountRootItems.value(accountId, nullptr);
        if (!root)
            continue;
        while (root->childCount())
            addTopLevelItem(root->childNode(0));
        const int index = indexOfTopLevelItem(root);
        if (index >= 0)
            takeTopLevelItem(index);
        delete root;
    }
    _accountRootItems.clear();
    if (_sharedConversationsRoot && accountIds.size() < 2) {
        // Shared rows are presentation-only; singleton restores the original
        // server category hierarchy instead of keeping duplicate DM rows.
        while (_sharedConversationsRoot->childCount())
            destroySidebarRow(_sharedConversationsRoot->takeChild(0));
        const int index = indexOfTopLevelItem(_sharedConversationsRoot);
        if (index >= 0)
            takeTopLevelItem(index);
        delete _sharedConversationsRoot;
        _sharedConversationsRoot = nullptr;
    }
    _visibleAccountRootIds = accountIds;
    _accountRootLabels = labels;

    if (accountIds.size() > 1) {
        int index = 0;
        for (const QString& accountId : accountIds) {
            auto* root = new SidebarTreeNode;
            root->setData(ItemKindRole, AccountRootItemKind);
            root->setData(ItemIdRole, accountId);
            root->setData(ItemAccountIdRole, accountId);
            root->setText(labels.value(accountId, accountId));
            root->setFlags(root->flags()
                           & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled
                               | Qt::ItemIsEditable));
            QFont font = root->data(Qt::FontRole).value<QFont>();
            font.setBold(true);
            root->setData(Qt::FontRole, font);
            insertTopLevelItem(index++, root);
            setNodeExpanded(root, true);
            _accountRootItems.insert(accountId, root);
        }
    }
    // Collect before moving: traversing top-level items backwards reverses
    // sibling teams when a singleton sidebar becomes a merged View.
    QVector<SidebarTreeNode*> teams;
    teams.reserve(topLevelItemCount());
    for (int i = 0; i < topLevelItemCount(); ++i) {
        SidebarTreeNode* row = topLevelItem(i);
        if (row && row->data(ItemKindRole).toInt() == TeamItemKind)
            teams.push_back(row);
    }
    for (SidebarTreeNode* row : teams)
        attachTeamToAccountRoot(row);
    if (accountIds.size() > 1 && !_sharedConversationsRoot) {
        _sharedConversationsRoot = new SidebarTreeNode;
        _sharedConversationsRoot->setText(tr("Direct Messages"));
        _sharedConversationsRoot->setData(ItemKindRole,
                                          int(SidebarItem::SharedConversations));
        _sharedConversationsRoot->setFlags(
            _sharedConversationsRoot->flags()
            & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
        QFont font = _sharedConversationsRoot->data(Qt::FontRole).value<QFont>();
        font.setBold(true);
        _sharedConversationsRoot->setData(Qt::FontRole, font);
        addTopLevelItem(_sharedConversationsRoot);
        setNodeExpanded(_sharedConversationsRoot, true);
    }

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
        if (backendForAccount(id))
            synchronizeAccountSidebar(id);
    refreshMergedConversations();
    return true;
}

void ChannelTree::attachTeamToAccountRoot(SidebarTreeNode* team)
{
    if (!team || team->data(ItemKindRole).toInt() != TeamItemKind)
        return;
    const QString accountId = team->data(ItemAccountIdRole).toString();
    const bool visible = _visibleAccountRootIds.isEmpty()
        || _visibleAccountRootIds.contains(accountId);
    if (SidebarTreeNode* root = _accountRootItems.value(accountId, nullptr)) {
        if (team->parentNode() != root)
            root->addChild(team);
    }
    setNodeHidden(team, !visible);
}

bool ChannelTree::registerAccount(Account& account)
{
    if (_accountManager)
        return _accountManager->account(account.id()) == &account;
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
    if (accountId.isEmpty() || !account || account->backend() != &backend)
        return false;
    const auto existing = _accountBackends.constFind(accountId);
    if (existing != _accountBackends.cend()
        && existing.value() && existing.value() != &backend)
        return false;
    for (auto it = _accountBackends.cbegin(); it != _accountBackends.cend(); ++it) {
        if (it.key() != accountId && it.value() == &backend)
            return false;
    }
    const bool newSource = existing == _accountBackends.cend()
        || existing.value() != &backend;
    _accountBackends.insert(accountId, &backend);
    if (newSource) {
        QPointer<Backend> guard(&backend);
        connect(&backend, &Backend::onAllTeamChannelsPopulated, this,
                [this, accountId, guard] {
            if (guard && backendForAccount(accountId) == guard.data()
                && _visibleAccountRootIds.contains(accountId)) {
                synchronizeAccountSidebar(accountId);
                refreshMergedConversations();
            }
        });
        connect(&backend.getStorage().directChannels,
                &BackendDirectChannelsTeam::onNewChannel,
                this, &ChannelTree::refreshMergedConversations, Qt::UniqueConnection);
        connect(&backend.getStorage().groupChannels,
                &BackendDirectChannelsTeam::onNewChannel,
                this, &ChannelTree::refreshMergedConversations, Qt::UniqueConnection);
    }
    return true;
}

void ChannelTree::unregisterAccountBackend(const QString& accountId,
                                            const Backend* expected, bool retainAccountData)
{
    const auto it = _accountBackends.constFind(accountId);
    if (it == _accountBackends.cend() || (expected && it.value() != expected))
        return;
    const QSignalBlocker suppressNavigation(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);
    // Suspension retires only the session. Keep the same row objects and the
    // account key; a null session cannot be used for network operations.
    if (retainAccountData && accountForId(accountId)) {
        _accountBackends[accountId].clear();
        refreshMergedConversations();
        return;
    }
    // Logout or account removal invalidates Storage, not just the session.
    const QList<ScopedId> keys = teamToItemMap.keys();
    for (const ScopedId& key : keys)
        if (key.first == accountId)
            removeTeamSidebar(key);
    if (_sharedConversationsRoot) {
        for (int row = _sharedConversationsRoot->childCount() - 1; row >= 0; --row) {
            SidebarTreeNode* item = _sharedConversationsRoot->childNode(row);
            if (item->data(ItemAccountIdRole).toString() == accountId)
                destroySidebarRow(_sharedConversationsRoot->takeChild(row));
        }
    }
    _accountBackends.remove(accountId);
    for (auto userIt = connectedSidebarUsers.begin();
         userIt != connectedSidebarUsers.end();) {
        if (userIt->first == accountId)
            userIt = connectedSidebarUsers.erase(userIt);
        else
            ++userIt;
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
    if (_visibleAccountRootIds.isEmpty() && _accountBackends.size() == 1)
        return _accountBackends.constBegin().key();
    return {};
}

Backend* ChannelTree::backendForAccount(const QString& accountId) const
{
    const QString id = accountId.isEmpty() ? boundAccountId() : accountId;
    return id.isEmpty() ? nullptr : _accountBackends.value(id).data();
}

Backend* ChannelTree::backendForStorage(const Storage& storage) const
{
    for (auto it = _accountBackends.cbegin(); it != _accountBackends.cend(); ++it) {
        Backend* owner = it.value();
        if (owner && &owner->getStorage() == &storage)
            return owner;
    }
    return nullptr;
}

Backend* ChannelTree::backendForUser(const BackendUser& user) const
{
    for (auto it = _accountBackends.cbegin(); it != _accountBackends.cend(); ++it) {
        Backend* owner = it.value();
        if (owner && owner->getStorage().getUserById(user.id) == &user)
            return owner;
    }
    return nullptr;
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
    if (!backend)
        return {};
    for (auto it = _accountBackends.cbegin(); it != _accountBackends.cend(); ++it) {
        if (it.value() == backend)
            return it.key();
    }
    return {};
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
    SidebarTreeNode* teamList = teamToItemMap.value(key, nullptr);
    if (!profileSourcesConnected.contains(&backend)) {
        profileSourcesConnected.insert(&backend);
        QPointer<Backend> ownerGuard(&backend);
        connect(&backend, &QObject::destroyed, this, [this, source = &backend] {
            profileSourcesConnected.remove(source);
        });
        connect(&UserProfileService::instance(backend),
                &UserProfileService::profileResolved, this,
                [this, ownerGuard](const QString& userId) {
            if (!ownerGuard)
                return;
            auto& storage = ownerGuard->getStorage();
            auto* user = storage.getUserById(userId);
            const auto* channel = storage.getDirectChannelByUserId(userId);
            const ScopedId key {accountIdForBackend(ownerGuard.data()),
                                channel ? channel->id : QString()};
            if (!user || !channel || !channelToItemMap.contains(key))
                return;
            bindDirectUser(*ownerGuard.data(), *user);
            updateDirectUserVisuals(*user);
            updateDirectCustomStatus(*user);
        });
        const QPointer<ChannelTree> treeGuard(this);
        connect(&account->emojiRegistry(), &EmojiRegistry::customEmojiAdded,
                &backend, [treeGuard, ownerGuard](const QString& name) {
            if (!treeGuard || !ownerGuard)
                return;
            const QString accountId = treeGuard->accountIdForBackend(ownerGuard.data());
            for (const ScopedId& entry : treeGuard->connectedSidebarUsers) {
                if (entry.first != accountId)
                    continue;
                const BackendUser* user =
                    ownerGuard->getStorage().getUserById(entry.second);
                if (user && UserStatusEmoji::name(*user) == name)
                    treeGuard->updateDirectCustomStatus(*user);
            }
        });
    }

    if (!teamList) {
        teamList = new SidebarTreeNode;
        teamList->setText(team.display_name);
        QFont teamFont;
        teamFont.setBold(true);
        teamList->setData(Qt::FontRole, teamFont);
        teamList->setData(ItemKindRole, TeamItemKind);
        teamList->setData(ItemIdRole, team.id);
        teamList->setData(ItemTeamIdRole, team.id);
        const QString accountId = accountIdForBackend(&backend);
        if (!accountId.isEmpty())
            teamList->setData(ItemAccountIdRole, accountId);
        teamList->setFlags(teamList->flags()
                           & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
        addTopLevelItem(teamList);
        setNodeExpanded(teamList, true);
        teamToItemMap.insert(key, teamList);
        header()->setSectionResizeMode(0, QHeaderView::Stretch);
    } else if (teamList->text() != team.display_name) {
        teamList->setText(team.display_name);
    }
    attachTeamToAccountRoot(teamList);

    // The logical team row survives refreshed snapshots; its BackendTeam
    // signal source may not. Reconnect only when the QObject really changed.
    if (_observedTeams.value(key) != &team) {
        if (BackendTeam* previous = _observedTeams.value(key))
            disconnect(previous, nullptr, this, nullptr);
        _observedTeams.insert(key, &team);
        QPointer<BackendTeam> teamGuard(&team);
        connect(&team, &BackendTeam::onNewChannel, this,
                [this, teamGuard](BackendChannel&) {
            if (!teamGuard) return;
            const auto key = _observedTeams.key(teamGuard);
            if (_observedTeams.value(key) != teamGuard) return;
            auto* backendGuard = backendForAccount(key.first);
            if (!backendGuard) return;
            if (_visibleAccountRootIds.size() > 1
                && !_channelPages) {
                    // The account's own ChannelTree retrieves fresh category
                    // snapshots. A combined View only consumes its cache:
                    // two presenters must not double the server request.
                    if (auto* sidebar = sidebarContext(key.first).model) {
                        if (const SidebarTeamState* state =
                                sidebar->teamState(teamGuard->id)) {
                            if (SidebarTreeNode* row = teamToItemMap.value(
                                    key, nullptr))
                                reconcileTeamSidebar(*backendGuard, *row, *state);
                        }
                    }
                    refreshMergedConversations();
                } else {
                    refreshTeamSidebar(*backendGuard, *teamGuard);
                }
        });
        connect(&team, &BackendTeam::onLeave, this,
                [this, teamGuard] {
            if (!teamGuard) return;
            const auto key = _observedTeams.key(teamGuard);
            if (_observedTeams.value(key) != teamGuard)
                return;
            if (sidebarDragActive) {
                pendingSidebarRefreshTeams.insert(key);
                return;
            }
            removeTeamSidebar(key);
        });
    }

    // Backend loads the account-wide channel catalog after announcing teams.
    // Team members are still fetched only by dialogs that need them.
}

void ChannelTree::synchronizeAccountSidebar(const QString& accountId)
{
    Backend* owner = backendForAccount(accountId);
    if (!owner)
        return;
    auto& storage = owner->getStorage();
    // Idempotent and scoped: do not re-query teams/channels, and do not
    // iterate an unrelated account's storage on a view switch.
    for (auto& entry : storage.teams)
        addTeam(*owner, entry.second);

    const QList<ScopedId> keys = teamToItemMap.keys();
    for (const ScopedId& key : keys) {
        if (key.first == accountId && !storage.getTeamById(key.second))
            removeTeamSidebar(key);
    }

    // Account startup owns retrieval; the View only consumes cached data.
    auto* sidebar = sidebarContext(accountId).model;
    if (!sidebar)
        return;
    observeSidebarSignals(*sidebar);
    for (auto it = teamToItemMap.cbegin(); it != teamToItemMap.cend(); ++it) {
        if (it.key().first != accountId || !it.value())
            continue;
        if (const SidebarTeamState* state = sidebar->teamState(it.key().second)) {
            reconcileTeamSidebar(*owner, *it.value(), *state);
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
    if (!_sharedConversationsRoot || _visibleAccountRootIds.size() < 2
        || sidebarDragActive)
        return;

    struct Entry {
        ScopedId key;
        QPointer<ConversationsManager> sidebar;
        QPointer<BackendChannel> channel;
        quint64 recentAt = 0;
        QString title;
    };
    QVector<Entry> desired;
    for (const QString& accountId : _visibleAccountRootIds) {
        if (!_accountBackends.contains(accountId))
            continue;
        const auto context = sidebarContext(accountId);
        auto* storage = context.storage;
        auto* sidebar = context.model;
        if (!storage || !sidebar)
            continue;
        for (const QString& id : sidebar->visibleDirectConversationIds(currentChannelFor(*storage))) {
            BackendChannel* channel = storage->getChannelById(id);
            if (!channel)
                continue;
            const quint64 recentAt = std::max<quint64>(
                std::max<quint64>(channel->last_post_at, channel->create_at),
                sidebar->channelRecentTime(*channel));
            desired.push_back({{accountId, id}, sidebar, channel,
                               recentAt, channel->display_name});
        }
    }
    const bool alpha = _mergedConversationSorting == QLatin1String("alpha");
    std::sort(desired.begin(), desired.end(),
              [alpha](const Entry& lhs, const Entry& rhs) {
        if (!alpha && lhs.recentAt != rhs.recentAt)
            return lhs.recentAt > rhs.recentAt;
        const int names = QString::compare(lhs.title, rhs.title, Qt::CaseInsensitive);
        if (names != 0)
            return names < 0;
        return lhs.key < rhs.key;
    });

    const QSignalBlocker suppressSelectionSignals(this);
    const QScopedValueRollback<bool> restoring(renderingSidebar, true);
    QMap<ScopedId, SidebarTreeNode*> retained;
    for (int row = 0; row < _sharedConversationsRoot->childCount(); ++row) {
        SidebarTreeNode* item = _sharedConversationsRoot->childNode(row);
        retained.insert({item->data(ItemAccountIdRole).toString(),
                         item->data(ItemIdRole).toString()}, item);
    }
    int row = 0;
    for (const Entry& entry : desired) {
        SidebarTreeNode* item = retained.take(entry.key);
        if (!item) {
            item = createChannelItem(entry.key.first, nullptr,
                                     *_sharedConversationsRoot, *entry.channel);
            if (!item)
                continue;
            // This row is not a server-owned category member; cross-server DnD
            // has no server-side order to persist.
            item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
        }
        if (item->data(ItemAccountIdRole).toString() != entry.key.first)
            item->setData(ItemAccountIdRole, entry.key.first);
        if (item->text() != entry.title)
            updateChannelLabel(*item, *entry.channel, entry.title);
        auto* sidebar = entry.sidebar.data();
        if (sidebar) {
            const bool muted = sidebar->isChannelMuted(*entry.channel);
            const bool unread = sidebar->isChannelUnread(*entry.channel);
            const bool mentioned = sidebar->hasUnreadMention(entry.key.second);
            if (item->data(ItemMutedRole).toBool() != muted)
                item->setData(ItemMutedRole, muted);
            if (item->data(ItemUnreadRole).toBool() != unread)
                item->setData(ItemUnreadRole, unread);
            if (item->data(ItemMentionedRole).toBool() != mentioned)
                item->setData(ItemMentionedRole, mentioned);
        }
        const int previous = _sharedConversationsRoot->indexOfChild(item);
        if (previous != row)
            _sharedConversationsRoot->insertChild(row, item);
        ++row;
    }
    while (_sharedConversationsRoot->childCount() > row)
        destroySidebarRow(_sharedConversationsRoot->takeChild(row));
}

QSet<QString> ChannelTree::sidebarAccountIds() const
{
    QSet<QString> ids;
    for (auto it = _accountBackends.cbegin(); it != _accountBackends.cend(); ++it)
        ids.insert(it.key());
    return ids;
}

ChannelTree::SidebarContext ChannelTree::sidebarContext(const QString& accountId) const
{
    if (auto* account = accountForId(accountId))
        return {account->id(), account->storage(), &account->conversations()};
    return {};
}

ChannelTree::SidebarContext ChannelTree::sidebarContextForSignal() const
{
    const auto* source = sender();
    if (!source)
        return _visibleAccountRootIds.size() > 1 ? SidebarContext{} : sidebarContext(boundAccountId());
    for (const QString& id : sidebarAccountIds()) {
        const auto context = sidebarContext(id);
        if (context.model == source)
            return context;
    }
    return {};
}

void ChannelTree::setConversationSearchTerm(const QString& term)
{
    for (const QString& id : sidebarAccountIds()) {
        if (!accountVisible(id))
            continue;
        const auto context = sidebarContext(id);
        if (!context.model || !context.storage)
            continue;
        auto& sidebar = *context.model;
        const bool wasSearching = sidebar.conversationSearchActive();
        sidebar.setConversationSearchTerm(term);

        if (wasSearching && !sidebar.conversationSearchActive()) {
            BackendChannel* current = nullptr;
            if (auto* page = getCurrentPage()) {
                if (page->account()->storage() == context.storage)
                    current = &page->getChannel();
            } else if (!_channelPages && currentItem()
                       && currentItem()->data(ItemKindRole).toInt() == ChannelItemKind
                       && currentItem()->data(ItemAccountIdRole).toString() == context.accountId) {
                current = context.storage->getChannelById(
                    currentItem()->data(ItemIdRole).toString());
            }
            if (current && (current->type == BackendChannel::directChannel
                            || current->type == BackendChannel::groupChannel))
                sidebar.admitStoredConversation(*current);
        }

        for (auto it = teamToItemMap.cbegin(); it != teamToItemMap.cend(); ++it) {
            auto* team = it.value();
            if (it.key().first != context.accountId || !team)
                continue;
            if (const auto* state = sidebar.teamState(it.key().second))
                reconcileTeamSidebar(context.accountId, sidebar, *team, *state);
        }
    }
    refreshMergedConversations();
}

void ChannelTree::onSidebarCategoriesChanged(const QString& teamId)
{
    const auto context = sidebarContextForSignal();
    if (!context.model)
        return;
    auto* team = teamToItemMap.value({context.accountId, teamId}, nullptr);
    const auto* state = context.model->teamState(teamId);
    if (team && state && context.storage) {
        reconcileTeamSidebar(context.accountId, *context.model, *team, *state);
        emit teamSidebarPopulated(teamId);
    }
}

void ChannelTree::observeSidebarSignals(ConversationsManager& sidebar)
{
    connect(&sidebar, &ConversationsManager::channelMutedChanged,
            this, &ChannelTree::setChannelMutedVisual, Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::channelActivityChanged,
            this, &ChannelTree::refreshChannelUnreadVisual, Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::channelActivityReset,
            this, &ChannelTree::refreshAllChannelActivityVisuals,
            Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::channelMentionedChanged,
            this, &ChannelTree::setChannelMentionedVisual, Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::categoriesChanged, this,
            &ChannelTree::onSidebarCategoriesChanged, Qt::UniqueConnection);
    // Only a merged View has a shared branch; the usual one-account sidebar
    // never traverses other Backends or performs additional work.
    connect(&sidebar, &ConversationsManager::channelActivityChanged, this,
            &ChannelTree::refreshMergedConversations, Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::channelActivityReset, this,
            &ChannelTree::refreshMergedConversations, Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::categoriesChanged, this,
            &ChannelTree::refreshMergedConversations, Qt::UniqueConnection);
    connect(&sidebar, &ConversationsManager::conversationSearchChanged, this,
            &ChannelTree::refreshMergedConversations, Qt::UniqueConnection);
}

void ChannelTree::populateSidebars(Backend& backend)
{
    auto* sidebar = sidebarContext(accountIdForBackend(&backend)).model;
    if (!sidebar)
        return;
    observeSidebarSignals(*sidebar);

    for (auto it = teamToItemMap.cbegin(); it != teamToItemMap.cend(); ++it) {
        // Multiple servers can legitimately use the same remote team ID.
        if (it.value() && it.key().first == accountIdForBackend(&backend)) {
            if (BackendTeam* team = backend.getStorage().getTeamById(it.key().second))
                refreshTeamSidebar(backend, *team);
        }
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

void ChannelTree::observeAccountSidebar(Backend& owner)
{
    if (auto* sidebar = sidebarContext(accountIdForBackend(&owner)).model)
        observeSidebarSignals(*sidebar);
}

void ChannelTree::refreshSidebarTeam(const ScopedId& teamKey)
{
    Backend* owner = backendForAccount(teamKey.first);
    if (!owner)
        return;
    BackendTeam* team = owner->getStorage().getTeamById(teamKey.second);
    if (team)
        refreshTeamSidebar(*owner, *team);
    else
        removeTeamSidebar(teamKey);
}

void ChannelTree::refreshTeamSidebar(Backend& backend, BackendTeam& team)
{
    const QString teamId = team.id;
    QPointer<ChannelTree> treeGuard(this);
    QPointer<Backend> backendGuard(&backend);
    auto* model = sidebarContext(accountIdForBackend(&backend)).model;
    if (!model)
        return;
    model->retrieveCategories(team,
        [treeGuard, backendGuard, teamId](const SidebarTeamState& state) {
            // A delayed server response must not resurrect a disposed sidebar
            // or apply another Backend's matching remote team ID.
            if (!treeGuard || !backendGuard)
                return;
            BackendTeam* liveTeam = backendGuard->getStorage().getTeamById(teamId);
            const ScopedId key {treeGuard->accountIdForBackend(backendGuard.data()), teamId};
            SidebarTreeNode* item = treeGuard->teamToItemMap.value(key, nullptr);
            if (!liveTeam || !item || treeGuard->backendForAccount(key.first) != backendGuard.data())
                return;
            treeGuard->renderTeamSidebar(*backendGuard.data(), *item, state);
            emit treeGuard->teamSidebarPopulated(teamId);
        });
}

void ChannelTree::renderTeamSidebar(Backend& backend, SidebarTreeNode& teamItem,
                                    const SidebarTeamState& state)
{
    reconcileTeamSidebar(backend, teamItem, state);
}

void ChannelTree::removeTeamSidebar(const ScopedId& teamKey)
{
    SidebarTreeNode* teamItem = teamToItemMap.take(teamKey);
    _observedTeams.remove(teamKey);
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
    while (teamItem->childCount() > 0) {
        SidebarTreeNode* row = teamItem->takeChild(0);
        if (!row) {
            continue;
        }

        if (row->data(ItemKindRole).toInt() == CategoryItemKind) {
            while (row->childCount() > 0) {
                destroySidebarRow(row->takeChild(0));
            }
            delete row;
        } else {
            destroySidebarRow(row);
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

SidebarTreeNode* ChannelTree::createCategoryItem(SidebarTreeNode& teamItem, const QString& categoryId,
                                                 const QString& displayName, bool collapsed)
{
    auto* item = new SidebarTreeNode;
    item->setText(displayName);
    item->setData(ItemKindRole, CategoryItemKind);
    item->setData(ItemIdRole, categoryId);
    item->setData(ItemTeamIdRole, teamItem.data(ItemTeamIdRole).toString());
    item->setFlags((item->flags() | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled)
                   & ~Qt::ItemIsEditable);

    QFont font = item->data(Qt::FontRole).value<QFont>();
    font.setBold(true);
    item->setData(Qt::FontRole, font);
    teamItem.addChild(item);
    setNodeExpanded(item, !collapsed);
    return item;
}

SidebarTreeNode* ChannelTree::createPersonalItem(SidebarTreeNode& teamItem,
                                             SidebarTreeNode& parentItem)
{
    auto* account = accountForId(teamItem.data(ItemAccountIdRole).toString());
    if (!account)
        return nullptr;
    auto& storage = *account->storage();
    auto* item = new SidebarTreeNode;
    parentItem.addChild(item);
    item->setData(ItemKindRole, VirtualDestinationItemKind);
    item->setData(ItemIdRole, QStringLiteral("virtual:personal"));
    item->setData(ItemTeamIdRole, teamItem.data(ItemTeamIdRole).toString());
    item->setData(ItemDestinationRole, SidebarItem::PersonalDestination);
    item->setData(ItemChannelTypeRole, BackendChannel::directChannel);
    item->setFlags(item->flags()
                   & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
    item->setText(tr("Personal"));

    const auto* self = storage.loginUser;
    if (!self)
        return item;
    if (auto* channel = storage.getDirectChannelByUserId(self->id))
        item->setData(ItemChannelIdRole, channel->id);
    item->setData(ItemStatusRole, self->status);
    if (!self->avatar.isNull())
        item->setData(Qt::DecorationRole, QIcon(avatarPixmap(self->avatar)));

    connect(self, &BackendUser::onAvatarChanged, this,
            &ChannelTree::refreshPersonalItems, Qt::UniqueConnection);
    connect(self, &BackendUser::onStatusChanged, this,
            &ChannelTree::refreshPersonalItems, Qt::UniqueConnection);
    if (account->avatars())
        account->avatars()->ensureAvatar(*self);
    return item;
}

SidebarTreeNode* ChannelTree::createSavedItem(SidebarTreeNode& teamItem,
                                          SidebarTreeNode& parentItem)
{
    auto* item = new SidebarTreeNode;
    parentItem.addChild(item);
    item->setData(ItemKindRole, VirtualDestinationItemKind);
    item->setData(ItemIdRole, QStringLiteral("virtual:saved"));
    item->setData(ItemTeamIdRole, teamItem.data(ItemTeamIdRole).toString());
    item->setData(ItemDestinationRole, SidebarItem::SavedDestination);
    item->setFlags(item->flags()
                   & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
    item->setText(tr("Saved"));
    item->setData(Qt::DecorationRole, QIcon(QStringLiteral(":/icons/bookmark")));
    return item;
}

SidebarTreeNode* ChannelTree::createDraftsItem(SidebarTreeNode& teamItem,
                                           SidebarTreeNode& parentItem)
{
    auto* item = new SidebarTreeNode;
    parentItem.addChild(item);
    item->setData(ItemKindRole, VirtualDestinationItemKind);
    item->setData(ItemIdRole, QStringLiteral("virtual:drafts"));
    item->setData(ItemTeamIdRole, teamItem.data(ItemTeamIdRole).toString());
    item->setData(ItemDestinationRole, SidebarItem::DraftsDestination);
    item->setFlags(item->flags()
                   & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
    item->setText(tr("Drafts"));
    item->setData(Qt::DecorationRole, QIcon(QStringLiteral(":/icons/edit")));
    return item;
}

SidebarTreeNode* ChannelTree::personalItemForTeam(const QString& teamId,
                                                  const QString& accountId) const
{
    const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId, teamId};
    SidebarTreeNode* teamItem = teamToItemMap.value(key, nullptr);
    if (!teamItem) {
        return nullptr;
    }

    for (int rowIndex = 0; rowIndex < teamItem->childCount(); ++rowIndex) {
        SidebarTreeNode* row = teamItem->childNode(rowIndex);
        if (row
            && row->data(ItemKindRole).toInt() == VirtualDestinationItemKind
            && row->data(ItemDestinationRole).toInt()
                == SidebarItem::PersonalDestination) {
            return row;
        }
    }
    return nullptr;
}

void ChannelTree::refreshPersonalItems()
{
    for (auto it = teamToItemMap.cbegin(); it != teamToItemMap.cend(); ++it) {
        const auto context = sidebarContext(it.key().first);
        if (!context.storage)
            continue;
        const auto& storage = *context.storage;
        if (!storage.loginUser)
            continue;
        const BackendUser& self = *storage.loginUser;
        BackendChannel* channel = storage.getDirectChannelByUserId(self.id);
        SidebarTreeNode* row = personalItemForTeam(it.key().second, it.key().first);
        if (!row)
            continue;
        row->setData(ItemStatusRole, self.status);
        row->setData(Qt::DecorationRole, self.avatar.isNull() ? QIcon() : QIcon(avatarPixmap(self.avatar)));
        row->setData(ItemChannelIdRole, channel ? channel->id : QString());
    }
}

SidebarTreeNode* ChannelTree::createChannelItem(const QString& accountId, SidebarTreeNode* teamItem,
                                            SidebarTreeNode& categoryItem, BackendChannel& channel)
{
    auto* backend = backendForAccount(accountId);
    auto* account = accountForId(accountId);
    if (!account || &channel.storage != account->storage())
        return nullptr;
    auto* storage = account->storage();
    auto& sidebar = account->conversations();
    auto& registry = account->emojiRegistry();
    if (!teamItem && channel.type != BackendChannel::directChannel
        && channel.type != BackendChannel::groupChannel)
        return nullptr;
    auto* item = new SidebarTreeNode;

    categoryItem.addChild(item);
    item->setData(ItemKindRole, ChannelItemKind);
    item->setData(ItemIdRole, channel.id);
    // The shared root has no account ID: stamp the row before indexing it.
    item->setData(ItemAccountIdRole, accountId);
    item->setData(ItemTeamIdRole, teamItem ? teamItem->data(ItemTeamIdRole).toString() : QString());
    item->setFlags((item->flags() | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
    updateChannelLabel(*item, channel, channel.display_name);

    // A channel may appear in multiple sidebar categories and category refreshes
    // routinely destroy/recreate the SidebarTreeNode objects. Never capture a
    // row pointer in the long-lived BackendChannel::onLeave connection. The
    // member slot resolves the currently alive rows from channelToItemMap.
    QObject::connect(&channel, &BackendChannel::onLeave,
                     this, &ChannelTree::handleChannelLeave,
                     Qt::UniqueConnection);
    QObject::connect(&channel, &BackendChannel::onUpdated,
                     this, &ChannelTree::handleChannelUpdated,
                     Qt::UniqueConnection);

    addChannelToItem(channel.id, item);
    if (channel.type == BackendChannel::directChannel) {
        if (auto* user = storage->getUserById(channel.name)) {
            if (backend) bindDirectUser(*backend, *user);
            item->setData(ItemStatusRole, user->status);
            item->setData(Qt::DecorationRole, QIcon(avatarPixmap(user->avatar)));
            item->setData(SidebarItem::CustomStatusEmojiRole,
                          UserStatusEmoji::pixmap(registry, *user, 18, font()));
        }
    }
    item->setData(ItemMutedRole, sidebar.isChannelMuted(channel));
    item->setData(ItemUnreadRole, sidebar.isChannelUnread(channel));
    item->setData(ItemMentionedRole, sidebar.hasUnreadMention(channel.id));
    return item;
}

void ChannelTree::updateChannelLabel(SidebarTreeNode& row, const BackendChannel& channel,
                                     const QString& label)
{
    const bool typeChanged = row.data(ItemChannelTypeRole).isValid()
        && row.data(ItemChannelTypeRole).toInt() != channel.type;
    row.setText(label);
    row.setData(ItemChannelTypeRole, channel.type);
    if (channel.type != BackendChannel::directChannel
        && (typeChanged || row.data(Qt::DecorationRole).value<QIcon>().isNull()))
        row.setData(Qt::DecorationRole, ChannelIcons::conversation(channel.type));
}

void ChannelTree::bindDirectUser(Backend& owner, BackendUser& user)
{
    const ScopedId key {accountIdForBackend(&owner), user.id};
    if (connectedSidebarUsers.contains(key))
        return;
    connectedSidebarUsers.insert(key);
    connect(&user, &QObject::destroyed, this, [this, key] {
        connectedSidebarUsers.remove(key);
    });
    connect(&user, &BackendUser::onCustomStatusChanged,
            this, &ChannelTree::onDirectCustomStatusChanged);
    connect(&user, &BackendUser::onStatusChanged, this, [this, &user] {
        updateDirectUserVisuals(user);
    });
    connect(&user, &BackendUser::onAvatarChanged, this, [this, &user] {
        updateDirectUserVisuals(user);
    });
    auto& profiles = UserProfileService::instance(owner);
    if (auto* account = accountForId(key.first); account && account->avatars())
        account->avatars()->ensureAvatar(user);
    if (user.status.isEmpty() && owner.loggedIn())
        profiles.ensureStatuses({user.id});
}

void ChannelTree::updateDirectUserVisuals(const BackendUser& user)
{
    Backend* owner = backendForUser(user);
    if (!owner)
        return;
    const auto* channel = owner->getStorage().getDirectChannelByUserId(user.id);
    if (!channel)
        return;
    const QIcon avatar(avatarPixmap(user.avatar));
    for (SidebarTreeNode* row : channelToItemMap.value(
             {accountIdForBackend(owner), channel->id})) {
        if (row && row->data(ItemKindRole).toInt() == ChannelItemKind) {
            row->setData(ItemStatusRole, user.status);
            row->setData(Qt::DecorationRole, avatar);
        }
    }
}

void ChannelTree::onDirectCustomStatusChanged()
{
    auto* user = qobject_cast<BackendUser*>(sender());
    if (user) updateDirectCustomStatus(*user);
}

void ChannelTree::updateDirectCustomStatus(const BackendUser& user)
{
    Backend* owner = backendForUser(user);
    if (!owner)
        return;
    const BackendChannel* channel = owner->getStorage().getDirectChannelByUserId(user.id);
    if (!channel)
        return;
    auto* account = accountForId(accountIdForBackend(owner));
    if (!account)
        return;
    const QPixmap image = UserStatusEmoji::pixmap(
        account->emojiRegistry(), user, 18, font());
    for (SidebarTreeNode* row : channelToItemMap.value(
             {accountIdForBackend(owner), channel->id})) {
        if (row && row->data(ItemKindRole).toInt() == ChannelItemKind) {
            row->setData(SidebarItem::CustomStatusEmojiRole, image);
        }
    }
}

void ChannelTree::handleChannelLeave()
{
    auto* channel = qobject_cast<BackendChannel*>(sender());
    if (!channel)
        return;

    // Resolve the concrete Storage owner: remote channel IDs can collide.
    if (Backend* owner = backendForStorage(channel->storage))
        handleChannelLeaveForAccount(accountIdForBackend(owner), channel->id);
}

void ChannelTree::handleChannelLeaveForAccount(const QString& accountId,
                                               const QString& channelId)
{
    const ScopedId key {accountId, channelId};
    // ChannelPageHost retires the chat independently of sidebar rows.
    const QList<SidebarTreeNode*> items = channelToItemMap.value(key);
    if (sidebarDragActive) {
        for (SidebarTreeNode* item : items) {
            SidebarTreeNode* category = item ? item->parentNode() : nullptr;
            if (!category) {
                continue;
            }
            const QString teamId = category->data(ItemTeamIdRole).toString();
            if (!teamId.isEmpty()) {
                pendingSidebarRefreshTeams.insert({accountId, teamId});
            }
        }
        return;
    }

    const QSignalBlocker selectionGuard(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);
    for (SidebarTreeNode* item : items) {
        destroySidebarRow(item);
    }
}

void ChannelTree::activateConversation(const QString& channelId, const QString& teamId,
                                       const QString& accountId)
{
    const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId, channelId};
    auto* account = accountForId(key.first);
    if (!account)
        return;
    BackendChannel* channel = account->storage()->getChannelById(channelId);
    if (!channel) {
        return;
    }
    if (!_channelPages) {
        // A merged View uses the existing per-account ChatArea, rather than
        // accidentally materializing a second copy under this tree.
        emit conversationOpenRequested(key.first, channelId);
        return;
    }

    if (_channelPages->activate(*account, *channel, teamContextFor(*channel, teamId)))
        emit channelActivated();
}

void ChannelTree::activateChannelItem(SidebarTreeNode* item)
{
    if (!item) {
        return;
    }

    const int kind = item->data(ItemKindRole).toInt();
    if (kind == VirtualDestinationItemKind) {
        activateVirtualDestination(item);
        return;
    }
    if (kind != ChannelItemKind) {
        return;
    }

    Backend* owner = backendForRow(item);
    const QString accountId = item->data(ItemAccountIdRole).toString();
    if (owner) {
        BackendChannel* personal = owner->getStorage().getDirectChannelByUserId(
            owner->getLoginUser().id);
        if (personal && item->data(ItemIdRole).toString() == personal->id) {
            if (SidebarTreeNode* alias = personalItemForTeam(
                    item->data(ItemTeamIdRole).toString(), accountId)) {
                setCurrentItem(alias);
                return;
            }
        }
    }

    // A filtered DM/GM already has a selectable search row. Admitting it
    // into the persistent sidebar here would reconcile the SidebarTreeView in
    // the next event-loop turn, after Qt finishes the click, and can move the
    // selected highlight to another row. Defer admission until search ends.

    activateConversation(item->data(ItemIdRole).toString(),
                         item->data(ItemTeamIdRole).toString(), accountId);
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
            [guard, ownerGuard, teamId, accountId](BackendChannel& created) {
                if (!guard || !ownerGuard
                    || guard->backendForAccount(accountId) != ownerGuard.data())
                    return;
                SidebarTreeNode* currentPersonal = guard->personalItemForTeam(
                    teamId, accountId);
                if (!currentPersonal)
                    return;
                currentPersonal->setData(ItemChannelIdRole, created.id);
                guard->refreshPersonalItems();
                // Only the selected destination may activate after a reply.
                if (guard->currentItem() == currentPersonal)
                    guard->activateVirtualDestination(currentPersonal);
            });
        return;
    }

    item->setData(ItemChannelIdRole, channel->id);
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

void ChannelTree::openChannelForAccount(QString channelID, const QString& accountId)
{
    if (accountId.isEmpty() && _visibleAccountRootIds.size() > 1)
        return;
    const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId, channelID};
    Backend* owner = backendForAccount(key.first);
    auto it = channelToItemMap.find(key);
    SidebarTreeNode* item = nullptr;

    if (it != channelToItemMap.end() && !it.value().isEmpty()) {
        item = it.value().front();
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
        if (_sharedConversationsRoot) {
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
                for (auto teamIt = teamToItemMap.cbegin(); teamIt != teamToItemMap.cend(); ++teamIt) {
                    if (teamIt.key().first != key.first)
                        continue;
                    item = personalItemForTeam(teamIt.key().second, key.first);
                    if (item)
                        break;
                }
            }
        }
    }

    if (!item) {
        if (hasChannelPage(key.first, channelID)) {
            setCurrentItem(nullptr, 0, QItemSelectionModel::Clear);
            activateConversation(channelID, {}, key.first);
        } else {
            qDebug() << "openChannel " << channelID << ": channel not found";
        }
        return;
    }

    if (currentItem() == item) {
        activateChannelItem(item);
    } else {
        setCurrentItem(item);
    }
}

void ChannelTree::addChannelToItem (QString channelID, SidebarTreeNode* item)
{
	auto& items = channelToItemMap[scopedId(channelID, item)];
	if (!items.contains(item)) {
		items.push_back(item);
	}
}

void ChannelTree::removeChannelToItem (QString channelID, SidebarTreeNode* item)
{
	auto it = channelToItemMap.find(scopedId(channelID, item));
	if (it == channelToItemMap.end()) {
		return;
	}

	if (item) {
		it.value().removeAll(item);
	} else {
		it.value().clear();
	}

	if (it.value().isEmpty()) {
		channelToItemMap.erase(it);
	}
}

void ChannelTree::showContextMenu (const QPoint& pos)
{
	SidebarTreeNode* item = itemAt(pos);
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
    if (kind != TeamItemKind && kind != ChannelItemKind) {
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
    const bool muted = category->muted;
    const bool collapsed = category->collapsed;
    const QString currentSorting = category->sorting.isEmpty()
        ? (category->type == QLatin1String("direct_messages")
            ? QStringLiteral("recent") : QStringLiteral("alpha"))
        : category->sorting;

    QMenu menu(this);
    QAction* read = menu.addAction(
        IconUtils::symbolicIcon(QStringLiteral(":/icons/text-check")),
        tr("Mark category as read"));
    // Mattermost's Direct Messages category has its own sorting menu and
    // intentionally does not offer category-wide Mute.
    QAction* mute = category->type == QLatin1String("direct_messages")
        ? nullptr
        : menu.addAction(
            IconUtils::symbolicIcon(QStringLiteral(":/icons/bell")),
            muted ? tr("Unmute category") : tr("Mute category"));
    QAction* collapse = menu.addAction(
        collapsed ? tr("Expand category") : tr("Collapse category"));
    if (custom) {
        menu.addSeparator();
    }
    QAction* rename = custom
        ? menu.addAction(IconUtils::symbolicIcon(QStringLiteral(":/icons/edit")),
                         tr("Rename category")) : nullptr;
    QAction* remove = custom
        ? menu.addAction(IconUtils::symbolicIcon(QStringLiteral(":/icons/trash")),
                         tr("Delete category")) : nullptr;

    menu.addSeparator();
    const QString sortLabel = currentSorting == QLatin1String("manual")
        ? tr("Manually") : currentSorting == QLatin1String("recent")
            ? tr("Recent activity") : tr("Alphabetically");
    QMenu* sortMenu = menu.addMenu(tr("Sort: %1").arg(sortLabel));
    QAction* alpha = sortMenu->addAction(tr("Alphabetically"));
    QAction* recent = sortMenu->addAction(tr("Recent activity"));
    QAction* manual = category->type == QLatin1String("direct_messages")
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
        IconUtils::symbolicIcon(QStringLiteral(":/icons/add")),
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
    const auto update = [this, &sidebar](SidebarCategory changed) {
        QPointer<ChannelTree> guard(this);
        sidebar.updateCategory(changed, {}, [guard] {
            if (guard) {
                QMessageBox::warning(guard, QObject::tr("Category update"),
                                     QObject::tr("Could not update this category."));
            }
        });
    };

    if (chosen == read) {
        QPointer<ChannelTree> guard(this);
        sidebar.markCategoryRead(teamId, categoryId, [guard](bool success) {
            if (!success && guard) {
                QMessageBox::warning(guard, QObject::tr("Mark category as read"),
                                     QObject::tr("Could not mark the category as read."));
            }
        });
    } else if (chosen == mute) {
        SidebarCategory changed = *liveCategory;
        changed.muted = !changed.muted;
        update(std::move(changed));
    } else if (chosen == collapse) {
        SidebarTreeNode* row = nullptr;
        SidebarTreeNode* team = teamToItemMap.value(
            {accountId.isEmpty() ? boundAccountId() : accountId, teamId}, nullptr);
        for (int i = 0; team && i < team->childCount(); ++i) {
            SidebarTreeNode* candidate = team->childNode(i);
            if (candidate->data(ItemIdRole).toString() == categoryId) {
                row = candidate;
                break;
            }
        }
        if (row) {
            setNodeExpanded(row, liveCategory->collapsed);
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
        if (liveCategory->sorting == sorting) {
            return;
        }
        SidebarCategory changed = *liveCategory;
        if (sorting == QLatin1String("manual")
            && changed.sorting != QLatin1String("manual")) {
            // Materialize the displayed alpha/recent order BEFORE the mode
            // switch, otherwise the arbitrary server channel_ids reorder rows.
            changed.channelIds = sidebarManualOrder(
                changed.channelIds, sidebar.visibleChannelIds(*liveCategory, true, currentChannelFor(owner->getStorage())));
        }
        changed.sorting = sorting;
        update(std::move(changed));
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
    if (!item || item->data(ItemKindRole).toInt() != CategoryItemKind)
        return;
    Backend* owner = backendForRow(item);
    if (!owner)
        return;

    const QString teamId = item->data(ItemTeamIdRole).toString();
    const QString categoryId = item->data(ItemIdRole).toString();
    auto* model = sidebarContext(accountIdForBackend(owner)).model;
    if (!model)
        return;
    SidebarTeamState* state = model->teamState(teamId);
    SidebarCategory* category = state ? state->category(categoryId) : nullptr;
    if (!category || category->collapsed == collapsed) {
        return;
    }

    category->collapsed = collapsed;
    model->updateCategory(*category);
}

void ChannelTree::setChannelMutedVisual(const QString& channelId, bool muted)
{
    const auto context = sidebarContextForSignal();
    if (!context.model)
        return;
    const auto items = channelToItemMap.value({context.accountId, channelId});
    for (SidebarTreeNode* item : items) {
        if (item && item->data(ItemKindRole).toInt() == ChannelItemKind) {
            item->setData(ItemMutedRole, muted);
        }
    }
}

void ChannelTree::refreshChannelUnreadVisual(const QString& channelId)
{
    const auto context = sidebarContextForSignal();
    if (!context.model || !context.storage)
        return;
    auto* channel = context.storage->getChannelById(channelId);
    if (!channel) {
        return;
    }

    setChannelUnreadVisual(
        channelId, context.model->isChannelUnread(*channel));
}

void ChannelTree::refreshAllChannelActivityVisuals()
{
    const auto context = sidebarContextForSignal();
    if (!context.model || !context.storage)
        return;
    const QString& accountId = context.accountId;
    auto& sidebar = *context.model;
    const QList<ScopedId> channelIds = channelToItemMap.keys();
    for (const ScopedId& identity : channelIds) {
        if (identity.first != accountId)
            continue;
        const QString& channelId = identity.second;
        BackendChannel* channel = context.storage->getChannelById(channelId);
        if (!channel) {
            continue;
        }

        setChannelUnreadVisual(
            channelId, sidebar.isChannelUnread(*channel));
        setChannelMentionedVisual(
            channelId, sidebar.hasUnreadMention(channelId));
    }
}

void ChannelTree::setChannelUnreadVisual(const QString& channelId, bool unread)
{
    const auto context = sidebarContextForSignal();
    if (!context.model)
        return;
    const auto items = channelToItemMap.value({context.accountId, channelId});
    for (SidebarTreeNode* item : items) {
        if (item && item->data(ItemKindRole).toInt() == ChannelItemKind) {
            item->setData(ItemUnreadRole, unread);
        }
    }
}

void ChannelTree::setChannelMentionedVisual(const QString& channelId, bool mentioned)
{
    const auto context = sidebarContextForSignal();
    if (!context.model)
        return;
    const auto items = channelToItemMap.value({context.accountId, channelId});
    for (SidebarTreeNode* item : items) {
        if (item && item->data(ItemKindRole).toInt() == ChannelItemKind) {
            item->setData(ItemMentionedRole, mentioned);
        }
    }
}

void ChannelTree::moveChannel(SidebarTreeNode* item,
                              const QString& targetCategoryId,
                              const QString& targetChannelId,
                              bool afterTarget,
                              bool explicitPosition)
{
    if (!item || !item->parentNode() || targetCategoryId.isEmpty())
        return;
    auto* owner = backendForRow(item);
    if (!owner)
        return;
    const auto* parent = item->parentNode();
    const QString teamId = parent->data(ItemTeamIdRole).toString();
    auto* model = sidebarContext(scopedId(teamId, item).first).model;
    if (!model)
        return;
    const auto* current = currentChannelFor(owner->getStorage());
    model->moveChannelRelative(teamId, parent->data(ItemIdRole).toString(),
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

    const int targetKind = target->data(ItemKindRole).toInt();
    if (targetKind == ChannelItemKind) {
        targetCategoryItem = target->parentNode();
        targetChannelId = target->data(ItemIdRole).toString();
        const QRect rect = dragContentRect(target, visualItemRect(target));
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

void ChannelTree::moveCategory(SidebarTreeNode* item,
                               const QString& targetCategoryId,
                               bool afterTarget)
{
    if (!item || targetCategoryId.isEmpty()
        || item->data(ItemKindRole).toInt() != CategoryItemKind
        || !backendForRow(item))
        return;
    const QString teamId = item->data(ItemTeamIdRole).toString();
    if (auto* model = sidebarContext(scopedId(teamId, item).first).model)
        model->moveCategoryRelative(teamId, item->data(ItemIdRole).toString(),
                                    targetCategoryId, afterTarget);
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
        moveCategory(source, targetCategoryId, afterTarget);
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
    moveChannel(source, targetCategoryId, targetChannelId,
                afterTarget, !targetChannelId.isEmpty());
    event->setDropAction(Qt::MoveAction);
    event->accept();
}


} // namespace Mattermost
