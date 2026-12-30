/**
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

#include <cstdint>
#include <memory>
#include <QMainWindow>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QStringList>

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class QEvent;
class QLineEdit;
class QTimer;
class QKeyEvent;
class QSplitter;
class QSystemTrayIcon;
class QTabWidget;
class QToolButton;

namespace Mattermost {

class ChatArea;
class Backend;
class BackendChannel;
class BackendPost;
class BackendTeam;
class ChannelQuickList;
class ChannelTree;
class SidebarTreeView;
class NotificationManager;
class PostCollectionView;
class SidebarUpdateBanner;
class ViewNavigationSession;
class Account;
class AccountManager;
class ServersSidebarPage;
class ThemeIconButton;

class MainWindow: public QMainWindow {
	Q_OBJECT
public:
	MainWindow(QWidget* parent, QSystemTrayIcon& trayIcon);
	~MainWindow();
public:
    Backend* backendOrNull() const;
    Backend& backendInstance() const;
    // Temporary retirement barrier for the Widgets that still hold Backend&.
    // The Account and its presentation subscriptions survive this operation.
    void releaseSessionViews(Account& account, Backend& source, bool retainAccountData = false);
    void selectPresentationBackend(Backend* source);
    void setVisibleAccounts(const QStringList& ids, const QHash<QString, QString>& labels,
                            const QString& sorting);
    void showStartupError(const QString& message);
    Account* navigationAccount(const QString& accountId) const;
    Account* navigationAccountForBackend(const Backend& source) const;
    QList<Account*> navigationAccounts() const;
    Backend* navigationBackend(const QString& accountId) const;
    bool admitsNavigationBackend(const Backend& source) const;
    void beginSemanticNavigationFrom(Backend* source);
    // Header identity follows the selected account, not an open chat.
    void setProfileBackend(Backend* source);
    void installRealtimeUiSync(Backend& source, QObject* context);
    void bindViewNavigation(ViewNavigationSession* session);
    void unbindViewNavigation();
    // Shared account/profile model rendered as an icon-only tab before Channels.
    void showFirstLogin(AccountManager& manager);
    void installServersSidebar(AccountManager& manager);
    void showServersSidebar();
    void showChannelsSidebar();
    void openAccountDestination(int destination, const QString& teamId);
    void openAccountDestination(Account& account, int destination, const QString& teamId);
    void beginSemanticNavigation();
	void openChannelPost(const QString& channelId,
	                     const QString& postId = QString(),
	                     const QString& rootId = QString(),
	                     const QStringList& contextPostIds = QStringList(),
	                     bool reachedOldest = false,
	                     bool reachedNewest = false,
                         bool preserveIfOpen = false);
    void openChannelPostForBackend(Backend& source, const QString& channelId,
                                   const QString& postId, const QString& rootId,
                                   const QStringList& contextPostIds,
                                   bool reachedOldest, bool reachedNewest,
                                   bool preserveIfOpen,
                                   bool revealRootInParent = true, bool unreadTarget = false);
    void openMessageSearchInChannel(const QString& channelId);
    void openMessageSearchForBackend(Backend& source, const QString& channelId,
                                     const QString& hashtag = {});

	void changeEvent (QEvent* event) override;
	void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent* event) override;
	void saveState ();
	void setNotificationsCountVisualization (uint32_t notificationsCount);
	void moveEvent (QMoveEvent* event) override;
	void dragMoveEvent(QDragMoveEvent* event) override;

signals:
    void serverOpenRequested(const QString& accountId);
    void viewOpenRequested(const QString& viewId, const QString& accountId);
    void addServerRequested();
    void serverSettingsRequested(const QString& accountId);
    void serverDisconnectRequested(const QString& accountId);
    void serverConnectRequested(const QString& accountId);

private slots:
    void on_usericon_label_clicked();

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;
private:
    friend class VimNavigation;
    friend class NavigationUiController;
    friend class AccountTestSession;
    void revealDockRoot(ChatArea* thread, quint64 navigationGeneration);
    void observeAccount(Account& account);
    bool synchronizeAccountSession(Account& account);
	void createMenu ();
    void reportStatusResult(bool success, const QString& reason);
    void refreshProfileHeader();
    void refreshQueueAccounts();
	void setupChannelTabs ();
	void refreshSidebarViews ();
    void applySidebarSearch();
    void focusSidebarSearch(bool channels);
    void clearSidebarSearch();
    void openSidebarResult(SidebarTreeView* tree, const QModelIndex& index, bool newTab);
    bool handleSidebarSearchKey(QWidget* target, QKeyEvent* key);
    QTimer* filterDelay = nullptr;
	void refreshChannelUnreadFilter ();
    void refreshThreadMode();
    ThemeIconButton* threadModeButton = nullptr;
    void applyChannelUnreadFilter(const QString& accountId, const QString& channelId);
	void applySidebarTextFilter(SidebarTreeView* tree) const;
	void openDirectMessageSearch ();
    void openMessageSearch();
    PostCollectionView* searchPageForAccount(Account& account);
    void openDraft(const QString& channelId, const QString& rootId,
                   const QString& draftKey = QString());
    void showCollectionPage(PostCollectionView* page);
    void openDraftForBackend(Backend& source, const QString& channelId,
                             const QString& rootId, const QString& draftKey);
    QWidget* createDestinationBar(QWidget* parent);
    Account* destinationAccount() const;
    void refreshDestinationBar();
    void refreshSidebarBackground();
    QHash<int, ThemeIconButton*> destinationButtons;
    void refreshSidebarHeaderIcons();
	void refreshUnreadFilterIcon ();
    void restoreSidebarState();
private:
	std::unique_ptr<Ui::MainWindow>		ui;
	QSystemTrayIcon&					trayIcon;
	NotificationManager*                    notificationManager;
    QPointer<Backend> _backend;
    bool _sidebarStateRestored = false;
    QString retainedUnreadFilterAccountId;
    struct AccountPresentation {
        QObject* subscriptions = nullptr;
        QPointer<Backend> session;
        QObject* sessionSubscriptions = nullptr;
    };
    QHash<Account*, AccountPresentation> _accountPresentations;
    QPointer<Backend> _profileBackend;
    QObject* _profileSubscriptions = nullptr;
	QSplitter*							sidebarSplitter = nullptr;
	QTabWidget*							channelTabs = nullptr;
	QWidget*							channelsPage = nullptr;
    ServersSidebarPage*                  serversPage = nullptr;
    QWidget*                            sidebarFilterRow = nullptr;
    QWidget*                            _unreadPage = nullptr;
    ThemeIconButton*                    _unreadFollowingButton = nullptr;
    ThemeIconButton*                    _unreadChannelsButton = nullptr;
    ThemeIconButton*                    _unreadMutedButton = nullptr;
	QLineEdit*							sidebarFilterEdit = nullptr;
#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
    SidebarUpdateBanner*                _updateBanner = nullptr;
    bool                                _updateOfferVisible = false;
    bool                                _updateRestartRequested = false;
#endif
	QToolButton*						unreadFilterButton = nullptr;
	ChannelQuickList*					recentChannels = nullptr;
    QPointer<PostCollectionView>         searchMessagesPage;
	QString								retainedUnreadFilterChannelId;
    quint64                             semanticNavigationGeneration = 0;
	QMenu*								mainMenu;
};

} /* namespace Mattermost */
