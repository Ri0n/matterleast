/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * MatterLeast is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with MatterLeast. if not, see https://www.gnu.org/licenses/.
 */

#pragma once
#include "backend/ChannelHistoryMode.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTreeWidgetItem>
#include <QWidget>

#include "outgoing-post/OutgoingPostCreator.h"
#include "application/ThreadFollowModel.h"

class QLabel;
namespace Ui {
class ChatArea;
}

class QAction;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QHideEvent;
class QJsonObject;
class QGraphicsOpacityEffect;
class QMenu;
class QPropertyAnimation;
class QResizeEvent;
class QShowEvent;
class QShortcut;
class QTimer;
class QToolButton;

namespace Mattermost {
class AliasLabel;

class ChatLogWidget;
class AbstractPostSource;
class BookmarkBar;
class Account;
class AppNavigationService;
class EmojiRegistry;
class Backend;
class BackendChannel;
class BackendPost;
class BackendUser;
class ChannelTree;
class PostCollectionView;
class ThemeIconButton;
class TypingIndicatorToast;
class ThreadFindBar;
class ViewChannelMembersListDialog;

// Supplied synchronously when an explicit post supersedes the default viewport.
struct ChannelPostTarget {
    QString postId;
    QStringList contextPostIds;
    bool reachedOldest;
    bool reachedNewest;
    bool focusPost;
    bool unreadTarget = false;
};

class ChatArea: public QWidget {
	Q_OBJECT
public:
    // The Account and its channel data must outlive this view.
    explicit ChatArea(Account* account, BackendChannel& channel, QString teamContextId, bool initialize);
    explicit ChatArea(Account* account, BackendChannel& channel, QString rootId, ChatArea* parentArea,
                      QString teamContextId = {});
	~ChatArea();
public:
	Ui::ChatArea* getUi ();
    Account* account() const;
    bool inlineThreads() const { return displayMode == ThreadDisplayMode::Inline; }
    bool latestResponse() const { return displayMode == ThreadDisplayMode::LatestResponse; }
    ChannelHistoryMode historyMode() const { return channelHistoryMode(inlineThreads() || latestResponse()); }
    void replyInline(const QString& root);
    Backend* session() const;
    // Temporary accessor for navigation callers that still require a live session.
	BackendChannel& getChannel ();
    QMenu* headerActionsMenu() const { return chatActionsMenu; }
    const QPalette& headerPalette() const;
    bool isHeaderWidget(const QWidget* widget) const;
    bool cancelMessageSelection();
    void openFind();
    void attachFileFromKeyboard();
    QRect composerFocusBounds() const;
    ChatLogWidget* chatLog() const;
    OutgoingPostCreator* composer() const;
    enum class HintMode { Follow, FollowTab };
    void openLinkHints(HintMode mode);
    QString teamContextId() const;
    ChatArea* parentChatArea() const { return parentArea.data(); }
    /** Last semantic centre captured when an inactive channel view was detached. */
    QString storedNavigationBookmark() const { return storedViewportPostId; }
	void editPost(BackendPost& post);
    bool editScheduledPost(const QJsonObject& post);
    /** Navigate to the live edge, reload the persisted draft and focus the composer. */
    void restoreDraftAndFocus(const QString& draftKey = QString());
    /**
     * Suppress only selected outer horizontal gutters when a ChatArea touches
     * another chat surface through a splitter. Vertical/inner layout stays intact.
     */
    void setSplitterEdgeGutters(bool suppressLeft, bool suppressRight);

	/**
	 * Explicit semantic navigation supersedes weak queued activation positioning
	 * (newest or an inactive-page bookmark). Call this synchronously as soon as
	 * an external jump selects this ChatArea, before the queued navigation itself
	 * runs.
	 */
	void preparePostNavigation ()
	{
		++viewportNavigationGeneration;
		setProperty("sessionBookmark", QString());
		setProperty("sessionBookmarkAnchor", QVariant());
	}

	/** Explicitly navigate to the newest edge, superseding any older post target. */
	void goToNewest ()
	{
		preparePostNavigation();
		scheduleNewestPosition();
	}

	bool ensurePostVisible (const QString& postId);
	bool ensurePinnedPostVisible(const QString& postId,
	                             const QStringList& contextPostIds,
	                             bool reachedOldest,
	                             bool reachedNewest);

	/**
	 * Keep semantic navigation attached to a post ID while the source may replace
	 * an estimated logical slot with its authoritative index. Pixel anchoring
	 * remains exclusively inside LongListWidget.
	 */
	bool lockNavigationToPost(const QString& postId, int quietPeriodMs = 2000,
                              bool unreadTarget = false);

	/**
	 * Flash a semantic thread target only after its provisional index has been
	 * replaced or confirmed by an authoritative server window. onPresented runs
	 * only for the still-current navigation after that authoritative placement.
	 */
	void highlightPostWhenReady(const QString& postId,
	                                    std::function<void()> onPresented = {},
                                        bool focusPost = true);

    bool hasChannelPostPosition(const QString& postId) const;
    bool positionChannelPost(const ChannelPostTarget& target);
    void onActivate(const ChannelPostTarget* target = nullptr);
	void onDeactivate ();
	void onMainWindowActivate ();
    /** Animate visible unread posts on an explicit Attention reactivation. */
    void flashVisibleAttention();
	void onMove (QPoint pos);

	/** Re-evaluate read progress from the current concrete timeline viewport. */
	void refreshReadState ();
    // Keep queued navigation's intermediate viewport from acknowledging reads.
    // Copy the hold into asynchronous positioning callbacks; dropping the last
    // copy schedules a fresh geometry observation.
    class ReadObservationHold;
    std::shared_ptr<ReadObservationHold> holdReadObservation();
    bool readObservationHeld() const { return readObservationHolds_ != 0; }
    // Preserve the source chain of an open semantic destination.

signals:
    /** Emitted before an active channel timeline is detached. */
    void aboutToDeactivate();
    void searchInConversationRequested(const QString& channelId);
    void threadToggleRequested(const QString& rootId);
    void threadInCurrentTabRequested(const QString& rootId);
    void teamContextChanged(const QString& teamId);
    void headerActionsChanged();
    void headerPaletteChanged();

private slots:
    void on_userAvatar_clicked();

private:
    friend class ChannelTree;
    friend class ChannelPageHost;
    friend class NavigationUiController;
    friend class ThreadFindBar;
    friend class VimNavigation;
    void retireThreadSource();
    bool eventFilter(QObject* watched, QEvent* event) override;
	void changeEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
	void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
	void resizeEvent (QResizeEvent* event) override;
	void dragEnterEvent (QDragEnterEvent* event) override;
	void dragMoveEvent (QDragMoveEvent* event) override;
	void dropEvent (QDropEvent* event) override;

    AppNavigationService& navigation() const;
    EmojiRegistry& emojiRegistry() const;
	void setupHeaderUi();
	void updateHeaderTitleFont();
    void refreshThreadTitleIcon();
    void refreshHeaderAppearance();
    void refreshHeaderTitle(bool hovered = false, bool requestDirectory = true);
    void updateHeaderActionHeight();
    void updateHeaderHeight();
    void updateTopicPlacement();
    void rebuildHeaderActions();
    void setTeamContextId(const QString& teamId);
    void bindSession(Backend* session);
    void setSessionViewVisible(Backend* session, bool visible);
    void bindComposerSession(QObject& context);
    void updateDetachedFindShortcut();
    void destroyThreadFind();
    void refreshScheduledIndicator();
    void refreshThreadFollowButton();
    void refreshCallButton();
	void refreshHeaderActionIcons();
	void requestChannelMemberCount();
	void updateUsersButton();
	void setupPinnedPostsView();
	void showPinnedPosts(bool show);
	void setupComposerUi();
    void setupTypingOverlay();
    void positionTypingOverlay();
    void updateTypingOverlay();
    void setTypingOverlayVisible(bool visible, bool immediate = false);
	void focusComposer();
	void updateMessageLoading();
    void bindDirectPeer();
    void refreshPeerStatus();
    QPointer<BackendUser> directPeer_;
	void setUserAvatar (const BackendUser& user);
	void updatePinnedPostsButton ();
	void updateThreadWindowTitle ();
	void setupPostSource(const ChannelPostTarget* target);
	void scheduleNewestPosition();
	void scheduleStoredPosition();

	QPointer<ChatArea> parentArea;
    QString sidebarTeamId;
	QString parentPostId;
	QString storedViewportPostId;
	std::uint64_t viewportNavigationGeneration = 0;
    unsigned readObservationHolds_ = 0;
	ThreadDisplayMode displayMode = ThreadDisplayMode::Classic;
    QWidget* inlinePreview = nullptr;
    QWidget* threadBar = nullptr;
    void refreshThreadColors();
    AbstractPostSource* postSource = nullptr; // QObject child; owned by ChatArea
	QTimer* loadingDelayTimer = nullptr;
	ThemeIconButton* threadFollowButton = nullptr;
    ThreadFollowModel _threadFollow;
    ThreadFindBar* threadFindBar_ = nullptr;
    QShortcut* detachedFind_ = nullptr;
    QShortcut* detachedAttach_ = nullptr;
    QShortcut* detachedHelp_ = nullptr;
    BookmarkBar* bookmarks_ = nullptr;
    QToolButton* chatActionsButton = nullptr;
    QToolButton* chatCallButton = nullptr;
    QMenu* chatActionsMenu = nullptr;
    QPointer<ViewChannelMembersListDialog> channelMembersDialog;
	PostCollectionView* pinnedPostsView = nullptr;
    int channelMemberCount = -1;
    int scheduledIndicatorCount_ = 0;
    int defaultOuterLeftMargin = 0;
    int defaultOuterRightMargin = 0;
    TypingIndicatorToast* _typingToast = nullptr;
    QGraphicsOpacityEffect* _typingOpacity = nullptr;
    QPropertyAnimation* _typingFade = nullptr;
    bool _typingVisibleDesired = false;
    bool focusComposerOnReturnRelease_ = false;

    Account& account_;
    QPointer<Backend> session_;
    QObject* sessionConnections_ = nullptr;
    QAction* composerKTalkAction_ = nullptr;

public:
	Ui::ChatArea* ui;
	BackendChannel& channel;
	QString lastReadPostId;
	void init(const ChannelPostTarget* target = nullptr);
	void deinit();

	bool isThread;
    QLabel* topicSeparator = nullptr;
    bool topicPlacementPending = false;
    QMargins defaultHeaderMargins;
    bool compactHeader = false;
    QLabel* threadTitleIcon = nullptr;
    QLabel* threadIn = nullptr;
    AliasLabel* threadAlias = nullptr;
	bool initialized;
	QSet<ChatArea*> threadsAreas;
	QString root_id;
	std::vector<QMetaObject::Connection> signalConnections;
};

} /* namespace Mattermost */
