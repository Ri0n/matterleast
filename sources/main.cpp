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

#include <memory>
#include <utility>
#include <QApplication>
#include <QDialog>
#include <QMessageBox>
#include <QVBoxLayout>
#include <QAction>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QCryptographicHash>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>
#include <QTimer>
#include <QSaveFile>
#include <QFileInfo>
#include <QPointer>
#include <QHash>
#include <QUrl>

#ifdef Q_OS_WIN
#include "update/win/WinShellIdentity.h"
#include <QEvent>
#endif

#ifdef Q_OS_UNIX
#include <QSocketNotifier>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
#include <QOperatingSystemVersion>
#endif

#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
#include "update/DesktopUpdateController.h"
#ifdef Q_OS_MACOS
#include "update/mac/StartupAck.h"
#endif
#include "update/UpdateTrustPolicy.h"
#include "options/MLOptions.h"
#include <QAction>
#include <QSignalBlocker>
#endif

#include "login/LoginDialog.h"
#include "login/DesktopSso.h"
#include "mainwindow.h"
#include "backend/Backend.h"
#include "backend/UserPreferencesSync.h"
#include "backend/AttachmentUploadService.h"
#include "backend/AccountManager.h"
#include "plugins/PluginManagerDesktop.h"
#include "application/ApplicationRuntime.h"
#include "application/ApplicationTranslations.h"
#include "backend/Account.h"
#include "platform/desktop/activity/DesktopActivitySource.h"
#ifdef MATTERLEAST_HAVE_LINUX_ROUTE_OBSERVER
#include "platform/linux/network/LinuxRouteChangeObserver.h"
#endif
#include "backend/CustomEmojiService.h"
#include "options/MLOptions.h"
#include "diagnostics/LoggingConfiguration.h"
#include "ui/IconUtils.h"
#include "ui/ApplicationFont.h"
#include "ui/ApplicationAppearance.h"
#include "ui/OverlayScrollBarManager.h"
#include "ui/TrayWindowController.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/SidebarItem.h"
#include "ui/ServersSidebarPage.h"
#include "ui/AccountTrayBadgeMonitor.h"
#include "notifications/AccountNotifications.h"
#include "graphics/NotificationMentionDetector.h"
#include "notifications/NotificationManager.h"
#include "notifications/SoundThemeAudio.h"
#include "navigation/NavigationUiController.h"
#include "navigation/AppNavigationService.h"
#include "ui/TeamSelectorLabel.h"
#include "backend/types/BackendChannel.h"

#ifdef Q_OS_WIN
namespace {
// Native handle recreation (theme/window flags) must retain Shell identity.
// No forced winId(), polling, or changes to transient tool/pop-up windows.
class WindowsShellWindowIdentity final : public QObject
{
public:
    explicit WindowsShellWindowIdentity(std::wstring launcher)
        : launcher_(std::move(launcher)) {}
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::WinIdChange || event->type() == QEvent::Show) {
            auto* widget = qobject_cast<QWidget*>(watched);
            if (widget && widget->isWindow() && widget->internalWinId()
                && (widget->windowType() == Qt::Window || widget->windowType() == Qt::Dialog)) {
                const auto result = MatterLeastUpdate::setWindowShellIdentity(
                    reinterpret_cast<HWND>(widget->internalWinId()), launcher_);
                if (FAILED(result))
                    qWarning() << "Cannot set Windows Shell window identity:" << Qt::hex << result;
            }
        }
        return false;
    }
private:
    std::wstring launcher_;
};
} // namespace
#endif

namespace Mattermost {

class MattermostApplication: public QApplication {
public:
    MattermostApplication(int& argc, char* argv[]);
    ~MattermostApplication() override;

    void start();
    void openLoginWindow(const QString& recoveryAccountId = {},
                         const QString& suggestedServer = {},
                         const QString& suggestedLogin = {});
    void showWindow();
    void toggleShowWindow();

private:
    void ensureMainWindow();
    void retireAccountPresentation(Account* account, Backend* backend);
    void populateAccountMenu(QMenu& menu);
    void selectAccount(const QString& accountId, bool presentWindow = false);

    // Application services outlive the frontend's dependent presentations.
    // Install translations before constructing services and UI.
    ApplicationTranslations translations;
    ApplicationRuntime runtime;
#ifdef MATTERLEAST_HAVE_LINUX_ROUTE_OBSERVER
    LinuxRouteChangeObserver _routeChanges;
#endif
    std::unique_ptr<QMenu> trayIconMenu;
    std::unique_ptr<QSystemTrayIcon> trayIcon;
    AccountTrayBadgeMonitor trayBadges;
    AccountNotifications accountNotifications;
    std::unique_ptr<MainWindow> mainWindow;
    QPointer<LoginDialog> loginDialog;
    QString cachedStartupSelection;
    TrayWindowController trayWindow;
};

inline MattermostApplication::MattermostApplication (int& argc, char *argv[])
:QApplication (argc, argv)
,trayIconMenu (std::make_unique<QMenu> (nullptr))
,trayIcon (std::make_unique<QSystemTrayIcon> (IconUtils::applicationIcon(), nullptr))
,trayBadges(*trayIcon)
,accountNotifications(runtime.plugins(),
    [this](Backend& source, const QString& channelId, const QString& rootId) {
        return mainWindow && NavigationUiController::instance(*mainWindow)
            .isConversationVisible(source, channelId, rootId);
    })
{
    QGuiApplication::setApplicationDisplayName(QStringLiteral("MatterLeast"));
    // Match the installed .desktop file for notification portal identity.
    QGuiApplication::setDesktopFileName(
        QStringLiteral("io.github.Ri0n.MatterLeast"));
    QGuiApplication::setWindowIcon(IconUtils::applicationIcon());

    DesktopActivitySource::instance().setMonitor(&runtime.activity());
    OverlayScrollBarManager::install(*this);

#ifdef MATTERLEAST_HAVE_LINUX_ROUTE_OBSERVER
    connect(&_routeChanges, &LinuxRouteChangeObserver::routesChanged,
            &runtime.accounts(), &AccountManager::onNetworkChanged);
#endif

    DesktopPlugins::installWindowVisibilityHost(runtime.plugins());
    runtime.initialize();
	trayIcon->setToolTip(applicationDisplayName());
	trayIcon->setContextMenu (trayIconMenu.get());
	trayIcon->show();

	connect (trayIcon.get(), &QSystemTrayIcon::messageClicked, this, &MattermostApplication::showWindow);

	connect (trayIcon.get(), &QSystemTrayIcon::activated, [this] (QSystemTrayIcon::ActivationReason reason) {
		if (reason == QSystemTrayIcon::Trigger) {
			toggleShowWindow ();
		}
	});

	trayIconMenu->addAction (tr("Open MatterLeast"), this, &MattermostApplication::showWindow);
#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
    auto* updater = new DesktopUpdateController(this);
    auto* updates = trayIconMenu->addMenu(tr("Updates"));
    updates->addAction(tr("Check for updates"), updater, &DesktopUpdateController::checkNow);
    auto* restart = updates->addAction(tr("Update and restart"), updater,
                                      &DesktopUpdateController::startUpdateAndRestart);
    restart->setEnabled(updater->canApply());
    auto* automatic = updates->addAction(tr("Check automatically"));
    automatic->setCheckable(true);
    auto* automaticOption = MLOptions::instance()->optionObject<bool>(
        QStringLiteral("updates/automatic"), true);
    automatic->setChecked(automaticOption->value().toBool());
    connect(automatic, &QAction::toggled, automaticOption,
            [automaticOption](bool checked) { automaticOption->setValue(checked); });
    connect(automaticOption, &MLOptionObject::changed, automatic,
            [automatic](const QVariant& value) {
        const QSignalBlocker blocker(automatic);
        automatic->setChecked(value.toBool());
    });
    auto* nightly = updates->addAction(tr("Use nightly update channel"));
    nightly->setCheckable(true);
    auto* channelOption = MLOptions::instance()->optionObject<QString>(
        QStringLiteral("updates/channel"), defaultUpdateChannelName());
    nightly->setChecked(channelOption->value().toString() == QLatin1String("nightly"));
    connect(nightly, &QAction::toggled, updater, [updater, channelOption](bool checked) {
        channelOption->setValue(checked ? QStringLiteral("nightly")
                                        : QStringLiteral("stable"));
        updater->checkNow();
    });
    connect(channelOption, &MLOptionObject::changed, nightly,
            [nightly](const QVariant& value) {
        const QSignalBlocker blocker(nightly);
        nightly->setChecked(value.toString() == QLatin1String("nightly"));
    });
    connect(updater, &DesktopUpdateController::stateChanged, this,
            [restart, updater](DesktopUpdateController::State) {
        restart->setEnabled(updater->canApply());
    });
    // The persistent sidebar banner is the unobtrusive update notification.
    // Do not also raise a system-tray popup for background checks.
    connect(updater, &DesktopUpdateController::errorOccurred, this,
            [this](const QString& error) {
        trayIcon->showMessage(tr("MatterLeast update failed"), error,
                              QSystemTrayIcon::Warning, 10000);
    });
#endif
    QMenu* servers = trayIconMenu->addMenu(tr("Servers"));
    connect(servers, &QMenu::aboutToShow, this,
            [this, servers] { populateAccountMenu(*servers); });

    accountNotifications.setPersonalMentionDetector(containsPersonalMention);
    accountNotifications.enableDesktopMessageDelivery(
        [this](const Account& account, const QString& channelId, const QString& rootId) {
            return runtime.accounts().hasOpenThreadTab(account.id(), channelId, rootId);
        });
    auto& notificationDelivery = NotificationManager::instance(*trayIcon);
    connect(&accountNotifications, &AccountNotifications::notificationRequested,
            this, [this, &notificationDelivery](const QString& title, const QString& body,
                                               const NotificationTarget& target, bool attention) {
        notificationDelivery.show(title, body, target);
        if (attention && mainWindow)
            notificationDelivery.requestTaskbarAttention(*mainWindow);
    });
    connect(&accountNotifications, &AccountNotifications::sessionCleared,
            &notificationDelivery, &NotificationManager::clearAccountSession);
    connect(&accountNotifications, &AccountNotifications::callClosed,
            &notificationDelivery, &NotificationManager::closeIncomingCall);
    connect(&accountNotifications, &AccountNotifications::ringingChanged,
            &notificationDelivery, &NotificationManager::setRinging);
    connect(&accountNotifications, &AccountNotifications::localSoundRequested,
            this, [](SoundEvent event) { playLocalSound(event); });
    connect(&accountNotifications, &AccountNotifications::missedCallRequested,
            this, [](const QString&, const QString&, const NotificationTarget& target) {
        if (target.soundAllowed) playLocalSound(target.soundEvent);
    });
    connect(&notificationDelivery, &NotificationManager::incomingCallAnswered,
            &accountNotifications, &AccountNotifications::answerIncomingCall);

    // Notification actions intentionally select their originating account
    // and raise the actual top-level window. Passive delivery never does.
    connect(&NotificationManager::instance(*trayIcon), &NotificationManager::activated,
            this, [this](const NotificationTarget& target) {
        if (!target.isValid()) return;
        auto* source = qobject_cast<Backend*>(target.accountSession.data());
        auto* owner = runtime.accounts().accountForBackend(source);
        if (!owner || runtime.accounts().isRetiring(source)) return;
        selectAccount(owner->id());
        if (runtime.accounts().activeBackend() != source || !mainWindow) return;
        if (!mainWindow->admitsNavigationBackend(*source)) return;
        if (mainWindow->isMinimized())
            mainWindow->showNormal();
        else
            mainWindow->show();
        mainWindow->raise();
        mainWindow->activateWindow();
        if (auto* channel = source->getStorage().getChannelById(target.channelId)) {
            if (channel->team)
                TeamSelectorLabel::activateTeam(mainWindow.get(), channel->team->id, owner->id());
        }
        owner->navigation().openPost(target.postId);
    });

    // Follow only the selected account. Reuse the normal preference stream.
    connect(&runtime.accounts(), &AccountManager::activeBackendChanged, this, [](Backend* source) {
        updateServerAppearance(source ? source->preferences().snapshot() : QJsonArray());
    });
    connect(&runtime.accounts(), &AccountManager::accountRegistered, this, [this](Backend* source) {
        const auto refresh = [this, source] {
            if (source == runtime.accounts().activeBackend())
                updateServerAppearance(source->preferences().snapshot());
        };
        auto& preferences = source->preferences();
        connect(&preferences, &UserPreferencesSync::snapshotReceived, this, refresh);
        connect(&preferences, &UserPreferencesSync::changed, this, refresh);
        refresh();
    });

    // The domain owns all network lifetimes; one permanent Widgets surface
    // admits and retires account presentations.
    connect(&runtime.accounts(), &AccountManager::accountConnected, this,
            [this](Account* account, Backend*) {
        trayBadges.watch(*account);
        accountNotifications.watch(*account);
        ensureMainWindow();
        // A late login must not undo navigation after a cached startup.
        if (cachedStartupSelection == account->id()) {
            cachedStartupSelection.clear();
            return;
        }
        // The window synchronizes the catalog and selection from the manager.
        // Raise it only after its account-connected observer has run.
        QMetaObject::invokeMethod(this, [this, id = account->id()] {
            if (id == runtime.accounts().selectedAccountId() && mainWindow->backendOrNull()) {
                mainWindow->showChannelsSidebar();
                mainWindow->show();
            }
        }, Qt::QueuedConnection);
    });
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    connect(&runtime.accounts(), &AccountManager::tokenStorageFailed, this,
            [this](Account* account, Backend* session) {
        const auto* saved = account->record();
        if (!saved || !mainWindow) return;
        const auto label = saved->loginName + QStringLiteral(" — ") + saved->serverBaseUrl;
        auto* question = new QMessageBox(QMessageBox::Question,
            QCoreApplication::translate("Mattermost::MattermostApplication",
                "Remember this session?"),
            QCoreApplication::translate("Mattermost::MattermostApplication",
                "The system keyring could not save the session for %1. Remember it on this computer?").arg(label),
            QMessageBox::Yes | QMessageBox::No, mainWindow.get());
        question->setAttribute(Qt::WA_DeleteOnClose);
        question->setTextFormat(Qt::PlainText);
        question->setInformativeText(QCoreApplication::translate("Mattermost::MattermostApplication",
                "Anyone with access to your profile files and this computer’s machine ID can recover the token "
                "and access your account. Choose No to keep the session in memory only."));
        question->setDefaultButton(QMessageBox::No);
        connect(account, &Account::stateChanged, question, &QDialog::reject);
        connect(question, &QDialog::finished, account,
                [this, account, current = QPointer<Backend>(session)](int result) {
            if (result != QMessageBox::Yes || !current || account->backend() != current.data()
                || account->state() != AccountConnectionState::Connected) return;
            if (!account->rememberSessionLocally())
                QMessageBox::warning(mainWindow.get(), applicationName(),
                    QCoreApplication::translate("Mattermost::MattermostApplication",
                        "Could not save the session locally. You may need to sign in again after restarting."));
        });
        question->open();
    });
#endif
    connect(&runtime.accounts(), &AccountManager::accountUnregistered, this,
            [this](Backend* backend) {
        trayBadges.unwatch(backend);
        accountNotifications.unwatch(backend);
    });
    if (!runtime.accounts().registerRetirementParticipant(*this))
        qFatal("Cannot register desktop session retirement participant");
    connect(&runtime.accounts(), &AccountManager::sessionRetirementRequested,
            this, &MattermostApplication::retireAccountPresentation);
	trayIconMenu->addAction (tr("Quit"), qApp, &QApplication::quit);
	qApp->setQuitOnLastWindowClosed(false);
}

MattermostApplication::~MattermostApplication()
{
    qInfo("MatterLeast shutdown: releasing desktop presentation");
    DesktopActivitySource::instance().setMonitor(nullptr);
    // A top-level login dialog can outlive its last accepted/rejected signal;
    // close it while AccountManager still owns its pending Backend.
    delete loginDialog.data();
    if (mainWindow) {
        mainWindow->saveState();
        runtime.accounts().persistViewSessions();
        for (auto* account : runtime.accounts().allAccounts())
            if (auto* backend = account->backend())
                mainWindow->releaseSessionViews(*account, *backend);
        mainWindow.reset();
    }
    qInfo("MatterLeast shutdown: desktop presentation released");
}

void MattermostApplication::start()
{
    connect(&runtime.startup(), &ApplicationStartup::catalogLoaded, this, [this](bool valid) {
        ensureMainWindow();
        if (!valid)
            mainWindow->showStartupError(tr("Saved account settings could not be read. "
                                      "The original configuration has been preserved."));
        // Show persistent accounts before migration can start network work.
        mainWindow->showServersSidebar();
        trayWindow.setWindow(mainWindow.get());
        mainWindow->show();
    });
    connect(&runtime.startup(), &ApplicationStartup::migrationFailed, this,
            [this](ApplicationStartup::MigrationError error) {
        if (error == ApplicationStartup::MigrationError::UnsupportedVersion)
            mainWindow->showStartupError(tr("Account settings were written by a newer "
                "version of MatterLeast. No migration was attempted."));
        else
            mainWindow->showStartupError(tr("The previous session could not be "
                "migrated. Original settings were preserved."));
    });
    connect(&runtime.startup(), &ApplicationStartup::firstAccountRequired, this, [this] {
        if (runtime.accounts().empty() && !loginDialog)
            openLoginWindow();
    });
    connect(&runtime.startup(), &ApplicationStartup::cachedSidebarReady, this, [this] {
        cachedStartupSelection = runtime.accounts().selectedAccountId();
        if (auto* selected = runtime.accounts().account(cachedStartupSelection)) {
            connect(selected, &Account::stateChanged, this, [this, selected] {
                if (selected->state() == AccountConnectionState::AuthenticationRequired
                    || selected->state() == AccountConnectionState::Disconnected)
                    cachedStartupSelection.clear();
            });
        }
        mainWindow->showChannelsSidebar();
    });
    connect(&runtime.startup(), &ApplicationStartup::activeBackendReady, this,
            [this] { mainWindow->showChannelsSidebar(); });
    runtime.startup().start();
}

void MattermostApplication::ensureMainWindow()
{
    if (mainWindow) return;

    mainWindow = std::make_unique<MainWindow>(nullptr, *trayIcon);
    mainWindow->setWindowIcon(IconUtils::applicationIcon());
    mainWindow->setWindowTitle(applicationDisplayName());
    const QByteArray geometry = MLOptions::instance()->value<QByteArray>(
        QStringLiteral("geometry"));
    if (!geometry.isEmpty())
        mainWindow->restoreGeometry(geometry);
    else
        mainWindow->resize(1200, 800);
    mainWindow->installServersSidebar(runtime.accounts());
    DesktopPlugins::attachMainWindow(runtime.plugins(), *mainWindow);

    // MainWindow saves the active Widgets bookmark first; AccountManager then
    // serializes all View sessions, including those not currently presented.
    connect(qApp, &QApplication::aboutToQuit, this,
            [this] { runtime.accounts().persistViewSessions(); });
    connect(mainWindow.get(), &MainWindow::serverOpenRequested, this,
            [this](const QString& id) { selectAccount(id); });
    connect(mainWindow.get(), &MainWindow::viewOpenRequested, this,
            [this](const QString& id, const QString& accountId) {
        if (!runtime.accounts().activateView(id, accountId)) return;
        if (mainWindow->backendOrNull()) mainWindow->showChannelsSidebar();
        else mainWindow->showServersSidebar();
    });
    connect(mainWindow.get(), &MainWindow::serverConnectRequested, this,
            [this](const QString& id) {
        if (runtime.accounts().selectAccount(id)) runtime.accounts().restoreAccount(id);
    });
    connect(mainWindow.get(), &MainWindow::serverSettingsRequested, this,
            [this](const QString& id) { openLoginWindow(id); });
    connect(mainWindow.get(), &MainWindow::serverDisconnectRequested, this,
            [this](const QString& id) { runtime.accounts().disconnectAccount(id); });
    connect(mainWindow.get(), &MainWindow::addServerRequested, this,
            [this] { openLoginWindow(); });
    connect(&runtime.accounts(), &AccountManager::layoutChanged, this, [this] {
        if (mainWindow && runtime.accounts().empty() && !runtime.accounts().invalidCatalog())
            mainWindow->showFirstLogin(runtime.accounts());
    });
    trayWindow.setWindow(mainWindow.get());
}

void MattermostApplication::selectAccount(const QString& id, bool presentWindow)
{
    if (!runtime.accounts().selectAccount(id)) return;
    if (mainWindow) {
        if (mainWindow->backendOrNull())
            mainWindow->showChannelsSidebar();
        else
            mainWindow->showServersSidebar();
        trayWindow.setWindow(mainWindow.get());
    }
    if (presentWindow) trayWindow.showWindow();
}

void MattermostApplication::populateAccountMenu(QMenu& menu)
{
    menu.clear();
    for (Account* item : runtime.accounts().allAccounts()) {
        const auto* record = item->record();
        if (!record)
            continue;
        const auto state = item->state();
        const QString marker = state == AccountConnectionState::Connected
            ? QString() : QStringLiteral(" (") +
              (state == AccountConnectionState::Connecting ? tr("connecting")
               : state == AccountConnectionState::AuthenticationRequired
                   ? tr("sign-in required") : tr("offline")) + QLatin1Char(')');
        QAction* action = menu.addAction(record->name + marker);
        action->setCheckable(true);
        action->setChecked(item->id() == runtime.accounts().selectedAccountId());
        connect(action, &QAction::triggered, this,
                [this, id = item->id()] { selectAccount(id, true); });
    }
    if (!runtime.accounts().empty())
        menu.addSeparator();
    menu.addAction(tr("Add server…"), this,
                   [this] { openLoginWindow(); });
}

void MattermostApplication::openLoginWindow(const QString& recoveryAccountId,
                                            const QString& suggestedServer,
                                            const QString& suggestedLogin)
{
    if (!mainWindow && runtime.accounts().hasRetiringSessions())
        return;
    if (loginDialog) {
        loginDialog->raise();
        loginDialog->activateWindow();
        return;
    }

    if (recoveryAccountId.isEmpty()) {
        // User-triggered new-server login wins over legacy migration. Merely
        // opening settings for a saved account does not cancel restoration.
        runtime.startup().cancelMigration();
        if (runtime.accounts().invalidCatalog()) return;
        if (runtime.accounts().empty()) {
            ensureMainWindow();
            mainWindow->showFirstLogin(runtime.accounts());
            trayWindow.showWindow();
            return;
        }
        // Additional server: the dialog only collects credentials. No
        // network operation or artificial Backend belongs to the modal form.
        // Once accepted it disappears and the Servers tree shows progress.
        auto* dialog = new LoginDialog(mainWindow.get(),
                                       suggestedServer, suggestedLogin);
        dialog->configureNewAccount(runtime.accounts());
        dialog->setWindowModality(Qt::WindowModal);
        loginDialog = dialog;
        connect(dialog, &QDialog::rejected, this, [this, dialog] {
            if (loginDialog == dialog) loginDialog = nullptr;
        });
        connect(dialog, &QDialog::accepted, this, [this, dialog] {
            if (loginDialog == dialog) loginDialog = nullptr;
            if (dialog->submittedNewCredentials())
                runtime.accounts().beginNewServerLogin(dialog->submittedCredentials(), dialog->displayName(), dialog->mirrors());
            if (mainWindow) mainWindow->showServersSidebar();
        });
        dialog->open();
        return;
    }

    auto* item = runtime.accounts().beginAccountEdit(recoveryAccountId);
    if (!item || !item->record())
        return;
    if (mainWindow) {
        auto* embedded = mainWindow->findChild<LoginDialog*>(QStringLiteral("firstRunLogin"));
        if (embedded && embedded->isVisible() && embedded->editingAccount() == item) {
            embedded->setFocus();
            return;
        }
    }
    const auto record = *item->record();
    auto* dialog = new LoginDialog(mainWindow.get(),
        record.connectionServer().isEmpty() ? suggestedServer : record.connectionServer(),
        record.connectionLogin().isEmpty() ? suggestedLogin : record.connectionLogin(), item);
    loginDialog = dialog;
    dialog->configureExistingAccount(record.name, record.serverUserId);
    if (!mainWindow)
        trayWindow.setWindow(dialog);

    connect(dialog, &QDialog::rejected, this, [this, dialog] {
        if (loginDialog == dialog)
            loginDialog = nullptr;
        if (trayWindow.window() == dialog)
            trayWindow.setWindow(mainWindow.get());
    });
    connect(dialog, &QDialog::accepted, this, [this, dialog, recoveryAccountId] {
        loginDialog = nullptr;
        if (!dialog->submittedNewCredentials())
            return;
        selectAccount(recoveryAccountId);
        if (mainWindow) {
            trayWindow.setWindow(mainWindow.get());
            mainWindow->show();
        }
    });
    dialog->open();
}

void MattermostApplication::retireAccountPresentation(Account* item, Backend* backend)
{
    accountNotifications.unwatch(backend);
    trayBadges.unwatch(backend);
    const QPointer<Account> itemGuard(item);
    const QPointer<Backend> backendGuard(backend);
    // Unwind the initiating UI stack, then release every dependent view
    // before the account domain is permitted to reset Storage.
    QMetaObject::invokeMethod(this, [this, itemGuard, backendGuard] {
        if (!backendGuard || !itemGuard) return;
        if (mainWindow)
            mainWindow->releaseSessionViews(*itemGuard, *backendGuard,
                runtime.accounts().retainsAccountData(*itemGuard));
        runtime.accounts().finishSessionRetirement(itemGuard.data(), backendGuard.data());
    }, Qt::QueuedConnection);
}

inline void MattermostApplication::showWindow()
{
    if (!trayWindow.window()) {
        if (runtime.accounts().empty())
            openLoginWindow();
        else {
            ensureMainWindow();
            trayWindow.setWindow(mainWindow.get());
        }
    }
    trayWindow.showWindow();
}

inline void MattermostApplication::toggleShowWindow()
{
    if (!trayWindow.toggleWindow())
        showWindow();
}

} /* namespace Mattermost */

#ifdef Q_OS_UNIX
namespace {

// The signal handler may run on any thread. Only async-signal-safe writes
// are allowed there; all Qt shutdown and persistence run in the GUI thread.
volatile sig_atomic_t quitSignalFd = -1;

void requestQuitFromSignal(int)
{
    const int savedErrno = errno;
    const int fd = quitSignalFd;
    if (fd >= 0) {
        const char byte = 1;
        ssize_t result;
        do {
            result = ::write(fd, &byte, sizeof(byte));
        } while (result < 0 && errno == EINTR);
        // A full nonblocking pipe already contains a pending quit request.
    }
    errno = savedErrno;
}

class UnixQuitSignals
{
public:
    explicit UnixQuitSignals(QCoreApplication& app)
    {
        if (::pipe(fds) != 0) {
            qWarning("Cannot create Unix quit signal pipe");
            return;
        }
        for (int fd : fds) {
            if (::fcntl(fd, F_SETFL, O_NONBLOCK) < 0
                || ::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
                qWarning("Cannot configure Unix quit signal pipe");
                return;
            }
        }
        notifier = std::make_unique<QSocketNotifier>(fds[0], QSocketNotifier::Read);
        // Keep requests queued in the pipe until startup returns and exec()
        // is about to run. quit()/exit() before the main loop has no effect.
        notifier->setEnabled(false);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, &app, [this] {
            notifier->setEnabled(false);
            qInfo("MatterLeast shutdown: Unix signal received in GUI thread");
            // An explicit OS termination request must not be vetoed by a
            // window that handles Close by hiding to the tray. exit() still
            // emits aboutToQuit and returns from exec() for normal cleanup.
            QCoreApplication::exit(0);
        });
        quitSignalFd = fds[1];
        struct sigaction action {};
        action.sa_handler = requestQuitFromSignal;
        // Darwin exposes sigemptyset as a function-like macro.
        sigemptyset(&action.sa_mask);
        // A repeated signal may terminate a stuck shutdown normally.
        action.sa_flags = SA_RESETHAND;
        intInstalled = ::sigaction(SIGINT, &action, &oldInt) == 0;
        termInstalled = ::sigaction(SIGTERM, &action, &oldTerm) == 0;
        if (!intInstalled || !termInstalled)
            qWarning("Cannot install all Unix quit signal handlers");
    }

    void arm()
    {
        if (notifier) notifier->setEnabled(true);
    }

    ~UnixQuitSignals()
    {
        if (intInstalled) ::sigaction(SIGINT, &oldInt, nullptr);
        if (termInstalled) ::sigaction(SIGTERM, &oldTerm, nullptr);
        quitSignalFd = -1;
        notifier.reset();
        for (int fd : fds)
            if (fd >= 0) ::close(fd);
    }

private:
    int fds[2] {-1, -1};
    std::unique_ptr<QSocketNotifier> notifier;
    struct sigaction oldInt {}, oldTerm {};
    bool intInstalled = false, termInstalled = false;
};

} // namespace
#endif

int main( int argc, char *argv[])
{
    if (argc == 2 && QByteArray(argv[1]).toLower().startsWith("mattermost://")) {
        QCoreApplication callback(argc, argv);
        if (Mattermost::DesktopSso::forward(callback.arguments().value(1))) return 0;
    }
    // Install before QApplication and Backend constructors emit diagnostics.
    Mattermost::configureApplicationLogging(Mattermost::verboseLoggingRequested(argc, argv));
	QCoreApplication::setOrganizationName("matterleast");
	QCoreApplication::setApplicationName("MatterLeast");
#ifdef MATTERLEAST_BUILD_VERSION
    QCoreApplication::setApplicationVersion(QStringLiteral(MATTERLEAST_BUILD_VERSION));
#endif
	QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::Round);

#ifdef Q_OS_WIN
    const auto install = MatterLeastUpdate::versionedInstall();
    const int redirected = MatterLeastUpdate::redirectStaleVersion(install);
    if (redirected >= 0) {
        if (redirected == 24)
            MatterLeastUpdate::showError(L"Unable to start the active MatterLeast version through the launcher.");
        return redirected;
    }
    if (!install.root.empty()) {
        const auto result = SetCurrentProcessExplicitAppUserModelID(MatterLeastUpdate::AppUserModelId);
        if (FAILED(result))
            qWarning() << "Cannot set Windows Shell process identity:" << Qt::hex << result;
    }
#endif
    Mattermost::MattermostApplication app(argc, argv);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [] {
        qInfo("MatterLeast shutdown: aboutToQuit");
    });
#ifdef Q_OS_WIN
    WindowsShellWindowIdentity shellIdentity(
        MatterLeastUpdate::join(install.root, L"MatterLeastLauncher.exe"));
    if (!install.root.empty())
        app.installEventFilter(&shellIdentity);
#endif
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    // Windows 10 defaults to the windowsvista widget style, which paints
    // light controls even when Qt detects the system's dark palette.
    // Fusion honors both palettes and follows runtime theme changes.
    // On Windows 11 ApplicationAppearance keeps the native style for the system palette.
    if (QOperatingSystemVersion::current() < QOperatingSystemVersion::Windows11)
        QApplication::setStyle(QStringLiteral("Fusion"));
#endif
    Mattermost::initializeApplicationAppearance(app);
    Mattermost::initializeApplicationFont(app);
#ifdef MATTERLEAST_BUILD_ID
    // Embedded at build time. The mutable current.version pointer can be
    // repaired or switched by the launcher, so it is NOT the build identity.
    app.setProperty("matterleast-build-id", QStringLiteral(MATTERLEAST_BUILD_ID));
#endif

    // Lock ownership is per OS user, not per working directory or binary
    // installation. Unlike QSingleApplication, QLockFile checks the PID and
    // can recover after an abnormal process termination.
    const QString stateDir = QStandardPaths::writableLocation(
        QStandardPaths::AppLocalDataLocation);
    if (!QDir().mkpath(stateDir)) {
        qCritical() << "Cannot initialize single-instance state directory" << stateDir;
        return 1;
    }
    QLockFile instanceLock(QDir(stateDir).filePath(QStringLiteral("instance.lock")));
    const QString endpoint = QStringLiteral("matterleast-")
        + QString::fromLatin1(QCryptographicHash::hash(
            QDir(stateDir).absolutePath().toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
    if (!instanceLock.tryLock(200)) {
        if (instanceLock.error() != QLockFile::LockFailedError) {
            qCritical() << "Cannot acquire instance lock:" << instanceLock.error();
            return 1;
        }
        // An existing process owns the application; ask it to raise its window.
        QLocalSocket socket;
        socket.connectToServer(endpoint);
        if (socket.waitForConnected(500)) {
            socket.write("activate");
            socket.waitForBytesWritten(500);
            socket.disconnectFromServer();
        }
        return 0;
    }

    QLocalServer server;
    // Only the lock owner may remove a leftover endpoint from a crashed
    // predecessor. Never unlink a socket owned by a live instance.
    QLocalServer::removeServer(endpoint);
    if (!server.listen(endpoint)) {
        qCritical() << "Cannot listen on the single-instance endpoint:"
                    << server.errorString();
        return 1;
    }
    QObject::connect(&server, &QLocalServer::newConnection, &app, [&] {
        while (QLocalSocket* peer = server.nextPendingConnection()) {
            QObject::connect(peer, &QLocalSocket::readyRead, &app, [peer, &app] {
                if (peer->readAll().contains("activate")) {
                    app.showWindow();
                }
            });
            // A client can have sent its entire command before newConnection
            // is delivered, so also inspect already-buffered bytes.
            QTimer::singleShot(0, peer, [peer, &app] {
                if (peer->bytesAvailable() && peer->readAll().contains("activate"))
                    app.showWindow();
            });
            QObject::connect(peer, &QLocalSocket::disconnected,
                             peer, &QLocalSocket::deleteLater);
        }
    });

#ifdef Q_OS_WIN
    // Started by the standalone version switcher: acknowledge startup only
    // after the main event loop has remained healthy for 60 seconds.
    const QStringList args = QCoreApplication::arguments();
    const int probeArg = args.indexOf(QStringLiteral("--matterleast-update-probe-file"));
    if (probeArg >= 0 && probeArg + 1 < args.size()) {
        const QString probe = QFileInfo(args[probeArg + 1]).absoluteFilePath();
        QDir installRoot(QCoreApplication::applicationDirPath());
        if (installRoot.cdUp() && installRoot.cdUp()
            && installRoot.cdUp() && installRoot.cdUp()) {
            const QString staging = installRoot.filePath(QStringLiteral("staging"));
            const QString prefix = QDir(staging).absolutePath() + QLatin1Char('/');
            if (probe.startsWith(prefix, Qt::CaseInsensitive)
                && QFileInfo(probe).fileName().startsWith(QStringLiteral("startup-"))
                && probe.endsWith(QStringLiteral(".ok"))) {
                QTimer::singleShot(60000, &app, [probe] {
                    QSaveFile marker(probe);
                    if (marker.open(QIODevice::WriteOnly)) {
                        marker.write("healthy\\n");
                        marker.commit();
                    }
                });
            }
        }
    }
#elif defined(Q_OS_MACOS) && !defined(MATTERLEAST_UPDATES_DISABLED)
    Mattermost::acknowledgeMacUpdate(app);
#endif

    // Account recovery may need any old generated file. Under the existing
    // process lock, preserve all durable references and a seven-day grace
    // period for recent files left by an interrupted editor or save.
    Mattermost::AttachmentUploadService::pruneOrphanedLocalFiles(
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
        stateDir, QDateTime::currentDateTimeUtc().addDays(-7));
#ifdef Q_OS_UNIX
    UnixQuitSignals quitSignals(app);
#endif
    app.start();
#ifdef Q_OS_UNIX
    quitSignals.arm();
#endif
    QTimer::singleShot(0, &app, [] {
        qInfo("MatterLeast startup: main event loop running");
    });
    const int result = app.exec();
    qInfo() << "MatterLeast shutdown: main event loop returned" << result;
    return result;
}
