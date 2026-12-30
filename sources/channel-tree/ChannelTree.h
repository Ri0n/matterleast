/**
 * @file ChannelTree.h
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

#pragma once

#include <QHash>
#include <QMap>
#include <QPair>
#include <QPointer>
#include <QPersistentModelIndex>
#include <QSet>
#include <QStringList>
#include <QVector>

#include "SidebarTreeView.h"
#include "SidebarItem.h"
#include "SidebarChannelSources.h"
#include "SidebarDeferredChanges.h"

class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QMouseEvent;
class QLabel;
class QTimer;
class QPainter;
class QStackedWidget;
class QVariantAnimation;
class ChannelTreeAccountIdentityTest;

namespace Mattermost {

class Account;
class AccountManager;
class Backend;
class BackendChannel;
class BackendTeam;
class BackendUser;
struct ChannelPostTarget;
class ChatArea;
class ChannelPageHost;
class ChannelItemDelegate;
class Storage;
class ConversationsManager;
struct SidebarTeamState;

class ChannelTree: public SidebarTreeView {
	Q_OBJECT
public:
    bool activateChannelItem(SidebarTreeNode* item);
    void projectSelection(SidebarTreeNode* item);
    bool openItemInTab(SidebarTreeNode* item);
    using ItemKind = SidebarItem::Kind;
    using ItemRole = SidebarItem::Role;

    // Compatibility names for the existing ChannelTree implementation and
    // callers. SidebarItem is the canonical contract shared by all sidebar
    // views; new code should use it directly.
    static constexpr ItemKind UnknownItem = SidebarItem::Unknown;
    static constexpr ItemKind TeamItemKind = SidebarItem::Team;
    static constexpr ItemKind CategoryItemKind = SidebarItem::Category;
    static constexpr ItemKind ChannelItemKind = SidebarItem::Channel;
    static constexpr ItemKind VirtualDestinationItemKind = SidebarItem::VirtualDestination;
    static constexpr ItemKind AccountRootItemKind = SidebarItem::AccountRoot;

    static constexpr ItemRole ItemKindRole = SidebarItem::KindRole;
    static constexpr ItemRole ItemIdRole = SidebarItem::IdRole;
    static constexpr ItemRole ItemTeamIdRole = SidebarItem::TeamIdRole;
    static constexpr ItemRole ItemMutedRole = SidebarItem::MutedRole;
    static constexpr ItemRole ItemMentionedRole = SidebarItem::MentionedRole;
    static constexpr ItemRole ItemStatusRole = SidebarItem::PresenceRole;
    static constexpr ItemRole ItemUnreadRole = SidebarItem::UnreadRole;
    static constexpr ItemRole ItemLifetimeRole = SidebarItem::LifetimeRole;
    static constexpr ItemRole ItemChannelTypeRole = SidebarItem::ChannelTypeRole;
    static constexpr ItemRole ItemChannelIdRole = SidebarItem::ChannelIdRole;
    static constexpr ItemRole ItemDestinationRole = SidebarItem::DestinationRole;
    static constexpr ItemRole ItemAccountIdRole = SidebarItem::AccountIdRole;

	ChannelTree (QWidget* parent = nullptr);
	virtual ~ChannelTree ();
public:
    // Unqualified operations are valid only in a single-account view.
    QString boundAccountId() const;
    void toggleBranch(const QModelIndex& index);
    QStringList visibleAccountRoots() const { return _visibleAccountRootIds; }
    bool accountVisible(const QString& id) const { return _visibleAccountRootIds.isEmpty()
        || _visibleAccountRootIds.contains(id); }
    // View-scoped account roots, without a replacement channel model.
    // Singletons retain the exact original team hierarchy.
    // Do not activate merged Views until their shared DM/GM section is ready.
    bool setVisibleAccountRoots(const QStringList& accountIds,
                                const QHash<QString, QString>& labels = {});
    // The AccountManager owns Backend lifetimes; this tree only observes them.
    bool registerAccount(Account& account);
    bool registerAccountBackend(const QString& accountId, Backend& backend);
    // Populate this same tree from an already loaded account snapshot.
    // Must not cause another fetch of the server's sidebar categories.
    void synchronizeAccountSidebar(const QString& accountId);
    bool setMergedConversationSorting(const QString& sorting);
    QString selectedTeamForAccount(const QString& accountId) const { return _selectedTeams.value(accountId); }
    bool setSelectedTeamForAccount(const QString& accountId, const QString& teamId);
    bool teamRootVisible(const QString& accountId, const QString& teamId) const;
    void refreshMergedConversations();
    void unregisterAccountBackend(const QString& accountId, const Backend* expected = nullptr,
                                  bool retainAccountData = false);
    void setAccountManager(AccountManager& manager);
    Account* accountForId(const QString& accountId) const;
    Backend* backendForAccount(const QString& accountId) const;
    Backend* backendForRow(const SidebarTreeNode* row) const;
    QString accountIdForBackend(const Backend* backend) const;
	bool isChannelActive (const BackendChannel& channel);
	Backend* backendInstance() const;

	void addTeam (Backend& backend, BackendTeam& team);
	void populateSidebars(Backend& backend);
    /** Re-fetch read state, preferences and server categories after reconnect. */
    void refreshServerSnapshot();
    SidebarTreeNode* destinationRow(const QString& accountId, int destination) const;
    void openDestination(const QString& accountId, int destination);
    void refreshServerSnapshotForAccount(const QString& accountId);
    // Reconcile a temporary, non-persistent view of older conversations while
    // the sidebar search field is populated.
    bool stepConversation(int direction, bool unreadOnly, bool firstMatch = false);
    void setConversationSearchTerm(const QString& term);

	void setChatAreaStackedWidget (QStackedWidget* chatAreaStackedWidget);
	ChatArea* getCurrentPage ();
    const BackendChannel* currentChannelFor(const Storage& storage);
    QString teamContextFor(const BackendChannel& channel, const QString& preferred = {}) const;

	void openChannel (QString channelID);
    bool openChannelForAccount(QString channelID, const QString& accountId);
    ChatArea* activateConversation(Account& account, BackendChannel& channel, const QString& teamId,
                                   const ChannelPostTarget* target = nullptr);
    void projectOpenConversation();
    bool categoryShowsUnread(const SidebarTreeNode* row) const;
    bool categoryIsCollapsed(const SidebarTreeNode* row) const;
    bool branchExpandedForPresentation(const SidebarTreeNode& row) const;
    void updateCategoryPresentation();
    QString selectChannelForAccount(const QString& channelId, const QString& accountId);
    // Stored conversations can be opened without a corresponding sidebar row.
	void openStoredChannel(QString channelID);
    void openStoredChannelForAccount(QString channelID, const QString& accountId);
    // A realtime direct/group channel can reach Storage before the server-backed
    // sidebar category is refreshed. Admit it into every loaded Direct Messages
    // category without opening the conversation or issuing a category reload.
    void admitStoredConversation(BackendChannel& channel);

	// Recent and Attention are alternate views over the same channel objects.
	// Route their context-menu requests through the same controller so all
	// actions and handlers stay identical to the Channels tab.
	void showChannelContextMenu(const QString& channelID, const QPoint& globalPos)
    {
        if (_visibleAccountRootIds.size() > 1)
            return;
        // Old Recent/Attention widgets belong to a single-account window.
        showChannelContextMenuForAccount(channelID, boundAccountId(), globalPos);
    }

    // Merged projections must supply the originating account: remote
    // channel IDs are not globally unique.
    void showChannelContextMenuForAccount(const QString& channelID,
                                          const QString& accountId,
                                          const QPoint& globalPos)
    {
        if (accountId.isEmpty() && _visibleAccountRootIds.size() > 1)
            return;
        const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId,
                            channelID};
        Backend* owner = backendForAccount(key.first);
        if (!owner)
            return;
        const auto it = sidebarModel()->channelRows().constFind(key);
        if (it == sidebarModel()->channelRows().cend())
            return;
        for (SidebarTreeNode* item : it.value()) {
            if (!item || item->data(ItemKindRole).toInt() != ChannelItemKind
                || backendForRow(item) != owner)
                continue;
            showConversationContextMenu(*item, globalPos);
            return;
        }
    }


    bool threadTreesEnabled() const { return threadMode_ != 0; }
    void setThreadFilter(int mode, bool unreadOnly);
    void setThreadArea(ChatArea* area, bool select = true);
    void pauseHistory();
    bool retainedThreadParent(const QString& account, const QString& channel) const;
    bool hasUnreadThread(const QString& account, const QString& channel) const;
signals:
    void threadTreesStarted();
    void threadRowsChanged(const QString& account, const QString& channel);
    void threadHistoryFailed(bool failed);
    void categoryPresentationChanged();
    void teamSelectionChanged();
    void channelActivated();
    // A View-level sidebar has no ChatArea stack of its own. Delegate
    // navigation to the owning account workspace instead of cloning chats.
    void conversationOpenRequested(const QString& accountId, const QString& channelId);
    void teamSidebarPopulated(const QString& teamId);
    void savedSearchRequested(const QString& accountId, const QString& searchId);
    void virtualDestinationRequestedForAccount(const QString& accountId,
                                               int destination, const QString& teamId);
    /** Completion of a stored-channel open that required asynchronous admission/join. */
    void storedChannelOpenFinished(const QString& accountId, const QString& channelId, bool opened);

protected:
	void currentChanged(const QModelIndex& current, const QModelIndex& previous) override;
	void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    QModelIndex moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers) override;
    void leaveEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void startDrag(Qt::DropActions supportedActions) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dragMoveEvent(QDragMoveEvent* event) override;
	void dropEvent(QDropEvent* event) override;
    void changeEvent(QEvent* event) override;
    void drawBranches(QPainter*, const QRect&, const QModelIndex&) const override {}

private:
    int threadMode_ = 0;
    bool threadSelected_ = false;
    bool historyPaused_ = true;
    void startThreadTrees();
    void refreshHistoryError();
    bool threadUnreadOnly_ = false;
    QPointer<ChatArea> threadArea_;
    QTimer* historyDelay_ = nullptr;
    QTimer* threadExpiry_ = nullptr;
    QTimer* threadUpdate_ = nullptr;
    QHash<QString, QSet<QString>> unreadParents_;
    void updateThreadRows();
    void requestHistory();
    QPersistentModelIndex branchPress_;
    QModelIndex threadBranchAt(const QPoint& point) const;
    bool threadTreeDisabled(const QString& account, const QString& channel) const;
    void setThreadTreeEnabled(const QString& account, const QString& channel, bool enabled);
    void toggleThreadBranch(const QString& account, const QString& channel);
    bool activateThread(SidebarTreeNode* row);
    void attachTeamToAccountRoot(SidebarTreeNode* team);
    using ScopedId = QPair<QString, QString>;
    QSet<ScopedId> changedThreadChannels_;
    ScopedId activeThreadChannel_;
    // Keep the remote identifier local to its owning account. The row role
    // takes priority for retained/moved items; before login it is unbound.
    ScopedId scopedId(const QString& remoteId) const
    {
        return {boundAccountId(), remoteId};
    }
    ScopedId scopedId(const QString& remoteId, const SidebarTreeNode* item) const
    {
        const QString account = item
            ? item->data(ItemAccountIdRole).toString() : QString();
        return {account.isEmpty() ? boundAccountId() : account, remoteId};
    }
    friend class ChannelTreeDragScrollTest;
    friend class ::ChannelTreeAccountIdentityTest;
	void refreshCurrentChannelReadState(SidebarTreeNode* item);
	void showContextMenu (const QPoint& pos);
    void showConversationContextMenu(const SidebarTreeNode& row, const QPoint& globalPos);
    void showTeamContextMenu(const SidebarTreeNode& row, const QPoint& globalPos);
    void handleChannelLeaveForAccount(const QString& accountId, const QString& channelId);
    void handleChannelUpdated(const QString& accountId, const QString& channelId);
    void updateDirectUserVisuals(const QString& accountId, const BackendUser& user);
    void updateDirectCustomStatusForAccount(const QString& accountId, const BackendUser& user);
    void projectTeam(const QString& accountId, BackendTeam& team);
    void reconcileTeamSidebar(Backend& backend, SidebarTreeNode& teamItem,
                              const SidebarTeamState& state);
    void reconcileTeamSidebar(const QString& accountId, ConversationsManager& sidebar,
                              SidebarTreeNode& teamItem, const SidebarTeamState& state);
    void removeTeamSidebar(const ScopedId& teamKey);
    SidebarTreeNode* createChannelItem(const QString& accountId, SidebarTreeNode* teamItem,
                                       SidebarTreeNode& categoryItem, BackendChannel& channel);
    void refreshVisiblePresence();
    QString customStatusToolTip(const QModelIndex& index) const;
    void decorateChannelItem(SidebarTreeNode& row, BackendChannel& channel);
    void decorateVirtualDestination(SidebarTreeNode& row);
    SidebarTreeNode* personalItemForTeam(const QString& teamId,
                                        const QString& accountId = {}) const;
    void refreshPersonalItems(const QString& accountId = {});
    bool hasChannelPage(const QString& accountId, const QString& channelId) const;
    bool activateConversation(const QString& channelId, const QString& teamId,
                              const QString& accountId, bool selectRow = false);
    void activateVirtualDestination(SidebarTreeNode* item);
    void toggleUnreadCategory(SidebarTreeNode* item);
	void setCategoryCollapsed(SidebarTreeNode* item, bool collapsed);
    void showCategoryMenu(const QString& accountId, const QString& teamId,
                          const QString& categoryId);
	bool resolveChannelDropTarget(SidebarTreeNode* source, const QPoint& pos,
	                              SidebarTreeNode*& targetCategoryItem,
	                              QString& targetChannelId, bool& afterTarget) const;
    struct CategoryDragBoundary {
        int position = 0;
        QPersistentModelIndex targetCategory;
        bool afterTarget = false;
    };

    bool resolveCategoryDropTarget(SidebarTreeNode* source, const QPoint& pos,
                                   SidebarTreeNode*& targetCategoryItem,
                                   bool& afterTarget) const;
    void prepareCategoryDragBoundaries(SidebarTreeNode* source);
    bool updateDragTargetAt(const QPoint& viewportPos);
    void tickDragAutoScroll();
    void updateInternalDragPointer(const QPoint& viewportPos);
    void finishInternalDrag(const QPoint& viewportPos, bool commit);
    void scrollDuringDrag(int scrollUnits, const QPoint& viewportPos);
    const CategoryDragBoundary* nearestCategoryDragBoundary(int probe) const;
    void updateDragVisuals(SidebarTreeNode* source, SidebarTreeNode* gapAnchor,
                           bool gapAfter);
    void restoreSourceDropGap(bool animate);
    void clearDropGap(bool animate);
    void resetDragVisuals(bool animate);
    void ensureDragSourceVisuals(SidebarTreeNode* source);
    SidebarTreeNode* sourceDropGapAnchor(SidebarTreeNode* source, bool& gapAfter) const;
    void animateSourceCollapse(qreal target);
    void animateDropGap(const QPersistentModelIndex& target, bool after, int extent);
    SidebarTreeNode* channelDropGapAnchor(SidebarTreeNode* source,
                                            SidebarTreeNode* targetCategoryItem,
                                            const QString& targetChannelId,
                                            bool afterTarget, bool& gapAfter) const;
    SidebarTreeNode* categoryDropGapAnchor(SidebarTreeNode* targetCategoryItem,
                                             bool afterTarget, bool& gapAfter) const;
	bool moveChannel(SidebarTreeNode* item, const QString& targetCategoryId,
	                 const QString& targetChannelId, bool afterTarget,
	                 bool explicitPosition);
    bool moveCategory(SidebarTreeNode* item, const QString& targetCategoryId,
                      bool afterTarget);
	void refreshSidebarTeam(const ScopedId& teamKey);
    void flushDeferredSidebarReconciles();
    struct SidebarContext {
        QString accountId;
        Storage* storage = nullptr;
        ConversationsManager* model = nullptr;
    };
    SidebarContext sidebarContext(const QString& accountId) const;
    QSet<QString> sidebarAccountIds() const;
    void onSidebarCategoriesChanged(const QString& accountId, const QString& teamId);
    void onTeamMembershipChanged(const QString& accountId, const QString& teamId);
    void onTeamLeft(const QString& accountId, const QString& teamId);
    void refreshPaletteDependentIcons();

    QPointer<ChannelPageHost>          _channelPages;
    QPointer<AccountManager>            _accountManager;
    QMap<QString, QPointer<Account>>     _attachedAccounts;
    SidebarChannelSources _sources;
    SidebarTreeNode* _sharedConversationsRoot = nullptr;
    QString _mergedConversationSorting = QStringLiteral("recent");
    QStringList                         _visibleAccountRootIds;
    QHash<QString, QString> _selectedTeams;
	bool							renderingSidebar;
    bool applyingConversationSearch = false;
    QString projectedChannelId_;
    QString projectedAccountId_;
    // Category headers are both click targets and vertical reorder handles.
    QPersistentModelIndex categoryPress;
    int categoryPressY = 0;
    // True during an internal sidebar mouse drag. Structural sidebar
    // mutations from network/realtime callbacks are deferred while this is set.
    bool                                sidebarDragActive = false;
    QPointer<QLabel>                    dragPreview;
    QTimer*                             dragScrollTimer = nullptr;
    QPoint                             dragPreviewHotSpot;
    ChannelItemDelegate*                _channelDelegate = nullptr;
    QVariantAnimation*                  sourceCollapseAnimation = nullptr;
    QVariantAnimation*                  dropGapAnimation = nullptr;
    QVector<QPersistentModelIndex>      dragSourceIndexes;
    QVector<QPersistentModelIndex>      dragGapIndexes;
    QPersistentModelIndex               currentDragGapIndex;
    QPersistentModelIndex               sourceDragGapIndex;
    bool                                currentDragGapAfter = false;
    bool                                sourceDragGapAfter = false;
    int                                 currentDragGapExtent = 0;
    int                                 draggedRowExtent = 0;
    int                                 draggedBlockHotSpotY = 0;
    int                                 dragStartPointerY = 0;
    // Cumulative pixel offset, not scrollbar item units: category reorder
    // probes must track the content moving beneath a stationary pointer.
    int                                 dragViewportScrollPixels = 0;
    int                                 draggedBlockStartLogicalY = 0;
    QVector<CategoryDragBoundary>       categoryDragBoundaries;
    SidebarDeferredChanges              deferredChanges;
};

} /* namespace Mattermost */
