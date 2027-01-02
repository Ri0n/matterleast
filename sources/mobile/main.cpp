// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include <QGuiApplication>
#include <QDesktopServices>
#include <QScopeGuard>
#include <QStyleHints>
#include <QQuickItem>
#include <QSslSocket>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QKeyEvent>
#include <QInputMethod>
#include <QPointer>
#include <QQuickImageProvider>
#include <QPainter>
#include <QPainterPath>
#include <QImage>
#include "MobileUnicodeEmoji.h"
#include <QThread>
#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "graphics/AvatarImage.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/RecentMentionsIcon.h"
#include <QVariant>
#include "application/ApplicationRuntime.h"
#include "application/ApplicationTranslations.h"
#include "MobileController.h"
#ifdef Q_OS_ANDROID
#include "AndroidNotifications.h"
#ifdef MATTERLEAST_ANDROID_FCM
#include "AndroidPush.h"
#include "AndroidColdCallVerifier.h"
#include <cstring>
#endif
#include "AndroidDownloadFolder.h"
#include "AndroidSystemBars.h"
#ifdef MATTERLEAST_APK_UPDATES
#include "AndroidUpdates.h"
#endif
#include "AndroidRtcProbe.h"
#include "AndroidCallsMedia.h"
#include "MobileCalls.h"
#endif
#include "options/ApplicationSettings.h"
#include "settings-form/FontCodec.h"
#include "notifications/AccountNotifications.h"
#include "graphics/NotificationMentionDetector.h"
#include "crypto/CryptoInitializer.h"
#include "diagnostics/LoggingConfiguration.h"
#include "build-config.h"

#ifdef MATTERLEAST_QUICK_SMOKE_TEST
#include <QQmlError>
int runQuickSmokeTest(QGuiApplication& app, Mattermost::ApplicationRuntime& runtime,
                      Mattermost::MobileController& controller, QQmlApplicationEngine& engine,
                      QQuickWindow* mainWindow, bool& qmlWarnings);
#endif

namespace {

// Quick supplies real input to the same presence monitor as Widgets.
// Merely resuming the process does not establish user activity.
class MobileActivitySource final : public QObject
{
public:
    MobileActivitySource(Mattermost::UserActivityMonitor& monitor, Mattermost::MobileController& controller)
        : monitor_(monitor), controller_(controller)
    {
        qGuiApp->installEventFilter(this);
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) monitor_.forgetInput();
        });
    }
    ~MobileActivitySource() override
    {
        qGuiApp->removeEventFilter(this);
    }
protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        // Stop startup navigation before Quick delivers the first press,
        // including a press that later becomes a scroll. Never consume it.
        if (event->type() == QEvent::TouchBegin || event->type() == QEvent::MouseButtonPress
            || event->type() == QEvent::Wheel || event->type() == QEvent::KeyPress)
            controller_.cancelSidebarRestore();
        if (qGuiApp->applicationState() != Qt::ApplicationActive) return false;
        switch (event->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::Wheel:
        case QEvent::KeyPress:
        case QEvent::InputMethod:
            monitor_.recordInput();
            break;
        default:
            break;
        }
        return false;
    }
private:
    Mattermost::UserActivityMonitor& monitor_;
    Mattermost::MobileController& controller_;
};

// Handle platform Back before Quick's focused control or shortcut dispatcher
// can consume it. A native secondary window (file picker, permission dialog)
// retains its own Back handling.
class MobileBackFilter final : public QObject
{
public:
    explicit MobileBackFilter(QQuickWindow* window) : _window(window) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (!_window || (event->type() != QEvent::ShortcutOverride
            && event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease))
            return false;
        if (watched != _window.data()) {
            const auto* item = qobject_cast<QQuickItem*>(watched);
            if (!item || item->window() != _window.data())
                return false;
        }
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() != Qt::Key_Back && key->key() != Qt::Key_Escape)
            return false;
        key->accept();
        if (event->type() == QEvent::ShortcutOverride || key->isAutoRepeat())
            return true;
        if (event->type() == QEvent::KeyPress) {
            if (_pressedKey != key->key() || _pressDepth == 0) {
                _pressedKey = key->key();
                _pressDepth = 0;
                _keyboardAtPress = false;
            }
            ++_pressDepth;
            _keyboardAtPress |= QGuiApplication::inputMethod()->isVisible();
            return true;
        }
        // Android predictive Back and a legacy hardware event can arrive
        // as press, press, release, release. Navigate once on the final
        // release, never twice, and consume unmatched release events.
        if (_pressedKey != key->key() || _pressDepth == 0 || --_pressDepth != 0)
            return true;
        if (_keyboardAtPress) {
            _keyboardAtPress = false;
            QGuiApplication::inputMethod()->hide();
            return true;
        }
        QVariant handled;
        const bool invoked = QMetaObject::invokeMethod(_window.data(), "handleBack",
            Qt::DirectConnection, Q_RETURN_ARG(QVariant, handled));
        if (!invoked)
            qWarning("Could not dispatch mobile Back navigation");
        // Root Android navigation explicitly backgrounds the task from
        // handleBack(). Never forward an unmatched key release to Qt.
        return true;
    }

private:
    QPointer<QQuickWindow> _window;
    int _pressedKey = 0;
    int _pressDepth = 0;
    bool _keyboardAtPress = false;
};

class MobileAvatarProvider final : public QQuickImageProvider
{
public:
    explicit MobileAvatarProvider(Mattermost::AccountManager& accounts)
        : QQuickImageProvider(QQuickImageProvider::Pixmap), _accounts(accounts) {}

    QPixmap requestPixmap(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        // The QML Image explicitly requests synchronous loading. Never read
        // mutable Account/Storage objects from an image worker thread.
        if (QThread::currentThread() != _accounts.thread())
            return {};
        const auto parts = id.split(QLatin1Char('/'));
        if (parts.size() != 3)
            return {};
        const auto* account = _accounts.account(parts.at(0));
        const auto* user = account ? account->storage()->getUserById(parts.at(1)) : nullptr;
        if (!user || user->avatar.contentDigest() != parts.at(2))
            return {};
        const QPixmap original = Mattermost::avatarPixmap(user->avatar);
        if (original.isNull())
            return {};
        const int edge = qBound(24, requestedSize.isValid()
            ? qMax(requestedSize.width(), requestedSize.height()) : 96, 256);
        const auto scaled = original.scaled(edge, edge, Qt::KeepAspectRatioByExpanding,
                                            Qt::SmoothTransformation);
        QPixmap result(edge, edge);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath mask;
        mask.addEllipse(QRectF(0, 0, edge, edge));
        painter.setClipPath(mask);
        painter.drawPixmap((edge - scaled.width()) / 2, (edge - scaled.height()) / 2, scaled);
        painter.end();
        if (size)
            *size = result.size();
        return result;
    }

private:
    Mattermost::AccountManager& _accounts;
};

// Reuse the desktop glyphs and SVG assets; only the tint belongs to QML.
// Rasterize Unicode reactions on a premultiplied transparent surface.
// This bypasses Quick's color-glyph atlas, which can exhibit an opaque
// background on some Android renderers. Custom emoji keep their source pixels.
class MobileReactionGlyphProvider final : public QQuickImageProvider
{
public:
    MobileReactionGlyphProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        if (id.isEmpty() || id.size() > 256 || id.size() % 2)
            return {};
        const auto bytes = QByteArray::fromHex(id.toLatin1());
        if (bytes.toHex() != id.toLatin1().toLower())
            return {};
        const auto glyph = QString::fromUtf8(bytes);
        if (glyph.isEmpty())
            return {};
        const int edge = qBound(24, requestedSize.isValid()
            ? qMax(requestedSize.width(), requestedSize.height()) : 72, 128);
        const auto image = Mattermost::MobileUnicodeEmoji::raster(glyph, edge);
        if (size)
            *size = image.size();
        return image;
    }
};

class MobileSidebarIconProvider final : public QQuickImageProvider
{
public:
    MobileSidebarIconProvider() : QQuickImageProvider(QQuickImageProvider::Pixmap) {}

    QPixmap requestPixmap(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        const auto parts = id.split(QLatin1Char('/'));
        if (parts.size() != 2)
            return {};
        const QColor color(QStringLiteral("#") + parts.at(1));
        if (!color.isValid())
            return {};
        const auto& name = parts.at(0);
        QIcon icon;
        using namespace Mattermost;
        if (name == QLatin1String("group"))
            icon = ChannelIcons::conversation(BackendChannel::groupChannel);
        else if (name == QLatin1String("private"))
            icon = ChannelIcons::conversation(BackendChannel::privateChannel);
        else if (name == QLatin1String("member"))
            icon = ChannelIcons::member();
        else if (name == QLatin1String("thread"))
            icon = ChannelIcons::thread();
        else if (name == QLatin1String("mentions"))
            icon = QIcon(recentMentionsPixmap(color));
        else if (name == QLatin1String("saved"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/bookmark.svg"));
        else if (name == QLatin1String("file"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/menu-file.svg"));
        else if (name == QLatin1String("link"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/link.svg"));
        else if (name == QLatin1String("drafts"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/edit.svg"));
        else if (name == QLatin1String("search"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/search.svg"));
        else if (name == QLatin1String("favorite"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/heart-filled.svg"));
        else if (name == QLatin1String("download"))
            icon = QIcon(QStringLiteral(":/qt/qml/MatterLeast/Mobile/icons/media-download.svg"));
        if (icon.isNull())
            return {};
        const int edge = qBound(24, requestedSize.isValid()
            ? qMax(requestedSize.width(), requestedSize.height()) : 48, 128);
        auto pixmap = icon.pixmap(QSize(edge, edge));
        if (pixmap.isNull())
            return {};
        if (pixmap.size() != QSize(edge, edge))
            pixmap = pixmap.scaled(edge, edge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), color);
        painter.end();
        if (size)
            *size = pixmap.size();
        return pixmap;
    }
};

} // namespace

int main(int argc, char** argv)
{
    Mattermost::configureApplicationLogging(Mattermost::verboseLoggingRequested(argc, argv));
#if defined(Q_OS_ANDROID) && defined(MATTERLEAST_ANDROID_FCM)
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--cold-call-verifier") == 0)
            return runAndroidColdCallVerifier(argc, argv);
#endif
    // Deliver touch moves as they arrive. Frame coalescing can hide the
    // threshold crossing and leave Flickable with too few fast samples.
    qputenv("QML_NO_TOUCH_COMPRESSION", "1");
    QGuiApplication app(argc, argv);
    // Flickable grabs on threshold crossing and moves on the next sample.
    // Keep a small tap tolerance without increasing smaller platform values.
    auto* hints = app.styleHints();
    if (hints->startDragDistance() > 5)
        hints->setStartDragDistance(5);
    app.setOrganizationName(QStringLiteral("matterleast"));
    app.setApplicationName(QStringLiteral("MatterLeast"));
    app.setApplicationDisplayName(QStringLiteral("MatterLeast"));
    app.setApplicationVersion(QStringLiteral(PROJECT_VER));
    Mattermost::ApplicationTranslations translations;
    Mattermost::initializeCrypto();
    Mattermost::ApplicationRuntime runtime;
#ifdef Q_OS_ANDROID
    auto callsSession = std::make_unique<CallsSession>(androidCallsMediaFactory());
    auto* callsSessionPtr = callsSession.get();
    std::unique_ptr<Mattermost::MobileCalls> mobileCalls;
    if (runtime.plugins().installBundledCallsProvider(std::move(callsSession)))
        mobileCalls = std::make_unique<Mattermost::MobileCalls>(runtime.plugins(), *callsSessionPtr);
#endif
    runtime.initialize();

    if (!QSslSocket::supportsSsl())
        qWarning("No Qt TLS backend available; HTTPS sign-in will not work");
    Mattermost::MobileController controller(runtime.accounts());
    MobileActivitySource activitySource(runtime.activity(), controller);
#ifdef Q_OS_ANDROID
    QDesktopServices::setUrlHandler(QStringLiteral("mattermost"), &controller, "handleSsoReturn");
    const auto removeSsoHandler = qScopeGuard([] {
        QDesktopServices::unsetUrlHandler(QStringLiteral("mattermost"));
    });
    Mattermost::AndroidNotifications nativeNotifications(controller, runtime.plugins());
#ifdef MATTERLEAST_ANDROID_FCM
    Mattermost::AndroidPush push(runtime.accounts(), controller, runtime.plugins(), nativeNotifications, mobileCalls.get());
    QObject::connect(&nativeNotifications, &Mattermost::AndroidNotifications::pushOpened,
                     &push, &Mattermost::AndroidPush::queueOpen);
#endif
    Mattermost::AndroidDownloadFolder nativeDownloads;
    Mattermost::AndroidSystemBars nativeSystemBars;
#ifdef MATTERLEAST_ANDROID_RTC_PROBE
    Mattermost::AndroidRtcProbe rtcProbe;
#endif
#endif
    Mattermost::AccountNotifications notifications(runtime.plugins(),
        [&controller](Mattermost::Backend& session, const QString& channel, const QString& root) {
            return controller.notificationDestinationVisible(session, channel, root);
        });
    notifications.setPersonalMentionDetector(Mattermost::containsPersonalMention);
#ifdef Q_OS_ANDROID
#ifdef MATTERLEAST_ANDROID_FCM
    // Adopt a verified cold Telecom handle before MobileCalls presents
    // the authenticated invitation or attempts background delivery.
    QObject::connect(&notifications, &Mattermost::AccountNotifications::notificationRequested, &push,
        [&push](const QString&, const QString&, const Mattermost::NotificationTarget& target, bool) {
            if (!target.callId.isEmpty()) push.markRealtime(target);
        });
#endif
    if (mobileCalls) {
        QObject::connect(mobileCalls.get(), &Mattermost::MobileCalls::backgroundInvitation,
                         &nativeNotifications, &Mattermost::AndroidNotifications::deliver);
        mobileCalls->bindNotifications(notifications);
        QObject::connect(&nativeNotifications, &Mattermost::AndroidNotifications::callActionRequested,
                         mobileCalls.get(), &Mattermost::MobileCalls::notificationAction);
    }
    QObject::connect(&notifications, &Mattermost::AccountNotifications::callClosed,
                     &nativeNotifications, &Mattermost::AndroidNotifications::clearCall);
    QObject::connect(&notifications, &Mattermost::AccountNotifications::missedCallRequested,
                     &nativeNotifications, &Mattermost::AndroidNotifications::deliverMissedCall);
#endif
    QObject::connect(&runtime.accounts(), &Mattermost::AccountManager::accountConnected, &notifications,
        [&notifications](Mattermost::Account* owner, Mattermost::Backend*) { if (owner) notifications.watch(*owner); });
    QObject::connect(&runtime.accounts(), &Mattermost::AccountManager::sessionRetirementRequested, &notifications,
        [&notifications](Mattermost::Account*, Mattermost::Backend* session) { notifications.unwatch(session); });
    QObject::connect(&runtime.accounts(), &Mattermost::AccountManager::accountUnregistered, &notifications,
        [&notifications](Mattermost::Backend* session) { notifications.unwatch(session); });
    QObject::connect(&notifications, &Mattermost::AccountNotifications::notificationRequested, &controller,
        [&](const QString& title, const QString& body, const Mattermost::NotificationTarget& target, bool) {
#ifdef Q_OS_ANDROID
            if (!target.callId.isEmpty()) return; // MobileCalls owns the call presentation handoff.
#ifdef MATTERLEAST_ANDROID_FCM
            const bool pushAlreadyDelivered = push.markRealtime(target);
#endif
            if (QGuiApplication::applicationState() != Qt::ApplicationActive) {
#ifdef MATTERLEAST_ANDROID_FCM
                if (pushAlreadyDelivered) return;
#endif
                nativeNotifications.deliver(title, body, target);
                return;
            }
#endif
            controller.receiveNotification(title, body, target);
        });
    QObject::connect(&notifications, &Mattermost::AccountNotifications::sessionCleared, &controller,
        &Mattermost::MobileController::clearSessionNotification);
#ifdef Q_OS_ANDROID
    QObject::connect(&notifications, &Mattermost::AccountNotifications::sessionCleared,
                     &nativeNotifications, &Mattermost::AndroidNotifications::clearSession);
#endif
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &controller,
        [&controller, &runtime](Qt::ApplicationState state) {
            controller.setApplicationActive(state == Qt::ApplicationActive);
            if (state == Qt::ApplicationHidden || state == Qt::ApplicationSuspended) {
                for (auto* account : runtime.accounts().allAccounts())
                    account->flushSidebarCache();
            }
        });
    Mattermost::ApplicationSettingsFeatures settingsFeatures;
#ifdef Q_OS_ANDROID
    settingsFeatures.androidDownloads = true;
#endif
    auto* settingsForm = Mattermost::createApplicationSettings(&app, settingsFeatures);
    SettingsForm::FontCodec fontCodec;
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("avatars"), new MobileAvatarProvider(runtime.accounts()));
    engine.addImageProvider(QStringLiteral("reaction-glyphs"), new MobileReactionGlyphProvider);
    engine.addImageProvider(QStringLiteral("sidebar-icons"), new MobileSidebarIconProvider);
    QVariantMap initialProperties{
        {QStringLiteral("controller"), QVariant::fromValue(&controller)},
        {QStringLiteral("settingsForm"), QVariant::fromValue(static_cast<QObject*>(settingsForm))},
        {QStringLiteral("fontCodec"), QVariant::fromValue(static_cast<QObject*>(&fontCodec))}
    };
#ifdef Q_OS_ANDROID
    initialProperties.insert(QStringLiteral("mobileCalls"),
                             QVariant::fromValue(static_cast<QObject*>(mobileCalls.get())));
    initialProperties.insert(QStringLiteral("nativeNotifications"),
                             QVariant::fromValue(static_cast<QObject*>(&nativeNotifications)));
    initialProperties.insert(QStringLiteral("nativeDownloads"),
                             QVariant::fromValue(static_cast<QObject*>(&nativeDownloads)));
    initialProperties.insert(QStringLiteral("nativeSystemBars"),
                             QVariant::fromValue(static_cast<QObject*>(&nativeSystemBars)));
#ifdef MATTERLEAST_ANDROID_RTC_PROBE
    initialProperties.insert(QStringLiteral("rtcProbe"),
                             QVariant::fromValue(static_cast<QObject*>(&rtcProbe)));
#endif
#endif
#ifdef MATTERLEAST_APK_UPDATES
    initialProperties.insert(QStringLiteral("updater"),
        QVariant::fromValue(static_cast<QObject*>(new Mattermost::AndroidUpdates(&app))));
#endif
    engine.setInitialProperties(initialProperties);
#ifdef MATTERLEAST_QUICK_SMOKE_TEST
    bool qmlWarnings = false;
    const bool smokeTest = app.arguments().contains(QStringLiteral("--qml-smoke-test"));
    if (smokeTest) {
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
            [&qmlWarnings](const QList<QQmlError>& warnings) {
                if (!warnings.isEmpty())
                    qmlWarnings = true;
            });
    }
#endif
    engine.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto* window = engine.rootObjects().constFirst();
    auto* mainWindow = qobject_cast<QQuickWindow*>(window);
    if (!mainWindow)
        return 1;
#ifdef Q_OS_ANDROID
    nativeSystemBars.observeWindow(mainWindow);
#endif
    MobileBackFilter backFilter(mainWindow);
    app.installEventFilter(&backFilter);
    QObject::connect(&runtime.startup(), &Mattermost::ApplicationStartup::catalogLoaded, window,
        [window, &controller](bool valid) {
            if (valid)
                controller.restoreWorkspaceSelection();
            window->setProperty("catalogReady", true);
        });
#if defined(Q_OS_ANDROID) && defined(MATTERLEAST_ANDROID_FCM)
    QObject::connect(&runtime.startup(), &Mattermost::ApplicationStartup::catalogLoaded, &push,
                     &Mattermost::AndroidPush::catalogLoaded);
#endif
    runtime.startup().start();
#ifdef MATTERLEAST_QUICK_SMOKE_TEST
    if (smokeTest)
        return runQuickSmokeTest(app, runtime, controller, engine, mainWindow, qmlWarnings);
#endif
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &controller, [&controller] {
        controller.checkpointForSuspend();
    });
    return app.exec();
}
