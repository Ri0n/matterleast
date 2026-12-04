// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include <QGuiApplication>
#include <QQuickItem>
#include <QTimer>
#include <QQmlError>
#include <QJSValue>
#include <QNetworkInformation>
#include <QSslSocket>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlProperty>
#include <QFile>
#include <QQuickWindow>
#include <QKeyEvent>
#include <QInputMethod>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QCloseEvent>
#include <QPointer>
#include <memory>
#include <QQuickImageProvider>
#include <QPainter>
#include <QPainterPath>
#include <QImage>
#include <QFontMetricsF>
#include "ui/EmojiFont.h"
#include <QThread>
#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "graphics/AvatarImage.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/SidebarItem.h"
#include <functional>
#include <QJsonArray>
#include "channel-tree/RecentMentionsIcon.h"
#include <QVariant>
#include <QJsonObject>
#include <QUrl>
#include "application/ApplicationRuntime.h"
#include "MobileController.h"
#include "notifications/AccountNotifications.h"
#include "MobileMarkdown.h"
#include "MobileImageLayout.h"
#include <QTextDocument>
#include <QTemporaryFile>
#include <QDir>
#include "backend/DraftService.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "chat-area/post/PostStructuredProjection.h"
#include "backend/ServerDialogSubmission.h"
#include "backend/types/BackendPoll.h"
#include "crypto/CryptoInitializer.h"
#include "build-config.h"

namespace {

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
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        if (invoked && !handled.toBool() && key->key() == Qt::Key_Back) {
            // Only a genuinely empty navigation stack permits the platform's
            // moveTaskToBack. Older Qt may quit, so keep its root Back consumed.
            key->ignore();
            return false;
        }
#endif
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
        QImage image(edge, edge, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::TextAntialiasing);
        auto font = Mattermost::EmojiFont::applySystemEmojiFamily(QGuiApplication::font());
        font.setPixelSize(qMax(1, qRound(edge * 0.72)));
        const auto advance = QFontMetricsF(font).horizontalAdvance(glyph);
        if (advance > edge * 0.90)
            font.setPixelSize(qMax(1, qRound(font.pixelSize() * edge * 0.90 / advance)));
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(image.rect(), Qt::AlignCenter | Qt::TextSingleLine, glyph);
        painter.end();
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
            icon = ChannelIcons::conversation(BackendChannel::groupChannel, false);
        else if (name == QLatin1String("private"))
            icon = ChannelIcons::conversation(BackendChannel::privateChannel, false);
        else if (name == QLatin1String("member"))
            icon = ChannelIcons::member();
        else if (name == QLatin1String("thread"))
            icon = ChannelIcons::thread();
        else if (name == QLatin1String("mentions"))
            icon = QIcon(recentMentionsPixmap(color));
        else if (name == QLatin1String("saved"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/bookmark.svg"));
        else if (name == QLatin1String("drafts"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/edit.svg"));
        else if (name == QLatin1String("favorite"))
            icon = QIcon(QStringLiteral(":/sidebar-icons/heart-filled.svg"));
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
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("matterleast"));
    app.setApplicationName(QStringLiteral("MatterLeast"));
    app.setApplicationDisplayName(QStringLiteral("MatterLeast"));
    app.setApplicationVersion(QStringLiteral(PROJECT_VER));
    Mattermost::initializeCrypto();
    Mattermost::ApplicationRuntime runtime;
    runtime.initialize();
    if (QNetworkInformation::loadDefaultBackend()) {
        QObject::connect(QNetworkInformation::instance(), &QNetworkInformation::reachabilityChanged,
                         &runtime.accounts(), &Mattermost::AccountManager::onNetworkChanged);
    }

    if (!QSslSocket::supportsSsl())
        qWarning("No Qt TLS backend available; HTTPS sign-in will not work");
    Mattermost::MobileController controller(runtime.accounts());
    Mattermost::AccountNotifications notifications(runtime.plugins(),
        [&controller](Mattermost::Backend& session, const QString& channel, const QString& root) {
            return controller.notificationDestinationVisible(session, channel, root);
        });
    QObject::connect(&runtime.accounts(), &Mattermost::AccountManager::accountConnected, &notifications,
        [&notifications](Mattermost::Account* owner, Mattermost::Backend*) { if (owner) notifications.watch(*owner); });
    QObject::connect(&runtime.accounts(), &Mattermost::AccountManager::sessionRetirementRequested, &notifications,
        [&notifications](Mattermost::Account*, Mattermost::Backend* session) { notifications.unwatch(session); });
    QObject::connect(&runtime.accounts(), &Mattermost::AccountManager::accountUnregistered, &notifications,
        [&notifications](Mattermost::Backend* session) { notifications.unwatch(session); });
    QObject::connect(&notifications, &Mattermost::AccountNotifications::notificationRequested, &controller,
        [&controller](const QString& title, const QString& body, const Mattermost::NotificationTarget& target, bool) {
            controller.receiveNotification(title, body, target);
        });
    QObject::connect(&notifications, &Mattermost::AccountNotifications::sessionCleared, &controller,
        &Mattermost::MobileController::clearSessionNotification);
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &controller,
        [&controller](Qt::ApplicationState state) {
            controller.setApplicationActive(state == Qt::ApplicationActive);
        });
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("avatars"), new MobileAvatarProvider(runtime.accounts()));
    engine.addImageProvider(QStringLiteral("reaction-glyphs"), new MobileReactionGlyphProvider);
    auto* sidebarIcons = new MobileSidebarIconProvider;
    engine.addImageProvider(QStringLiteral("sidebar-icons"), sidebarIcons);
    engine.setInitialProperties({
        {QStringLiteral("controller"), QVariant::fromValue(&controller)}
    });
    bool qmlWarnings = false;
    const bool smokeTest = app.arguments().contains(QStringLiteral("--qml-smoke-test"));
    if (smokeTest) {
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
            [&qmlWarnings](const QList<QQmlError>& warnings) {
                if (!warnings.isEmpty())
                    qmlWarnings = true;
            });
    }
    engine.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto* window = engine.rootObjects().constFirst();
    auto* mainWindow = qobject_cast<QQuickWindow*>(window);
    if (!mainWindow)
        return 1;
    MobileBackFilter backFilter(mainWindow);
    app.installEventFilter(&backFilter);
    QObject::connect(&runtime.startup(), &Mattermost::ApplicationStartup::catalogLoaded, window,
        [window, &controller](bool valid) {
            if (valid)
                controller.restoreWorkspaceSelection();
            window->setProperty("catalogReady", true);
        });
    runtime.startup().start();
    if (smokeTest) {
        // Verify the resource aliases and shared glyphs before exercising QML.
        for (const auto* name : {"group", "private", "member", "thread",
                                 "mentions", "saved", "drafts", "favorite"}) {
            if (sidebarIcons->requestPixmap(QString::fromLatin1(name) + QStringLiteral("/b7ced9"),
                                             nullptr, QSize(72, 72)).isNull())
                return 1;
        }
        for (const auto* icon : {"paperclip.svg", "emoji.svg", "voice-microphone.svg",
                                 "link.svg", "eye.svg", "format-bullet-list.svg", "format-numbered-list.svg",
                                 "message-balloon.svg"}) {
            if (!QFile::exists(QStringLiteral(":/sidebar-icons/") + QString::fromLatin1(icon)))
                return 1;
        }
        MobileReactionGlyphProvider reactionGlyphs;
        const auto checkGlyph = reactionGlyphs.requestImage(
            QString::fromLatin1(QStringLiteral("✅").toUtf8().toHex()), nullptr, QSize(72, 72));
        if (checkGlyph.isNull() || !checkGlyph.hasAlphaChannel()
            || checkGlyph.pixelColor(0, 0).alpha() != 0
            || checkGlyph.pixelColor(checkGlyph.width() - 1, checkGlyph.height() - 1).alpha() != 0
            || !reactionGlyphs.requestImage(QStringLiteral("not-hex"), nullptr, QSize()).isNull()) {
            qWarning("Reaction glyph smoke: transparent raster or invalid input handling failed");
            return 1;
        }
        // Exercise the same adapter that renders live bubbles, including
        // safe image fallback and rejection of unsafe URL schemes.
        Mattermost::MobileMarkdown markdown;
        const QString html = markdown.render(
            QStringLiteral("**Bold** [Link](https://example.com)\n![Secret](file:///private.png)"),
            app.font(), QColor(Qt::white), QColor(Qt::cyan));
        QTextDocument rendered;
        rendered.setHtml(html);
        if (!rendered.toPlainText().contains(QStringLiteral("Bold Link"))
            || html.contains(QStringLiteral("<img"), Qt::CaseInsensitive)
            || !html.contains(QStringLiteral("https://example.com"))
            || markdown.openLink(QStringLiteral("file:///private.png")))
            return 1;
        Mattermost::MobileImageLayout imageLayout;
        const QVariantList media {
            QVariantMap{{"id", "a"}, {"name", "Landscape"}, {"width", 800}, {"height", 600}, {"video", false}},
            QVariantMap{{"id", "b"}, {"name", "Portrait"}, {"width", 600}, {"height", 800}, {"video", false}},
            QVariantMap{{"id", "c"}, {"name", "Video"}, {"video", true}},
            QVariantMap{{"id", "d"}, {"name", "Panorama"}, {"width", 1}, {"height", 1000}, {"video", false}}
        };
        const auto inlineProjection = markdown.project(QStringLiteral(
            "Before **bold**\n![One](/api/v4/files/a)\nBetween\n"
            "![Again](/api/v4/files/a)\n![Unknown](/api/v4/files/unknown)\n"
            "![Video](/api/v4/files/c)\n![Local](file:///private.png)\n"
            "`![Code](/api/v4/files/b)`\nAfter"), media, app.font(), QColor(Qt::white), QColor(Qt::cyan));
        const auto parts = inlineProjection.value("parts").toList();
        QString combined;
        int inlineCount = 0;
        for (const auto& value : parts) {
            const auto part = value.toMap();
            if (part.value("mediaIndex").toInt() >= 0) {
                if (part.value("mediaIndex").toInt() != 0) return 1;
                ++inlineCount;
            } else {
                const auto fragment = part.value("html").toString();
                if (fragment.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) return 1;
                rendered.setHtml(fragment);
                combined += rendered.toPlainText();
            }
        }
        if (inlineCount != 2 || !combined.contains(QStringLiteral("Before bold"))
            || !combined.contains(QStringLiteral("Between")) || !combined.contains(QStringLiteral("Unknown"))
            || !combined.contains(QStringLiteral("Local")) || !combined.contains(QStringLiteral("After"))
            || inlineProjection.value("remaining").toList() != QVariantList{1, 2, 3})
            return 1;
        const QJsonObject structuredProps{{"attachments", QJsonArray{QJsonObject{
            {"title", "Review"}, {"text", "A structured message"},
            {"actions", QJsonArray{QJsonObject{{"id", "approve"}, {"name", "Approve"}, {"type", "button"}},
                QJsonObject{{"id", "../invalid"}, {"name", "Invalid"}},
                QJsonObject{{"id", "select"}, {"name", "Select"}, {"type", "select"}}}}}}}};
        const auto cards = Mattermost::structuredPostCards(structuredProps);
        if (cards.size() != 1 || cards.first().toMap().value("actions").toList().size() != 1
            || !cards.first().toMap().value("markdown").toString().contains(QStringLiteral("Review"))
            || !Mattermost::hasStructuredButtonAction(structuredProps, QStringLiteral("approve"))
            || Mattermost::hasStructuredButtonAction(structuredProps, QStringLiteral("../invalid"))
            || Mattermost::hasStructuredButtonAction(structuredProps, QStringLiteral("select"))) {
            qWarning("Structured post smoke: invalid projection or action admission");
            return 1;
        }
        Mattermost::BackendPoll samplePoll(QStringLiteral("poll-smoke"), QJsonObject{
            {"title", "Question"}, {"actions", QJsonArray{
                QJsonObject{{"id", "vote0"}, {"name", "A"}},
                QJsonObject{{"id", "endPoll"}, {"name", "End"}},
                QJsonObject{{"id", "addOption"}, {"name", "Add"}}}}});
        if (!Mattermost::isPollVoteAction(samplePoll, QStringLiteral("vote0"))
            || Mattermost::isPollVoteAction(samplePoll, QStringLiteral("endPoll"))
            || Mattermost::isPollManagementActionAllowed(samplePoll, QStringLiteral("endPoll"))) return 1;
        samplePoll.metadata.hasAdminPermissions = true;
        if (!Mattermost::isPollManagementActionAllowed(samplePoll, QStringLiteral("endPoll"))
            || Mattermost::pollCard(samplePoll, true).value("options").toList().size() != 3
            || Mattermost::pollCard(samplePoll, false).value("options").toList().size() != 1) return 1;
        if (Mattermost::serverDialogFieldError(QJsonValue(), QStringLiteral("Field"), false, 0, 0).isEmpty()
            || !Mattermost::serverDialogFieldError(QJsonValue(false), QStringLiteral("Field"), false, 0, 0).isEmpty()
            || Mattermost::serverDialogFieldError(QJsonValue(QStringLiteral("a")), QStringLiteral("Field"), false, 2, 0).isEmpty())
            return 1;
        const auto tiles = imageLayout.calculate(media, 240).value("items").toList();
        if (tiles.size() != media.size())
            return 1;
        for (const auto& item : tiles) {
            const auto tile = item.toMap();
            if (tile.value("tileWidth").toInt() < 96
                || tile.value("tileHeight").toInt() < 96
                || tile.value("x").toInt() + tile.value("tileWidth").toInt() > 240)
                return 1;
        }
        // Send actual key events through the application filter rather than
        // invoking a Shortcut signal (which bypassed platform routing).
        const auto sendKey = [](QObject* receiver, QEvent::Type type, int key) {
            QKeyEvent event(type, key, Qt::NoModifier);
            event.setAccepted(false);
            QCoreApplication::sendEvent(receiver, &event);
            return event.isAccepted();
        };
        const auto pressBack = [mainWindow, sendKey](int key = Qt::Key_Back) {
            return sendKey(mainWindow, QEvent::KeyPress, key)
                && sendKey(mainWindow, QEvent::KeyRelease, key);
        };
        const auto waitFor = [](const std::function<bool()>& predicate) {
            QElapsedTimer timer;
            timer.start();
            while (!predicate() && timer.elapsed() < 1500) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(1);
            }
            return predicate();
        };
        const auto topBackLayer = [window] {
            return window->property("activeBackPopup").value<QObject*>();
        };
        // Notification presenter keeps only the latest foreground banner and
        // rejects a delayed action from a replaced banner.
        controller.setApplicationActive(true);
        controller.receiveNotification(QStringLiteral("First"), QStringLiteral("<b>Plain</b>"), {});
        const auto previousNotice = controller.notification().value("token").toString();
        controller.receiveNotification(QStringLiteral("Second"), QStringLiteral("Message"), {});
        const auto currentNotice = controller.notification().value("token").toString();
        if (previousNotice.isEmpty() || previousNotice == currentNotice
            || controller.notification().value("actionable").toBool()) return 1;
        controller.dismissNotification(previousNotice);
        if (controller.notification().value("token").toString() != currentNotice) return 1;
        controller.setApplicationActive(false);
        if (!controller.notification().isEmpty()) return 1;
        controller.receiveNotification(QStringLiteral("Inactive"), QStringLiteral("Message"), {});
        if (!controller.notification().isEmpty()) return 1;
        controller.setApplicationActive(QGuiApplication::applicationState() == Qt::ApplicationActive);
        // A fresh profile must open the login form without manual navigation.
        if (controller.hasAccounts() || !window->property("loginVisible").toBool())
            return 1;
        auto* loader = window->findChild<QObject*>(QStringLiteral("mobilePageLoader"));
        if (!loader || !loader->property("item").value<QObject*>())
            return 1;
        auto* header = window->findChild<QQuickItem*>(QStringLiteral("mobileHeader"));
        auto* headerContent = window->findChild<QQuickItem*>(QStringLiteral("mobileHeaderContent"));
        if (!header || !headerContent)
            return 1;
        auto* server = window->findChild<QQuickItem*>(QStringLiteral("loginServerField"));
        auto* user = window->findChild<QQuickItem*>(QStringLiteral("loginUserField"));
        if (!server || !user)
            return 1;
        // Keep the login page alive across rendered frames; vary the text
        // and viewport height as when an Android keyboard opens/closes.
        QTimer loginEdits;
        int step = 0;
        std::unique_ptr<QObject> smokeBubble;
        QObject::connect(&loginEdits, &QTimer::timeout, &app, [&] {
            if (step < 12) {
                auto* field = step < 6 ? server : user;
                field->forceActiveFocus();
                field->setProperty("text", QString(step * 8 + 1, QLatin1Char('a')));
                window->setProperty("height", step % 2 ? 420 : 800);
                ++step;
                return;
            }
            loginEdits.stop();
            // The real content area must fit the touch target, with equal
            // top and bottom padding after the window has settled.
            if (headerContent->height() < 48
                || qAbs(headerContent->y() - (header->height() - headerContent->y()
                                             - headerContent->height())) > 0.5) {
                app.exit(1);
                return;
            }
            // Render the real delegate in the test only. No preview page or
            // synthetic conversation is shipped in the QML application.
            QQmlComponent component(&engine);
            component.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("MessageBubble"));
            smokeBubble.reset(component.createWithInitialProperties({
                {QStringLiteral("width"), 360},
                {QStringLiteral("outgoing"), false},
                {QStringLiteral("message"), QStringLiteral("**Bold** [Link](https://example.com)\n![Inline](/api/v4/files/a)\nAfter")},
                {QStringLiteral("author"), QStringLiteral("Smoke test")},
                {QStringLiteral("timestamp"), QStringLiteral("12:00")},
                {QStringLiteral("fullTimestamp"), QStringLiteral("04.12.2026 12:00")},
                {QStringLiteral("threadAvailable"), true},
                {QStringLiteral("reactionInteractive"), true},
                {QStringLiteral("replyCount"), 3},
                {QStringLiteral("reactions"), QVariantList{
                    QVariantMap{{"name", "+1"}, {"count", 2}, {"mine", true}},
                    QVariantMap{{"name", "custom"}, {"count", 1}, {"mine", false}}}},
                {QStringLiteral("media"), media}
            }));
            auto* bubble = qobject_cast<QQuickItem*>(smokeBubble.get());
            auto* quickWindow = qobject_cast<QQuickWindow*>(window);
            if (!bubble || !quickWindow) {
                app.exit(1);
                return;
            }
            bubble->setParentItem(quickWindow->contentItem());
            QTimer::singleShot(250, &app, [&] {
                // Use a credential-free catalog, with the second profile active.
                // Exercise the real shared tree and startup selection, not mocks.
                Mattermost::WorkspaceLayout layout;
                layout.accounts = {{QStringLiteral("a"), QStringLiteral("Server A")},
                                   {QStringLiteral("b"), QStringLiteral("Server B")}};
                layout.profiles = {{QStringLiteral("pa"), QStringLiteral("Profile A"), {QStringLiteral("a")}},
                                   {QStringLiteral("pb"), QStringLiteral("Profile B"), {QStringLiteral("b")}},
                                   {QStringLiteral("pab"), QStringLiteral("Combined"), {QStringLiteral("a"), QStringLiteral("b")}}};
                layout.views = {{QStringLiteral("va"), QStringLiteral("pa"), QStringLiteral("View A"), {QStringLiteral("a")}},
                                {QStringLiteral("vb"), QStringLiteral("pb"), QStringLiteral("View B"), {QStringLiteral("b")}},
                                {QStringLiteral("vab"), QStringLiteral("pab"), QStringLiteral("Combined"), {QStringLiteral("a"), QStringLiteral("b")}}};
                layout.activeViewId = QStringLiteral("vb");
                if (!runtime.accounts().load(layout.toJson())) {
                    app.exit(1);
                    return;
                }
                controller.restoreWorkspaceSelection();
                if (controller.accountId() != QStringLiteral("b")) {
                    app.exit(1);
                    return;
                }
                if (!smokeBubble || smokeBubble->property("implicitHeight").toReal() <= 36) {
                    app.exit(1);
                    return;
                }
                auto* reactionFlow = smokeBubble->findChild<QQuickItem*>(QStringLiteral("reactionFlow"));
                auto* footer = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageFooter"));
                auto* thread = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageThreadButton"));
                auto* addReaction = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageAddReactionButton"));
                auto* stamp = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageTimestamp"));
                // Repeater owns its delegates independently of their visual parent.
                QQuickItem* chip = nullptr;
                if (reactionFlow) {
                    for (auto* item : reactionFlow->childItems()) {
                        if (item->objectName() == QStringLiteral("messageReactionChip")) {
                            chip = item;
                            break;
                        }
                    }
                }
                const auto background = [](QObject* button) {
                    return QQmlProperty::read(button, QStringLiteral("background.color")).value<QColor>();
                };
                if (!reactionFlow || reactionFlow->implicitHeight() <= 0 || !footer
                    || !thread || !addReaction || !stamp || !chip || !thread->isVisible()
                    || !addReaction->isVisible()
                    || QQmlProperty::read(thread, QStringLiteral("icon.source")).toUrl()
                        != QUrl(QStringLiteral("qrc:/sidebar-icons/message-balloon.svg"))
                    || background(thread).alpha() == 0 || background(addReaction).alpha() != 0
                    || QQmlProperty::read(thread, QStringLiteral("background.radius")).toReal()
                        != QQmlProperty::read(chip, QStringLiteral("background.radius")).toReal()
                    || qAbs(stamp->y() + stamp->height() - footer->height()) > 1
                    || !QMetaObject::invokeMethod(stamp, "clicked")
                    || !stamp->property("text").toString().contains(QStringLiteral("04.12.2026"))
                    || !QMetaObject::invokeMethod(stamp, "clicked")
                    || stamp->property("text").toString() != QStringLiteral("12:00")) {
                    qWarning("Message footer smoke: shared row, chip style or timestamp failed");
                    app.exit(1);
                    return;
                }
                smokeBubble->setProperty("replyCount", 0);
                smokeBubble->setProperty("reactions", QVariantList{});
                if (!thread->isVisible() || !thread->property("text").toString().isEmpty()
                    || background(thread).alpha() != 0 || !addReaction->isVisible()) {
                    qWarning("Message footer smoke: empty thread/reaction affordances failed");
                    app.exit(1);
                    return;
                }
                const auto galleryProperty = smokeBubble->property("galleryMedia");
                const auto inlineMedia = galleryProperty.canConvert<QJSValue>()
                    ? galleryProperty.value<QJSValue>().toVariant().toList() : galleryProperty.toList();
                if (inlineMedia.size() != 3 || inlineMedia.first().toMap().value("id").toString() != QStringLiteral("b")) {
                    qWarning("Inline media smoke: wrong bottom gallery");
                    app.exit(1);
                    return;
                }
                smokeBubble.reset();
                // Exercise the actual conversation page and editor with two
                // retained offline channels. No second fake controller or
                // network credentials are needed to test draft routing.
                auto* account = runtime.accounts().account(QStringLiteral("b"));
                if (!account) {
                    app.exit(1);
                    return;
                }
                auto& storage = *account->storage();
                storage.addUser(QJsonObject{{"id", "smoke-user"}, {"username", "smoke-user"}}, true);
                if (!controller.profileModel()->profileExpiry(QStringLiteral("invalid")).isEmpty()
                    || !controller.profileModel()->profileExpiry(QStringLiteral("2000-01-01 12:00")).isEmpty()
                    || controller.profileModel()->profileExpiry(QStringLiteral("2099-01-01 12:00")).isEmpty()) {
                    qWarning("Profile smoke: custom status expiry validation failed");
                    app.exit(1);
                    return;
                }
                const bool wrongAccount = controller.openUserProfile(QStringLiteral("a"), QStringLiteral("smoke-user"));
                const bool openedProfile = controller.openUserProfile(QStringLiteral("b"), QStringLiteral("smoke-user"));
                const auto profile = controller.profileModel()->details();
                if (wrongAccount || !openedProfile || profile.value("username").toString() != QStringLiteral("smoke-user")
                    || profile.value("online").toBool()) {
                    qWarning("Profile smoke: missing retained profile or incorrect account scope");
                    app.exit(1);
                    return;
                }
                // The profile binding is pure; only the popup's explicit
                // observation owns a subscription, and closing releases it.
                auto* observed = storage.getUserById(QStringLiteral("smoke-user"));
                if (!observed) { app.exit(1); return; }
                const auto subscribedRevision = controller.profileModel()->revision();
                emit observed->onStatusChanged();
                if (controller.profileModel()->revision() != subscribedRevision + 1) {
                    qWarning("Profile smoke: scoped observer did not refresh");
                    app.exit(1);
                    return;
                }
                controller.profileModel()->clear();
                const auto closedRevision = controller.profileModel()->revision();
                emit observed->onStatusChanged();
                if (controller.profileModel()->revision() != closedRevision) {
                    qWarning("Profile smoke: observer survived popup closure");
                    app.exit(1);
                    return;
                }
                storage.addGroupChannel(QJsonObject{{"id", "smoke-one"}, {"type", "G"},
                    {"name", "one"}, {"display_name", "smoke-user, first"}});
                storage.addGroupChannel(QJsonObject{{"id", "smoke-two"}, {"type", "G"},
                    {"name", "two"}, {"display_name", "smoke-user, second"}});
                controller.setQueueMode(1);
                auto* queue = window->findChild<QQuickItem*>(QStringLiteral("mobileQueuePage"));
                auto* queueList = queue ? queue->findChild<QQuickItem*>(QStringLiteral("mobileQueueList")) : nullptr;
                if (!queue || !queue->isVisible() || !queueList
                    || queueList->property("maximumFlickVelocity").toReal() != 6000
                    || queueList->property("flickDeceleration").toReal() != 1500) {
                    qWarning("Queue smoke: missing list or unexpected touch scroll policy");
                    app.exit(1);
                    return;
                }
                controller.setQueueMode(0);
                // Channel actions and the on-demand filter share the header.
                auto* headerActions = window->findChild<QQuickItem*>(QStringLiteral("headerActionsButton"));
                auto* channelMenu = window->findChild<QObject*>(QStringLiteral("channelActionsMenu"));
                auto* searchAction = window->findChild<QObject*>(QStringLiteral("searchMessagesAction"));
                auto* channelPage = loader->property("item").value<QObject*>();
                auto* filter = window->findChild<QQuickItem*>(QStringLiteral("conversationSearch"));
                auto* filterButton = window->findChild<QQuickItem*>(QStringLiteral("channelSearchButton"));
                auto* backButton = window->findChild<QQuickItem*>(QStringLiteral("headerBackButton"));
                auto* navigationTitle = window->findChild<QQuickItem*>(QStringLiteral("mobileNavigationTitle"));
                auto* channelTree = channelPage ? channelPage->findChild<QQuickItem*>(QStringLiteral("mobileChannelTree")) : nullptr;
                if (!channelTree || channelTree->property("maximumFlickVelocity").toReal() != 6000
                    || channelTree->property("flickDeceleration").toReal() != 1500) {
                    qWarning("Channels smoke: missing tree or unexpected touch scroll policy");
                    app.exit(1);
                    return;
                }
                if (!headerActions || !headerActions->isVisible() || !channelMenu
                    || channelMenu->property("count").toInt() != 6 || !searchAction
                    || !filter || filter->isVisible() || !filterButton || !filterButton->isVisible()
                    || !backButton || !navigationTitle || !navigationTitle->isVisible()
                    || !QMetaObject::invokeMethod(filterButton, "clicked")
                    || !waitFor([&] { return filter->hasActiveFocus(); })
                    || !filter->isVisible() || navigationTitle->isVisible()
                    || filterButton->isVisible() || headerActions->isVisible()
                    || !filter->property("text").toString().isEmpty()
                    || !QQmlProperty::read(backButton, QStringLiteral("icon.source")).toUrl().path().endsWith("/close.svg")
                    || !filter->setProperty("text", QStringLiteral("first"))) {
                    qWarning("Channel filter smoke: open empty with focus and close affordance");
                    app.exit(1);
                    return;
                }
                window->setProperty("keyboardVisible", true);
                if (!pressBack() || filter->isVisible() || !filter->property("text").toString().isEmpty()
                    || !navigationTitle->isVisible() || controller.accountId() != QStringLiteral("b")
                    || !headerActions->isVisible() || !filterButton->isVisible()) {
                    qWarning("Channel filter smoke: Back must close search before navigation or IME");
                    app.exit(1);
                    return;
                }
                window->setProperty("keyboardVisible", false);
                if (!QMetaObject::invokeMethod(filterButton, "clicked")
                    || !filter->setProperty("text", QStringLiteral("second"))
                    || !QMetaObject::invokeMethod(backButton, "clicked")
                    || filter->isVisible() || !filter->property("text").toString().isEmpty()
                    || controller.accountId() != QStringLiteral("b")
                    || !QMetaObject::invokeMethod(filterButton, "clicked")
                    || !filter->setProperty("text", QStringLiteral("third"))) {
                    qWarning("Channel filter smoke: close button and reopen");
                    app.exit(1);
                    return;
                }
                controller.setQueueMode(1);
                if (filter->isVisible() || !filter->property("text").toString().isEmpty()
                    || filterButton->isVisible()) {
                    qWarning("Channel filter smoke: leaving Channels must reset search");
                    app.exit(1);
                    return;
                }
                controller.setQueueMode(0);
                if (!headerActions->isVisible() || !filterButton->isVisible()
                    || !QMetaObject::invokeMethod(searchAction, "triggered")
                    || controller.collection()->property("mode").toInt() != 4
                    || headerActions->isVisible()) {
                    qWarning("Channel header menu smoke: missing actions, filter or search routing");
                    app.exit(1);
                    return;
                }
                controller.back();
                auto* groupsAction = window->findChild<QObject*>(QStringLiteral("userGroupsAction"));
                auto* groupsPopup = window->findChild<QObject*>(QStringLiteral("userGroupsPopup"));
                controller.openUserGroups(QStringLiteral("b"));
                bool groupCreated = true;
                if (!groupsAction || !groupsPopup || controller.userGroups()->property("active").toBool()
                    || !QMetaObject::invokeMethod(controller.userGroups(), "createGroup", Q_RETURN_ARG(bool, groupCreated))
                    || groupCreated) {
                    qWarning("User groups smoke: offline group mutation must be rejected");
                    app.exit(1);
                    return;
                }
                if (!headerActions->isVisible()) {
                    app.exit(1);
                    return;
                }
                // Real popup stack and actual Back events. Check a dropdown,
                // a modal nested above it, busy guards and a closing layer.
                auto* join = window->findChild<QObject*>(QStringLiteral("joinTeamPopup"));
                auto* category = window->findChild<QObject*>(QStringLiteral("sidebarCategoryPopup"));
                auto* newPoll = window->findChild<QObject*>(QStringLiteral("newPollPopup"));
                if (!join || !category || !newPoll
                    || !join->setProperty("accounts", QVariantList{
                        QVariantMap{{"id", "a"}, {"label", "A"}},
                        QVariantMap{{"id", "b"}, {"label", "B"}}})
                    || !QMetaObject::invokeMethod(join, "open")
                    || !waitFor([&] { return topBackLayer() == join; })) {
                    qWarning("Back smoke: parent popup was not registered");
                    app.exit(1);
                    return;
                }
                auto* accountBox = join->findChild<QObject*>(QStringLiteral("joinTeamAccountBox"));
                auto* dropdown = accountBox ? accountBox->property("popup").value<QObject*>() : nullptr;
                if (!dropdown || !QMetaObject::invokeMethod(dropdown, "open")
                    || !waitFor([&] { return topBackLayer() == dropdown; })) {
                    qWarning("Back smoke: nested ComboBox popup was not registered");
                    app.exit(1);
                    return;
                }
                window->setProperty("keyboardVisible", true);
                if (!pressBack() || topBackLayer() != dropdown) {
                    qWarning("Back smoke: keyboard must take precedence over dropdown");
                    app.exit(1);
                    return;
                }
                window->setProperty("keyboardVisible", false);
                if (!sendKey(mainWindow, QEvent::KeyPress, Qt::Key_Back)
                    || !sendKey(mainWindow, QEvent::KeyPress, Qt::Key_Back)
                    || !sendKey(mainWindow, QEvent::KeyRelease, Qt::Key_Back)
                    || topBackLayer() != dropdown
                    || !sendKey(mainWindow, QEvent::KeyRelease, Qt::Key_Back)
                    || !waitFor([&] { return topBackLayer() == join; })
                    || !join->property("visible").toBool()) {
                    qWarning("Back smoke: duplicated Back must dismiss exactly one nested layer");
                    app.exit(1);
                    return;
                }
                if (!QMetaObject::invokeMethod(category, "open")
                    || !waitFor([&] { return topBackLayer() == category; })
                    || !category->setProperty("mode", QStringLiteral("rename"))
                    || !pressBack() || topBackLayer() != category
                    || !category->property("mode").toString().isEmpty()
                    || !pressBack() || !waitFor([&] { return topBackLayer() == join; })) {
                    qWarning("Back smoke: popup substep and underlying popup restoration failed");
                    app.exit(1);
                    return;
                }
                if (!QMetaObject::invokeMethod(newPoll, "open")
                    || !waitFor([&] { return topBackLayer() == newPoll; })
                    || !newPoll->setProperty("busy", true)
                    || !pressBack() || topBackLayer() != newPoll
                    || !newPoll->setProperty("busy", false)
                    || !pressBack() || !waitFor([&] { return topBackLayer() == join; })) {
                    qWarning("Back smoke: pending mutation guard failed");
                    app.exit(1);
                    return;
                }
                QCloseEvent legacyBack;
                QCoreApplication::sendEvent(mainWindow, &legacyBack);
                if (legacyBack.isAccepted()
                    || !waitFor([&] { return topBackLayer() == nullptr; })
                    || controller.accountId() != QStringLiteral("b") || !mainWindow->isVisible()) {
                    qWarning("Back smoke: legacy close fallback must dismiss only the popup");
                    app.exit(1);
                    return;
                }
                if (!QMetaObject::invokeMethod(channelMenu, "open")
                    || !waitFor([&] { return topBackLayer() == channelMenu; })
                    || !pressBack(Qt::Key_Escape)
                    || !waitFor([&] { return topBackLayer() == nullptr; })
                    || controller.accountId() != QStringLiteral("b")) {
                    qWarning("Back smoke: hamburger menu must not navigate away");
                    app.exit(1);
                    return;
                }
                const auto editor = [&]() -> QQuickItem* {
                    // Loader disposes of the previous page via deferred deletion.
                    // Never inspect an editor from an inactive page.
                    auto* page = loader->property("item").value<QObject*>();
                    return page ? page->findChild<QQuickItem*>(QStringLiteral("mobileComposerEditor")) : nullptr;
                };
                const auto verifyEditor = [&](const QString& channel, const QString& message) {
                    auto* field = editor();
                    const auto draft = controller.composerDraft();
                    if (controller.channelId() == channel && field
                        && field->property("text").toString() == message
                        && field->property("loadedDestination").toString() == draft.value("context").toString()
                        && draft.value("message").toString() == message)
                        return true;
                    qWarning() << "Composer smoke: expected" << channel << message
                               << "actual" << controller.channelId() << draft
                               << "editor" << (field ? field->property("text") : QVariant())
                               << "editor context" << (field ? field->property("loadedDestination") : QVariant());
                    return false;
                };
                controller.openChannel(QStringLiteral("smoke-one"));
                auto* chatPage = loader->property("item").value<QObject*>();
                const auto flatComposerAction = [chatPage](const char* name, const char* glyph) {
                    auto* button = chatPage ? chatPage->findChild<QQuickItem*>(QString::fromLatin1(name)) : nullptr;
                    if (!button)
                        return false;
                    const auto color = QQmlProperty::read(button, QStringLiteral("background.color")).value<QColor>();
                    const auto source = QQmlProperty::read(button, QStringLiteral("icon.source")).toUrl();
                    return color.isValid() && color.alpha() == 0
                        && (!glyph || source == QUrl(QStringLiteral("qrc:/sidebar-icons/") + QString::fromLatin1(glyph)));
                };
                auto* formattingToolbar = chatPage ? chatPage->findChild<QQuickItem*>(QStringLiteral("composerFormattingToolbar")) : nullptr;
                if (!formattingToolbar || formattingToolbar->isVisible()
                    || chatPage->findChild<QQuickItem*>(QStringLiteral("composerFormattingButton"))
                    || !flatComposerAction("composerAttachButton", "paperclip.svg")
                    || !flatComposerAction("composerEmojiButton", "emoji.svg")
                    || !flatComposerAction("composerSendButton", "voice-microphone.svg")) {
                    qWarning("Composer smoke: unexpected formatting toolbar or flat shared icons missing");
                    app.exit(1);
                    return;
                }
                // The offscreen platform has no native keyboard. Simulate only
                // its visibility input; exercise the actual QML focus binding.
                auto* composer = editor();
                auto* chatItem = qobject_cast<QQuickItem*>(chatPage);
                if (!composer || !chatItem) {
                    app.exit(1);
                    return;
                }
                composer->forceActiveFocus();
                if (formattingToolbar->isVisible()
                    || !formattingToolbar->setProperty("keyboardVisible", true)
                    || !formattingToolbar->isVisible()) {
                    qWarning("Composer smoke: formatting toolbar must follow keyboard visibility");
                    app.exit(1);
                    return;
                }
                chatItem->forceActiveFocus();
                if (formattingToolbar->isVisible()) {
                    qWarning("Composer smoke: formatting toolbar must hide when editor loses focus");
                    app.exit(1);
                    return;
                }
                composer->forceActiveFocus();
                if (!formattingToolbar->isVisible()
                    || !formattingToolbar->setProperty("keyboardVisible", false)
                    || formattingToolbar->isVisible()) {
                    qWarning("Composer smoke: hiding keyboard must hide formatting toolbar");
                    app.exit(1);
                    return;
                }
                const auto firstContext = controller.composerDraft().value("context").toString();
                auto* priorityAction = window->findChild<QObject*>(QStringLiteral("messagePriorityAction"));
                auto* priorityPopup = window->findChild<QObject*>(QStringLiteral("messagePriorityPopup"));
                if (!priorityAction || !priorityPopup || priorityAction->property("enabled").toBool()
                    || controller.setComposerPriority(firstContext, QStringLiteral("urgent"), true, true)
                    || !controller.composerPriority().value("value").toString().isEmpty()) {
                    qWarning("Priority smoke: offline composer must not accept priority mutation");
                    app.exit(1);
                    return;
                }
                if (!verifyEditor(QStringLiteral("smoke-one"), {})
                    || !editor()->setProperty("text", QStringLiteral("first draft"))
                    || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("first draft"))) {
                    app.exit(1);
                    return;
                }
                controller.openChannel(QStringLiteral("smoke-two"));
                controller.saveDraft(QStringLiteral("stale edit"), firstContext);
                if (!verifyEditor(QStringLiteral("smoke-two"), {})
                    || !editor()->setProperty("text", QStringLiteral("second draft"))
                    || !verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))) {
                    app.exit(1);
                    return;
                }
                controller.openChannel(QStringLiteral("smoke-one"));
                if (!verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("first draft"))) {
                    app.exit(1);
                    return;
                }
                // Exercise the shared completion and Markdown commands in
                // the actual Quick editor, without a mock data provider.
                if (!editor()->setProperty("text", QStringLiteral("@ch"))
                    || !editor()->setProperty("cursorPosition", 3)) {
                    qWarning("Composer smoke: could not set completion prefix");
                    app.exit(1);
                    return;
                }
                const auto completion = controller.composerCompletion(QStringLiteral("@ch"), 3,
                    controller.composerDraft().value("context").toString());
                const auto rows = completion.value("rows").toList();
                if (rows.isEmpty() || rows.first().toMap().value("token").toString() != QStringLiteral("channel")) {
                    qWarning() << "Composer smoke: missing special mention" << completion;
                    app.exit(1);
                    return;
                }
                if (!QMetaObject::invokeMethod(editor(), "acceptCompletion", Q_ARG(QVariant, QVariant(QStringLiteral("channel"))))
                    || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("@channel "))) {
                    app.exit(1);
                    return;
                }
                if (!editor()->setProperty("text", QStringLiteral("bold"))
                    || !QMetaObject::invokeMethod(editor(), "select", Q_ARG(int, 0), Q_ARG(int, 4))
                    || !QMetaObject::invokeMethod(editor(), "formatMarkdown", Q_ARG(QVariant, QVariant(QStringLiteral("bold"))))
                    || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("**bold**"))) {
                    qWarning("Composer smoke: Markdown formatting failed");
                    app.exit(1);
                    return;
                }
                QTemporaryFile draftImage(QDir::tempPath() + QStringLiteral("/matterleast-inline-XXXXXX.png"));
                if (!draftImage.open()) {
                    app.exit(1);
                    return;
                }
                const auto path = draftImage.fileName();
                draftImage.close();
                account->drafts().updateDraft(QStringLiteral("smoke-one"), {}, QStringLiteral("**bold**"), {}, {path});
                const auto context = controller.composerDraft().value("context").toString();
                const auto edit = controller.makeInlineAttachment(QStringLiteral("**bold**"), 8, 8, 0, path, context);
                const auto replacement = edit.value("replacement").toString();
                const auto refs = Mattermost::LocalAttachmentMarkdown::imageReferences(replacement);
                const auto localProjection = Mattermost::MobileMarkdown().projectDraft(
                    replacement + QStringLiteral("\n![Forbidden](file:///private.png)"),
                    QVariantList{true}, app.font(), QColor(Qt::white), QColor(Qt::cyan));
                const auto localParts = localProjection.value("parts").toList();
                if (localParts.isEmpty() || localParts.first().toMap().value("mediaIndex").toInt() != 0
                    || controller.draftImageSource(0, path, context).toLocalFile() != path
                    || !controller.draftImageSource(0, path + QStringLiteral(".png"), context).isEmpty()) {
                    qWarning("Inline draft preview: unsafe or missing projection");
                    app.exit(1);
                    return;
                }
                if (refs.size() != 1 || refs.first().attachmentIndex != 0 || replacement.contains(path)
                    || !controller.makeInlineAttachment(QStringLiteral("stale"), 0, 0, 0, path, context).isEmpty()
                    || !controller.makeInlineAttachment(QStringLiteral("**bold**"), 8, 8, 0, path + QStringLiteral(".png"), context).isEmpty()
                    || !QMetaObject::invokeMethod(editor(), "applyEdit", Q_ARG(QVariant, QVariant(edit)))
                    || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("**bold**") + replacement)) {
                    qWarning("Inline composer smoke: invalid edit or draft");
                    app.exit(1);
                    return;
                }
                controller.removeDraftFile(0, path, context);
                if (!Mattermost::LocalAttachmentMarkdown::imageReferences(controller.composerDraft().value("message").toString()).isEmpty()
                    || !controller.composerDraft().value("attachments").toStringList().isEmpty()
                    || !editor()->setProperty("text", QStringLiteral("**bold**"))
                    || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("**bold**"))) {
                    app.exit(1);
                    return;
                }
                // Pinned collection must use the existing channel snapshot
                // even offline and return to the owning conversation.
                auto* pinnedChannel = storage.getChannelById(QStringLiteral("smoke-one"));
                if (!pinnedChannel) {
                    app.exit(1);
                    return;
                }
                pinnedChannel->addPinnedPosts(QJsonArray{QStringLiteral("pin-smoke")}, QJsonObject{
                    {"pin-smoke", QJsonObject{{"id", "pin-smoke"}, {"channel_id", "smoke-one"},
                                              {"user_id", "smoke-user"}, {"message", "pinned"}}}});
                controller.openPinnedPosts();
                if (controller.collection()->rowCount() != 1 || !controller.channelId().isEmpty()) {
                    qWarning("Pinned collection smoke: missing cached pin");
                    app.exit(1);
                    return;
                }
                controller.back();
                if (!verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("**bold**"))) {
                    qWarning("Pinned collection smoke: did not restore conversation draft");
                    app.exit(1);
                    return;
                }
                if (!pressBack() || !controller.channelId().isEmpty()) {
                    qWarning("Back smoke: chat did not return to channels");
                    app.exit(1);
                    return;
                }
                auto* forwardButton = window->findChild<QQuickItem*>(QStringLiteral("historyForwardButton"));
                if (!forwardButton || !forwardButton->isVisible()
                    || !controller.canHistoryForward()
                    || !QMetaObject::invokeMethod(forwardButton, "clicked")
                    || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("**bold**"))
                    || !pressBack() || !controller.channelId().isEmpty()
                    || !controller.canHistoryForward()) {
                    qWarning("History smoke: parent Back must leave a usable Forward destination");
                    app.exit(1);
                    return;
                }
                controller.openChannel(QStringLiteral("smoke-two"));
                if (!verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))
                    || controller.canHistoryForward()
                    || !controller.historyBack() || !controller.channelId().isEmpty()
                    || !controller.historyForward()
                    || !verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))) {
                    qWarning("History smoke: branching and chronological movement failed");
                    app.exit(1);
                    return;
                }
                controller.openCollection(4);
                auto* searchCollection = qobject_cast<Mattermost::MobileCollectionModel*>(controller.collection());
                if (!searchCollection) {
                    app.exit(1);
                    return;
                }
                searchCollection->search(QStringLiteral("history smoke"));
                if (!controller.historyBack()
                    || !verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))
                    || !controller.historyForward()
                    || searchCollection->searchTerms() != QStringLiteral("history smoke")) {
                    qWarning("History smoke: search destination and query not restored");
                    app.exit(1);
                    return;
                }
                if (!window->findChild<QQuickItem*>(QStringLiteral("mobileCollectionPage"))
                    || !pressBack() || controller.collection()->property("mode").toInt() != 0
                    || controller.accountId() != QStringLiteral("b")
                    || !pressBack(Qt::Key_Escape)
                    || !controller.accountId().isEmpty()) {
                    app.exit(1);
                    return;
                }
                if (!window->findChild<QQuickItem*>(QStringLiteral("serversPage"))
                    || !pressBack() || !mainWindow->isVisible()) {
                    qWarning("Back smoke: root Back must not close the window");
                    app.exit(1);
                    return;
                }
                // Root login with existing accounts must return to Servers.
                window->setProperty("showLogin", true);
                if (!window->property("loginVisible").toBool() || !pressBack()
                    || window->property("loginVisible").toBool()) {
                    qWarning("Back smoke: login did not return to Servers");
                    app.exit(1);
                    return;
                }
                auto* other = runtime.accounts().account(QStringLiteral("a"));
                if (!other) {
                    app.exit(1);
                    return;
                }
                other->storage()->addTeam(QJsonObject{{"id", "same-team"}, {"name", "team"}, {"display_name", "Team A"}});
                storage.addTeam(QJsonObject{{"id", "same-team"}, {"name", "team"}, {"display_name", "Team B"}});
                controller.openWorkspace(QStringLiteral("vab"), QStringLiteral("b"));
                const auto* sidebar = controller.sidebar();
                using namespace Mattermost::SidebarItem;
                QModelIndex draftA;
                QModelIndex sharedDms;
                int teams = 0;
                QString visibleOwner;
                std::function<void(const QModelIndex&)> inspect = [&](const QModelIndex& parent) {
                    for (int i = 0; i < sidebar->rowCount(parent); ++i) {
                        const auto index = sidebar->index(i, 0, parent);
                        const auto kind = index.data(KindRole).toInt();
                        if (kind == SharedConversations)
                            sharedDms = index;
                        if (kind == Team && index.data(TeamIdRole).toString() == QStringLiteral("same-team")) {
                            ++teams;
                            visibleOwner = index.data(AccountIdRole).toString();
                        }
                        if (kind == VirtualDestination && index.data(AccountIdRole).toString() == QStringLiteral("a")
                            && index.data(DestinationRole).toInt() == DraftsDestination)
                            draftA = index;
                        inspect(index);
                    }
                };
                inspect({});
                if (controller.sidebarTeamCount() != 2 || teams != 1 || visibleOwner != QStringLiteral("b")
                    || !controller.sidebarTeamTitle().contains(QStringLiteral("Team B"))
                    || !controller.switchSidebarTeam(true)) {
                    qWarning() << "Merged sidebar smoke: initial team or swipe target missing" << teams << visibleOwner;
                    app.exit(1);
                    return;
                }
                teams = 0;
                visibleOwner.clear();
                inspect({});
                if (teams != 1 || visibleOwner != QStringLiteral("a") || !draftA.isValid()
                    || !controller.sidebarTeamTitle().contains(QStringLiteral("Team A"))
                    || controller.accountId() != QStringLiteral("a")) {
                    qWarning("Merged sidebar smoke: team swipe did not select account-qualified branch");
                    app.exit(1);
                    return;
                }
                const auto sortTarget = controller.sidebarCategoryTarget(sharedDms);
                if (!sortTarget.value("mergedSorting").toBool()
                    || sortTarget.value("view").toString() != QStringLiteral("vab")
                    || controller.setMergedDirectSorting(QStringLiteral("va"), QStringLiteral("alpha"))
                    || controller.setMergedDirectSorting(QStringLiteral("vab"), QStringLiteral("manual"))
                    || !controller.setMergedDirectSorting(QStringLiteral("vab"), QStringLiteral("alpha"))) {
                    qWarning("Merged sidebar smoke: view-scoped sorting admission");
                    app.exit(1);
                    return;
                }
                // A layout update can invalidate proxy indexes.
                draftA = {};
                sharedDms = {};
                teams = 0;
                inspect({});
                if (!draftA.isValid() || controller.sidebarCategoryTarget(sharedDms).value("sorting").toString()
                        != QStringLiteral("alpha")) {
                    qWarning("Merged sidebar smoke: saved sorting or retained team missing");
                    app.exit(1);
                    return;
                }
                controller.activateSidebar(draftA);
                if (controller.accountId() != QStringLiteral("a")) {
                    qWarning("Merged sidebar smoke: routed to wrong account");
                    app.exit(1);
                    return;
                }
                controller.back();
                controller.back();
                // Single-account pages show categories directly, not a second
                // copy of the title; a swipe changes the semantic team root.
                other->storage()->addTeam(QJsonObject{{"id", "another-team"}, {"name", "another"},
                    {"display_name", "Another team"}});
                controller.openWorkspace(QStringLiteral("va"), QStringLiteral("a"));
                const auto initialTeam = controller.sidebarTeamRootIndex();
                const auto initialTeamId = initialTeam.data(TeamIdRole).toString();
                if (controller.sidebarTeamCount() != 2 || !initialTeam.isValid()
                    || initialTeam.data(KindRole).toInt() != Team
                    || !controller.switchSidebarTeam(true)
                    || !controller.sidebarTeamRootIndex().isValid()
                    || controller.sidebarTeamRootIndex().data(TeamIdRole).toString()
                        == initialTeamId) {
                    qWarning("Single-account sidebar smoke: title swipe must switch team root");
                    app.exit(1);
                    return;
                }
                if (!waitFor([&] {
                    auto* currentPage = loader->property("item").value<QObject*>();
                    auto* teamTree = currentPage
                        ? currentPage->findChild<QQuickItem*>(QStringLiteral("mobileChannelTree")) : nullptr;
                    return teamTree && teamTree->property("rootIndex").value<QModelIndex>()
                        == controller.sidebarTeamRootIndex();
                })) {
                    qWarning("Single-account sidebar smoke: tree root did not follow team selection");
                    app.exit(1);
                    return;
                }
                controller.back();
                QTimer::singleShot(250, &app, [&app, &qmlWarnings] { app.exit(qmlWarnings ? 1 : 0); });
            });
        });
        loginEdits.start(50);
        return app.exec();
    }
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &controller, [&controller] {
        controller.checkpointForSuspend();
    });
    return app.exec();
}
