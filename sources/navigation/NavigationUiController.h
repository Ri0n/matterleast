#pragma once

#include <QDeadlineTimer>
#include <QSize>
#include <QObject>
#include <QJsonObject>
#include <optional>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "NavigationTabsModel.h"
#include "ViewNavigationSession.h"

class QEvent;
class QSplitter;
class QStackedWidget;
class QAbstractButton;
class QTimer;
class QWidget;

namespace Mattermost {

class NavigationTabBar;
class Account;
class Backend;
class BackendChannel;
struct ChannelPostTarget;
class ChatArea;
class ChannelTree;
class MainWindow;
class PostCollectionView;

/**
 * Main-window presentation state that is orthogonal to Mattermost transport:
 * browser-like semantic navigation history and the docked/right-hand thread
 * surface. Kept outside MainWindow so every navigation producer uses the same
 * presentation policy.
 */
class NavigationUiController final : public QObject
{
    Q_OBJECT
public:
    using Location = ViewNavigationSession::Location;

    static NavigationUiController& instance(MainWindow& window);

    explicit NavigationUiController(MainWindow& window);
    ~NavigationUiController() override;

    ChatArea* findThread(const QString& channelId, const QString& rootId) const;
    ChatArea* findThreadForBackend(const Backend& owner, const QString& channelId,
                                   const QString& rootId) const;
    ChatArea* findThreadForAccount(Account& account, const QString& channelId,
                                   const QString& rootId) const;
    /** Whether the exact conversation is visible in a focused window. */
    bool isConversationVisible(const QString& channelId,
                               const QString& rootId) const;
    bool isConversationVisible(const Backend& source, const QString& channelId,
                               const QString& rootId) const;
    ChatArea* activateChannel(Account& account, BackendChannel& channel,
                              const ChannelPostTarget* target = nullptr);
    bool needsUnreadChannelContext(Account& account, const BackendChannel& channel,
                                   const QString& postId, const QString& rootId) const;
    void presentChannel(ChatArea* area);
    void presentCollection(PostCollectionView* page);
    void presentThread(ChatArea* area);
    ChatArea* visibleParentForDock(ChatArea* thread) const;
    void editScheduledPost(Account& account, const QJsonObject& post);
    /** Choose the parent channel tab for an ordinary contextual thread click. */
    void selectContextualThreadTab(Account& account, const QString& channelId,
                                   const QString& rootId, bool explicitParentPost = false);
    /** Thread-only tabs and detached windows must stay independent. */
    bool hasIndependentThreadPresentation(Account& account, const QString& channelId,
                                          const QString& rootId) const;
    /** Whether ordinary thread navigation should first switch the central channel. */
    bool shouldOpenParentChannelForThread(Account& account, const QString& channelId) const;
    bool activateExistingTab(Account& account, const QString& channelId,
                             const QString& rootId, bool restoreBookmark);
    void openInTab(Account& account, const QString& channelId,
                   const QString& rootId, const QString& postId,
                   const QStringList& contextPostIds, bool reachedOldest, bool reachedNewest);
    void openCachedConversation(Account& account, const QString& channelId,
                                const QString& rootId, const QString& postId);
    void saveSession();
    void restoreSession();
    // Called from MainWindow's destructor while all Widget descendants are
    // still valid. Flush once, then stop reacting to their destruction.
    void beginShutdown();
    void observeAccount(Account& account, QObject& context);
    void releaseSessionViews(Account& account, bool retainAccountData);
    void refreshAttachedDestination(Backend& source);
    void cancelOtherNavigationRequests(const Backend* source);
    bool canPresentBackend(const Backend& source) const;
    bool canPresentAccount(Account& account) const;
    // Bind the View using its immutable account-qualified destinations.
    void bindViewSession(ViewNavigationSession* session);
    // Stop writing presentation state into an inactive view.
    void unbindViewSession();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class VimNavigation;
    void setupMainWindow();
    QString sessionSettingsKey() const;
    void scheduleSessionSave();
    void syncViewSession();
    void restoreBoundViewSession();
    void restoreDeferredThreadSurfaces(Backend& source);
    void restoreDetachedWindowsForBackend(Backend& source);
    void showEmptyConversation();
    bool hasBoundView() const;
    ViewNavigationSession* historySession() const;
    ViewNavigationSession::Location semanticLocation(const Location& location) const;
    bool presentationLocation(const ViewNavigationSession::Location& source,
                              Location& result) const;
    void trackSessionArea(ChatArea* area);
    void restoreSessionBookmark(
        ChatArea* area, const QString& postId,
        std::optional<NavigationTabsModel::ViewportAnchor> anchor = std::nullopt);
    void setupSidebarHeader();
    void setupThreadPane();
    void setupTabShortcuts();
    void setupVimNavigation();
    void closeThreadView(ChatArea* area);
    void closeThreadFromUi(ChatArea* area);
    ChatArea* escapeThread(QWidget* target) const;
    void closeThreadDockIfDifferent(const QString& accountId, const QString& channelId,
                                    bool force = false);
    ChatArea* centralTabArea() const;
    void closeActiveTab();
    void activatePreviousTab();
    void activateNextTab();
    void updateHistoryButtons();

    Location captureLocation(ChatArea* area) const;
    Location captureCollection(PostCollectionView* page) const;
    void recordArea(ChatArea* area);
    void recordCollection(PostCollectionView* page);
    void projectThreadArea(ChatArea* area);
    void recordLocation(const Location& location, ChatArea* area);
    void navigateTo(const Location& location);
    PostCollectionView* findCollection(const Location& location) const;

    NavigationTabsModel::Entry tabEntry(const Location& location) const;
    Location tabLocation(const NavigationTabsModel::Entry& entry) const;
    QString tabTitle(const Location& location, const QString& saved = {}) const;
    int appendNavigationTab(const Location& location,
                            bool deferVisibility = false);
    void ensureInitialTab();
    void refreshTabBarVisibility(bool allowTabs = true);
    void refreshTab(int index, bool refreshAttention = true);
    void refreshTabUnreadVisual(const QString& accountId, const QString& channelId = {});
    void updateTab(int index, const Location& location);
    void saveActiveTabLocation();
    void retireTabbedThread(int index);
    bool openCurrentThread(const Location& target);
    void activateTab(int index, bool restoreBookmark = true);
    void focusCentralTimeline();
    void closeTab(int index);
    void removeTab(int index, bool closeThread);
    int tabIndexForThread(ChatArea* area) const;
    int firstChannelTab() const;
    int releaseThreadFromTabSurface(ChatArea* area);
    void tabifyThread(ChatArea* area, int tabIndex);
    void goBack();
    void goForward();

    void ensureTabPinAction(ChatArea* area);
    void updateTabPinAction(ChatArea* area);
    void ensureThreadButton(ChatArea* area);
    void attachThread(ChatArea* area);
    void detachThread(ChatArea* area);
    void updateThreadButton(ChatArea* area);
    void refreshThreadButtonIcons(ChatArea* area);
    void syncSplitterEdgeGutters();
    int comfortableChatPaneWidth() const;
    bool canResizeForThreadPane() const;
    int threadFrameWidthLimit() const;
    void resizeForThreadPane(bool opening, int channelWidth, int chrome, int frameWidthLimit);
    void hideThreadPane();

    ChatArea* findThreadForEntry(const NavigationTabsModel::Entry& entry) const;
    ChatArea* currentChannelPage() const;
    Backend* backend() const;
    Backend* backendForAccount(const QString& accountId) const;
    // Transitional single-account presenter. Resolve stable identity from the
    // owning Account, never from the selected View or a server channel ID.
    QString presentationAccountId() const;
    QString accountIdForBackend(const Backend& backend) const;

    MainWindow& window;
    ChannelTree* channelTree = nullptr;
    QStackedWidget* mainStack = nullptr;
    QPointer<QWidget> emptyConversation;
    QSplitter* sidebarSplitter = nullptr;
    QPointer<QSplitter> contentSplitter;
    QWidget* contentHost = nullptr;
    QStackedWidget* navigationSurfaceStack = nullptr;
    NavigationTabBar* navigationTabs = nullptr;
    QStackedWidget* threadStack = nullptr;
    struct PendingShrink {
        QSize expanded;
        int target;
        QDeadlineTimer expiry;
    };
    std::optional<PendingShrink> pendingShrink;
    int restoringDockWidth = 0;
    QAbstractButton* backButton = nullptr;
    QAbstractButton* forwardButton = nullptr;

    QSet<ChatArea*> threadCloseOwners;
    QPointer<ChatArea> activeArea;
    Location currentLocation;
    // The QtCore session owns Back/Forward; no second Widgets history stacks.
    ViewNavigationSession* startupHistory = nullptr;
    NavigationTabsModel tabModel;
    int activeTabIndex = -1;
    bool switchingTabs = false;
    bool refreshingAttachedDestination = false;
    bool replayingHistory = false;
    // An asynchronous Back/Forward thread restore may first activate its
    // parent conversation. Suppress that intermediate channel history entry.
    std::optional<Location> pendingHistoryThread;
    // Ordinary contextual thread navigation can also activate/admit the parent
    // channel first. Its intermediate presentation must not be a Back step.
    std::optional<Location> pendingContextualThread;
    QTimer* sessionSaveTimer = nullptr;
    bool sessionRestored = false;
    bool shuttingDown = false;
    bool restoringSession = false;
    bool applyingViewSession = false;
    std::optional<Location> deferredDock;
    QVector<ViewNavigationSession::DetachedThread> deferredDetached;
    QPointer<ViewNavigationSession> viewNavigationSession;
    QSet<QString> viewNavigationMembers;
};

} // namespace Mattermost