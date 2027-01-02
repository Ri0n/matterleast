// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include <QGuiApplication>
#include <QClipboard>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include "AnimatedEmojiFixture.h"
#include "qiteanimation.h"
#include <QFont>
#include "settings-form/SettingsForm.h"
#include "options/MLOptions.h"
#include "options/ApplicationSettings.h"
#include "Settings.h"
#include <QTimer>
#include <QJSValue>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlProperty>
#include <QFile>
#include <QQuickWindow>
#include <QTest>
#include <QSignalSpy>
#include "mobile/MobileVideoFrameSource.h"
#include "mobile/MobileAttachmentImage.h"
#include "PreviewHttpServer.h"
#include "FakeMattermostServer.h"
#include "backend/SessionTokenStore.h"
#include <QKeyEvent>
#include <QMouseEvent>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QCloseEvent>
#include <QPointer>
#include <memory>
#include <QQuickImageProvider>
#include <QImage>
#include <QThread>
#include "backend/AccountManager.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/ConversationsManager.h"
#include "backend/SidebarTeamState.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "channel-tree/SidebarItem.h"
#include <functional>
#include <QJsonArray>
#include <QVariant>
#include <QJsonObject>
#include <QUrl>
#include "application/ApplicationRuntime.h"
#include "mobile/MobileController.h"
#include "mobile/MobileMarkdown.h"
#include "mobile/MobileImageLayout.h"
#include "graphics/AppearancePalette.h"
#include <QTextDocument>
#include <QTextBlock>
#include <QTextFragment>
#include <QFontInfo>
#include <QTextCursor>
#include <QTextCharFormat>
#include "ui/EmojiRaster.h"
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include "backend/PostCacheService.h"
#include <QDir>
#include "backend/DraftService.h"
#include "backend/PendingPostService.h"
#include "backend/FollowingModel.h"
#include "backend/AttachmentUploadService.h"
#include "backend/AttachmentService.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "chat-area/post/PostStructuredProjection.h"
#include "backend/types/BackendPoll.h"
#include "backend/types/BackendChannel.h"

int runQuickSmokeTest(QGuiApplication& app, Mattermost::ApplicationRuntime& runtime,
                      Mattermost::MobileController& controller, QQmlApplicationEngine& engine,
                      QQuickWindow* mainWindow, bool& qmlWarnings)
{
    auto* window = static_cast<QObject*>(mainWindow);
    // SAF's directory grant is platform-owned; the portable settings form
    // must expose the common ask preference without a fake local path.
    {
        Mattermost::ApplicationSettingsFeatures features;
        features.androidDownloads = true;
        std::unique_ptr<SettingsForm::Form> form(Mattermost::createApplicationSettings(nullptr, features));
        const auto values = form->values();
        if (!values.contains(QString::fromLatin1(DOWNLOAD_ASK))
            || !values.contains(QString::fromLatin1(DOWNLOAD_MAX_MB))
            || values.contains(QString::fromLatin1(DOWNLOAD_LOCATION))
            || !values.contains(QString::fromLatin1(EMOJI_DEFAULT_GENDER))
            || !values.contains(QString::fromLatin1(CHAT_BUBBLE_ALLOW_TRAILING))
            || !form->enabled(QString::fromLatin1(CHAT_BUBBLE_ALLOW_TRAILING))) {
            qWarning("Settings smoke: Android download descriptors are inconsistent");
            return 1;
        }
    }
    auto* sidebarIcons = static_cast<QQuickImageProvider*>(engine.imageProvider(QStringLiteral("sidebar-icons")));
    // Verify the resource aliases and shared glyphs before exercising QML.
    for (const auto* name : {"group", "private", "member", "thread",
                             "mentions", "saved", "drafts", "favorite", "search", "file", "link"}) {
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
    auto& reactionGlyphs = *static_cast<QQuickImageProvider*>(engine.imageProvider(QStringLiteral("reaction-glyphs")));
    const auto checkGlyph = reactionGlyphs.requestImage(
        QString::fromLatin1(QStringLiteral("✅").toUtf8().toHex()), nullptr, QSize(72, 72));
    if (checkGlyph.isNull() || !checkGlyph.hasAlphaChannel()
        || checkGlyph.pixelColor(0, 0).alpha() != 0
        || checkGlyph.pixelColor(checkGlyph.width() - 1, checkGlyph.height() - 1).alpha() != 0
        || !reactionGlyphs.requestImage(QStringLiteral("not-hex"), nullptr, QSize()).isNull()) {
        qWarning("Reaction glyph smoke: transparent raster or invalid input handling failed");
        return 1;
    }
    // Verify the real gesture does not wait for click/release to become held.
    {
        QQuickWindow gestureWindow;
        gestureWindow.resize(160, 240);
        QQmlComponent component(&engine);
        component.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("VoiceRecordGesture"));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {QStringLiteral("x"), 40}, {QStringLiteral("y"), 140},
            {QStringLiteral("width"), 48}, {QStringLiteral("height"), 48},
            {QStringLiteral("available"), true}}));
        auto* gesture = qobject_cast<QQuickItem*>(object.get());
        if (!gesture) return 1;
        gesture->setParentItem(gestureWindow.contentItem());
        gestureWindow.show();
        QCoreApplication::processEvents();
        const auto mouse = [&](QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, pos, pos, gestureWindow.mapToGlobal(pos.toPoint()), button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(&gestureWindow, &event);
        };
        mouse(QEvent::MouseButtonPress, {64, 164}, Qt::LeftButton, Qt::LeftButton);
        if (!gesture->property("holding").toBool()) {
            qWarning("Voice gesture smoke: recording gesture did not start on press");
            return 1;
        }
        gesture->setProperty("recording", true);
        gesture->setProperty("available", false);
        mouse(QEvent::MouseMove, {64, 80}, Qt::NoButton, Qt::LeftButton);
        if (!gesture->property("holding").toBool() || !gesture->property("locked").toBool()) {
            qWarning("Voice gesture smoke: upward movement failed to lock");
            return 1;
        }
        mouse(QEvent::MouseButtonRelease, {64, 80}, Qt::LeftButton, Qt::NoButton);
        if (gesture->property("holding").toBool() || !gesture->property("locked").toBool())
            return 1;
        gesture->setProperty("recording", false);
        if (gesture->property("locked").toBool()) return 1;
        gestureWindow.hide();
    }
    // Send real pointer events to the live-chat opt-in gesture contract.
    // Collection delegates keep the default behavior.
    {
        QQuickWindow selectionWindow;
        selectionWindow.resize(360, 240);
        QQmlComponent component(&engine);
        component.setData(R"QML(
            import QtQuick
            import MatterLeast.Mobile
            Item {
                id: fixture
                width: 360
                height: 240
                property int menus: 0
                property int selections: 0
                MessageBubble {
                    objectName: "selectionTestBubble"
                    width: parent.width
                    outgoing: false
                    message: "A message for gesture testing"
                    selectionEnabled: true
                    onActivated: ++fixture.menus
                    onSelectionRequested: {
                        ++fixture.selections
                        selectionMode = !selectionMode
                        selected = selectionMode
                    }
                }
            }
        )QML", QUrl());
        std::unique_ptr<QObject> object(component.create());
        auto* fixture = qobject_cast<QQuickItem*>(object.get());
        if (!fixture)
            return 1;
        fixture->setParentItem(selectionWindow.contentItem());
        selectionWindow.show();
        QCoreApplication::processEvents();
        auto* surface = fixture->findChild<QQuickItem*>(QStringLiteral("messageBubbleSurface"));
        auto* body = fixture->findChild<QQuickItem*>(QStringLiteral("messageBody"));
        auto* row = fixture->findChild<QQuickItem*>(QStringLiteral("selectionTestBubble"));
        if (!surface || !body || !row || body->width() <= 0 || body->height() <= 0)
            return 1;
        // Plain text must not instantiate hidden rich-card Controls. Live
        // changes can still create and retire each exact optional subtree.
        struct OptionalContent {
            const char* loader;
            const char* property;
            QVariant populated;
            QVariant empty;
        };
        const OptionalContent optional[] = {
            {"messageQuoteLoader", "quote", QVariantMap{{"id", "quote"}, {"title", "User A"}, {"text", "A quote"}}, QVariantMap{}},
            {"messageCallLoader", "callAction", QStringLiteral("accept"), QString()},
            {"messageMeetingLoader", "ktalk", QVariantMap{{"link", "https://example.invalid/meeting"}}, QVariantMap{}},
            {"messagePollLoader", "poll", QVariantMap{{"title", "Question"}, {"options", QVariantList{
                QVariantMap{{"name", "Choice"}, {"action", "vote"}}}}}, QVariantMap{}},
            {"messageMediaLoader", "media", QVariantList{QVariantMap{{"id", "image"}, {"name", "test.png"},
                {"width", 100}, {"height", 100}}}, QVariantList{}},
            {"messageRetryLoader", "failed", true, false},
        };
        for (const auto& content : optional) {
            auto* loader = row->findChild<QObject*>(QString::fromLatin1(content.loader));
            if (!loader || loader->property("active").toBool() || loader->property("item").value<QObject*>()
                || !row->setProperty(content.property, content.populated)) {
                qWarning() << "Plain bubble instantiated hidden content:" << content.loader;
                return 1;
            }
            QCoreApplication::processEvents();
            if (!loader->property("active").toBool() || !loader->property("item").value<QObject*>()
                || !row->setProperty(content.property, content.empty)) {
                qWarning() << "Optional bubble content did not activate:" << content.loader;
                return 1;
            }
            QCoreApplication::processEvents();
            if (loader->property("active").toBool() || loader->property("item").value<QObject*>()) {
                qWarning() << "Optional bubble content failed to retire:" << content.loader;
                return 1;
            }
        }
        const auto mouse = [&](QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, pos, pos, selectionWindow.mapToGlobal(pos.toPoint()),
                              button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(&selectionWindow, &event);
        };
        const auto point = [&] { return body->mapToScene(QPointF(body->width()/2, body->height()/2)); };
        const auto tap = [&](QPointF pos) {
            mouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
            QCoreApplication::processEvents();
            QCoreApplication::processEvents();
        };
        tap(point());
        if (fixture->property("menus").toInt() != 1 || fixture->property("selections").toInt() != 0) {
            qWarning("Message selection smoke: short tap did not request the menu");
            return 1;
        }
        const auto heldPoint = point();
        mouse(QEvent::MouseButtonPress, heldPoint, Qt::LeftButton, Qt::LeftButton);
        QElapsedTimer hold;
        hold.start();
        while (fixture->property("selections").toInt() == 0 && hold.elapsed() < 1500) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(1);
        }
        mouse(QEvent::MouseButtonRelease, heldPoint, Qt::LeftButton, Qt::NoButton);
        QCoreApplication::processEvents();
        if (fixture->property("selections").toInt() != 1 || fixture->property("menus").toInt() != 1
            || !row->property("selectionMode").toBool()) {
            qWarning("Message selection smoke: long press must select without opening the menu");
            return 1;
        }
        tap(point());
        if (fixture->property("selections").toInt() != 2 || fixture->property("menus").toInt() != 1
            || row->property("selectionMode").toBool()) {
            qWarning("Message selection smoke: selection-mode tap did not toggle the row");
            return 1;
        }
        // Selection is in the original bubble. Drag a real touch point from
        // the leading grip and ensure the menu and whole-post gestures stay idle.
        row->setProperty("selectingText", true);
        // Wait for the Column to polish after swapping the body renderer.
        QTest::qWait(50);
        auto* edit = row->findChild<QQuickItem*>(QStringLiteral("messageSelectionText"));
        auto* startGrip = row->findChild<QQuickItem*>(QStringLiteral("messageSelectionStart"));
        auto* endGrip = row->findChild<QQuickItem*>(QStringLiteral("messageSelectionEnd"));
        if (!edit || !startGrip || !endGrip || body->isVisible() || !edit->isVisible()
            || edit->property("selectedText").toString() != row->property("message").toString()
            || edit->hasActiveFocus()) {
            qWarning("Inline selection did not select the bubble text");
            return 1;
        }
        auto* startDrag = row->findChild<QObject*>(QStringLiteral("startGripDrag"));
        if (!startDrag) return 1;
        QSignalSpy gripChanges(startDrag, SIGNAL(activeChanged()));
        const auto start = startGrip->mapToScene(QPointF(20, 20)).toPoint();
        auto drag = QTest::touchEvent(&selectionWindow, QTest::createTouchDevice(), false);
        drag.press(0, start).commit();
        QTest::qWait(20);
        drag.move(0, start + QPoint(20, 0)).commit();
        QTest::qWait(20);
        drag.move(0, start + QPoint(55, 0)).commit();
        QTest::qWait(20);
        const auto gripPosition = startGrip->mapToScene(QPointF(20, 20));
        const auto rangeDuringDrag = edit->property("selectedText");
        drag.release(0, start + QPoint(55, 0)).commit();
        QTest::qWait(20);
        if (edit->property("selectionStart").toInt() <= 0
            || edit->property("selectedText").toString().isEmpty()
            || fixture->property("menus").toInt() != 1 || fixture->property("selections").toInt() != 2) {
            qWarning() << "Inline selection grip did not adjust the range" << start
                       << gripChanges.count() << gripPosition << rangeDuringDrag
                       << edit->property("selectedText") << edit->size()
                       << startDrag->property("origin") << startGrip->property("caret")
                       << fixture->property("menus") << fixture->property("selections");
            return 1;
        }
        const int from = edit->property("selectionStart").toInt();
        const int to = edit->property("selectionEnd").toInt();
        const auto end = endGrip->mapToScene(QPointF(20, 20)).toPoint();
        drag.press(0, end).commit();
        QTest::qWait(20);
        drag.move(0, end - QPoint(20, 0)).commit();
        QTest::qWait(20);
        drag.move(0, end - QPoint(42, 0)).commit();
        QTest::qWait(20);
        drag.release(0, end - QPoint(42, 0)).commit();
        QTest::qWait(20);
        if (edit->property("selectionStart").toInt() != from
            || edit->property("selectionEnd").toInt() >= to
            || !QMetaObject::invokeMethod(edit, "selectAll")
            || edit->property("selectedText").toString() != row->property("message").toString()) {
            qWarning() << "Inline end grip or Select all failed" << end
                       << edit->property("selectionStart") << edit->property("selectionEnd");
            return 1;
        }
        row->setProperty("selectingText", false);
        QCoreApplication::processEvents();
        if (!body->isVisible()) return 1;
        selectionWindow.hide();
    }
    class FlickFixture final : public Mattermost::VirtualListModel {
    public:
        FlickFixture() { resetGeometry(); }
        void prepend() { ++count; insertGeometry(0, 1); }
        void jump(int offset) {
            _tail = false;
            _offset = offset;
            publishGeometry(_geometry.captureAnchor(_offset, false));
        }
    private:
        int count = 1000;
        int logicalCount() const override { return count; }
        int logicalIndex(const QString&) const override { return -1; }
        void refresh(Refresh) override {}
    };
    // A real touch beginning on a message belongs to the vertical
    // Flickable once its direction is established; later sideways drift
    // must not acquire a message swipe or navigate to a thread.
    {
        FlickFixture model;
        QQuickWindow swipeWindow;
        swipeWindow.resize(400, 440);
        QQmlComponent component(&engine);
        component.setData(R"QML(
            import QtQuick
            import MatterLeast.Mobile
            Item {
                id: fixture
                width: 400
                height: 440
                required property var timeline
                property int threads: 0
                property int rightActions: 0
                property int starts: 0
                property alias scrollY: flick.contentY
                property alias coasting: flick.flickingVertically
                function resetScroll() {
                    flick.cancelFlick()
                    flick.contentY = 300
                }
                QuickLongList {
                    id: flick
                    anchors.fill: parent
                    onUserScrollStarted: ++fixture.starts
                    earlyTouchDrag: true
                    listModel: fixture.timeline
                    rowDelegate: Item {}
                    MessageBubble {
                        objectName: "swipeTestBubble"
                        width: flick.width
                        height: implicitHeight
                        y: 410
                        outgoing: false
                        postId: "swipe-root"
                        message: "Long enough text to start the gesture on the message surface.\nOne more line.\nA third line."
                        rightSwipeAction: "select"
                        rightSwipeScope: "test"
                        threadAvailable: true
                        verticalScrollActive: flick.verticalDrag
                        onThreadRequested: ++fixture.threads
                        onRightSwipeRequested: ++fixture.rightActions
                    }
                }
            }
        )QML", QUrl());
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {QStringLiteral("timeline"), QVariant::fromValue(static_cast<QObject*>(&model))}}));
        auto* fixture = qobject_cast<QQuickItem*>(object.get());
        if (!fixture) {
            qWarning() << component.errors();
            return 1;
        }
        fixture->setParentItem(swipeWindow.contentItem());
        QMetaObject::invokeMethod(fixture, "resetScroll");
        swipeWindow.show();
        QCoreApplication::processEvents();
        auto* surface = fixture->findChild<QQuickItem*>(QStringLiteral("messageBubbleSurface"));
        auto* row = fixture->findChild<QQuickItem*>(QStringLiteral("swipeTestBubble"));
        auto* handler = fixture->findChild<QObject*>(QStringLiteral("messageRightSwipe"));
        if (!surface || !row || !handler || surface->width() < 180)
            return 1;
        auto* touch = QTest::createTouchDevice();
        auto sequence = QTest::touchEvent(&swipeWindow, touch, false);
        const auto start = [&] {
            return surface->mapToScene(QPointF(surface->width() / 2, surface->height() / 2)).toPoint();
        };
        const auto press = [&](QPoint pos) {
            sequence.press(0, pos).commit();
            QTest::qWait(20);
        };
        const auto move = [&](QPoint pos) {
            sequence.move(0, pos).commit();
            QTest::qWait(20);
        };
        const auto release = [&](QPoint pos) {
            sequence.release(0, pos).commit();
            QTest::qWait(20);
        };
        const auto swiping = [&] {
            return handler->property("active").toBool()
                || !qFuzzyIsNull(row->property("rightSwipeOffset").toReal());
        };
        const auto reset = [&] {
            QMetaObject::invokeMethod(fixture, "resetScroll");
            QTest::qWait(20);
        };
        // Move upwards first, then drift sideways far past the 72 px
        // commit threshold, then continue vertically without lifting.
        const QPoint origin = start();
        press(origin);
        move(origin + QPoint(0, -2));
        move(origin + QPoint(0, -3));
        if (fixture->property("scrollY").toReal() != 300) {
            qWarning("Message swipe smoke: small tap jitter started scrolling");
            return 1;
        }
        move(origin + QPoint(0, -6));
        if (qAbs(fixture->property("scrollY").toReal() - 306) > 1) {
            qWarning("Message swipe smoke: threshold crossing deferred until the next move");
            return 1;
        }
        move(origin + QPoint(0, -9));
        if (qAbs(fixture->property("scrollY").toReal() - 309) > 1) {
            qWarning("Message swipe smoke: short vertical drag remained in the dead zone");
            return 1;
        }
        move(origin + QPoint(-4, -30));
        move(origin + QPoint(-100, -48));
        if (swiping()) {
            qWarning("Message swipe smoke: scrolling was stolen by a sideways drift");
            return 1;
        }
        // Once grabbed, each delivered move must translate the content
        // immediately, even without waiting for another rendered frame.
        const auto intermediateY = fixture->property("scrollY").toReal();
        for (int dy : {72, 96}) {
            sequence.move(0, origin + QPoint(-106, -dy)).commit();
            const auto travel = fixture->property("scrollY").toReal() - intermediateY;
            if (swiping() || qAbs(travel - (dy - 48)) > 1) {
                qWarning() << "Message swipe smoke: drag lagged behind touch" << dy << travel;
                return 1;
            }
        }
        release(origin + QPoint(-106, -96));
        if (!fixture->property("coasting").toBool()) {
            qWarning("Message swipe smoke: quick release lost vertical momentum");
            return 1;
        }
        if (fixture->property("threads").toInt() || fixture->property("rightActions").toInt())
            return 1;

        if (fixture->property("starts").toInt() != 1) {
            qWarning("Message swipe smoke: expected one scroll start across the handoff");
            return 1;
        }
        reset();
        const QPoint down = start();
        press(down);
        for (int dy : {12, 24, 36}) {
            sequence.move(0, down + QPoint(0, dy)).commit();
            if (qAbs(fixture->property("scrollY").toReal() - (300 - dy)) > 1) {
                qWarning() << "Message swipe smoke: uneven downward drag" << dy;
                return 1;
            }
        }
        release(down + QPoint(0, 36));

        reset();
        const QPoint diagonal = start();
        press(diagonal);
        move(diagonal + QPoint(-48, -36));
        move(diagonal + QPoint(-100, -46));
        if (swiping()) {
            qWarning("Message swipe smoke: diagonal gesture was treated as horizontal");
            return 1;
        }
        release(diagonal + QPoint(-100, -46));
        if (fixture->property("threads").toInt() || fixture->property("rightActions").toInt())
            return 1;

        // A deliberate left swipe must still work after the rejected
        // gestures, and a right swipe must keep its previous action.
        for (const int direction : {-1, 1}) {
            reset();
            const QPoint swipeOrigin = start();
            press(swipeOrigin);
            move(swipeOrigin + QPoint(direction * 40, 2));
            move(swipeOrigin + QPoint(direction * 100, 3));
            if (!swiping() || qAbs(row->property("rightSwipeOffset").toReal()) < 72
                || qAbs(fixture->property("scrollY").toReal() - 300) > 2) {
                qWarning("Message swipe smoke: deliberate horizontal gesture was lost");
                return 1;
            }
            release(swipeOrigin + QPoint(direction * 100, 3));
            if (swiping() || fixture->property("threads").toInt() != 1
                || fixture->property("rightActions").toInt() != (direction > 0 ? 1 : 0)) {
                qWarning("Message swipe smoke: deliberate horizontal gesture did not commit once");
                return 1;
            }
        }

        reset();
        const QPoint shortSwipe = start();
        press(shortSwipe);
        move(shortSwipe + QPoint(-42, 0));
        release(shortSwipe + QPoint(-42, 0));
        if (swiping() || fixture->property("threads").toInt() != 1
            || fixture->property("rightActions").toInt() != 1) {
            qWarning("Message swipe smoke: short swipe committed or failed to reset");
            return 1;
        }
        // A thread-only bubble must not claim a drag in the unsupported
        // right direction, even though the horizontal distance is large.
        reset();
        row->setProperty("rightSwipeAction", QString());
        const QPoint unsupported = start();
        press(unsupported);
        move(unsupported + QPoint(40, 0));
        move(unsupported + QPoint(100, 2));
        if (swiping()) {
            qWarning("Message swipe smoke: unsupported direction acquired the grab");
            return 1;
        }
        release(unsupported + QPoint(100, 2));
        if (fixture->property("threads").toInt() != 1 || fixture->property("rightActions").toInt() != 1)
            return 1;
        swipeWindow.hide();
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
    // Emoji-only posts use the shared desktop Jumbo policy; secondary
    // rich text, mixed prose, literal code and draft previews do not.
    const auto fire = QString::fromUtf8("\xF0\x9F\x94\xA5");
    QFont pointFont = app.font();
    pointFont.setPointSizeF(12);
    const auto projectedEmoji = [&](const QString& message, const QFont& font) {
        return markdown.project(message, {}, font, QColor(Qt::white), QColor(Qt::cyan));
    };
    const auto emojiFormat = [&](const QString& source) {
        QTextDocument document;
        document.setHtml(source);
        for (auto block = document.begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                if (it.fragment().charFormat().isImageFormat())
                    return it.fragment().charFormat().toImageFormat();
            }
        }
        return QTextImageFormat{};
    };
    const auto jumbo = projectedEmoji(fire, pointFont);
    const auto jumboShortcode = projectedEmoji(QStringLiteral(":fire:"), pointFont);
    const auto mixed = projectedEmoji(QStringLiteral("A ") + fire, pointFont);
    const auto code = projectedEmoji(QLatin1Char('`') + fire + QLatin1Char('`'), pointFont);
    QFont pixelFont = pointFont;
    pixelFont.setPixelSize(16);
    const auto pixelJumbo = projectedEmoji(fire, pixelFont);
    const auto jumboImage = emojiFormat(jumbo.value("html").toString());
    const auto inlineImage = emojiFormat(mixed.value("html").toString());
    const auto compact = [&](const QString& source) {
        const auto image = emojiFormat(source);
        return image.name() == jumboImage.name() && image.height() > 0
            && image.height() < jumboImage.height() && image.width() == image.height();
    };
    const QImage raster(QUrl(jumboImage.name()).toLocalFile());
    if (jumboImage.height() != 4 * QFontInfo(pointFont).pixelSize()
        || jumboImage.width() != jumboImage.height()
        || emojiFormat(jumboShortcode.value("html").toString()).name() != jumboImage.name()
        || emojiFormat(jumboShortcode.value("html").toString()).height() != jumboImage.height()
        || raster.size() != QSize(128, 128)
        || !compact(mixed.value("html").toString())
        || !compact(code.value("html").toString())
        || !compact(markdown.render(fire, pointFont, QColor(Qt::white), QColor(Qt::cyan)))
        || !compact(markdown.projectDraft(fire, {}, pointFont, QColor(Qt::white), QColor(Qt::cyan))
            .value("html").toString())
        || emojiFormat(pixelJumbo.value("html").toString()).height() != 64
        || inlineImage.height() > 2 * QFontInfo(pointFont).pixelSize()) {
        qWarning("Emoji smoke: explicit jumbo/inline image dimensions, cached glyph or font units");
        return 1;
    }
    const QString channelLabel = markdown.displayLabel(fire + QStringLiteral(" Channel & A"), pixelFont);
    if (!channelLabel.contains(QStringLiteral("<img"))
        || !channelLabel.contains(QStringLiteral("width=\"21\""))
        || !channelLabel.contains(QStringLiteral("Channel &amp; A"))
        || markdown.displayLabel(QStringLiteral("<b>Channel</b>"), pixelFont)
            != QStringLiteral("&lt;b&gt;Channel&lt;/b&gt;")) {
        qWarning("Emoji smoke: sidebar label dimensions or escaping");
        return 1;
    }
    // Same shortcode on two servers must resolve to their own image. The
    // first projection requests an unknown emoji; a later projection uses the
    // newly registered image, never an arbitrary Markdown image URL.
    {
        QTemporaryDir emojiFiles;
        if (!emojiFiles.isValid()) return 1;
        // Real server cache convention, including images that never need
        // downscaling and a cache path that needs URL escaping.
        const QString a = emojiFiles.filePath(QStringLiteral("a & b.gif"));
        const QString b = emojiFiles.filePath(QStringLiteral("b.gif"));
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::red);
        if (!image.save(a, "PNG")) return 1;
        image.fill(Qt::blue);
        if (!image.save(b, "PNG")) return 1;
        Mattermost::EmojiRegistry first, second;
        const QString name = QStringLiteral("smoke_custom");
        bool requested = false;
        QObject::connect(&first, &Mattermost::EmojiRegistry::customEmojiRequested,
            &first, [&](const QString& requestedName) { requested |= requestedName == name; });
        const auto project = [&](Mattermost::EmojiRegistry& registry, const QString& text) {
            return markdown.project(text, {}, pointFont, QColor(Qt::white), QColor(Qt::cyan),
                {}, {}, &registry).value("html").toString();
        };
        const QString shortcode = QStringLiteral(":smoke_custom:");
        if (!project(first, shortcode).contains(shortcode) || !requested) return 1;
        first.addCustomEmoji(name, a);
        second.addCustomEmoji(name, b);
        const auto originalUrl = QUrl::fromLocalFile(a).toString(QUrl::FullyEncoded);
        const auto aUrl = QUrl::fromLocalFile(Mattermost::EmojiRaster::smoothedPath(a, QSize(8, 8), true))
            .toString(QUrl::FullyEncoded);
        const auto bUrl = QUrl::fromLocalFile(Mattermost::EmojiRaster::smoothedPath(b, QSize(8, 8), true))
            .toString(QUrl::FullyEncoded);
        const auto firstHtml = project(first, shortcode + QStringLiteral(" `") + shortcode
            + QStringLiteral("` ![Untrusted](") + originalUrl + QLatin1Char(')'));
        const auto secondHtml = project(second, shortcode);
        if (aUrl.isEmpty() || bUrl.isEmpty()
            || firstHtml.count(QStringLiteral("<img")) != 1 || !firstHtml.contains(aUrl)
            || !firstHtml.contains(shortcode) || !firstHtml.contains(QStringLiteral("Untrusted"))
            || firstHtml.contains(originalUrl)
            || secondHtml.count(QStringLiteral("<img")) != 1 || !secondHtml.contains(bUrl)
            || secondHtml.contains(aUrl)) {
            qWarning("Custom emoji smoke: account scope or Markdown image authorization");
            return 1;
        }
        // A packaged image-backed emoji also uses the same shared parser.
        if (!project(first, QStringLiteral(":mattermost:")).contains(QStringLiteral("<img"))) {
            qWarning("Custom emoji smoke: missing packaged image-backed emoji");
            return 1;
        }
        const QString missing = QStringLiteral("smoke_missing");
        first.addCustomEmoji(missing, emojiFiles.filePath(QStringLiteral("missing.gif")));
        if (!project(first, QStringLiteral(":smoke_missing:")).contains(QStringLiteral(":smoke_missing:"))
            || project(first, QStringLiteral(":smoke_missing:")).contains(QStringLiteral("<img"))) {
            qWarning("Custom emoji smoke: missing image did not preserve shortcode");
            return 1;
        }
        const auto split = markdown.project(shortcode + QStringLiteral("\n![File](/api/v4/files/a)"),
            QVariantList{QVariantMap{{"id", "a"}}}, pointFont, QColor(Qt::white), QColor(Qt::cyan),
            {}, {}, &first).value("parts").toList();
        if (split.size() < 2 || !split.first().toMap().value("html").toString().contains(aUrl)
            || split.last().toMap().value("mediaIndex").toInt() != 0)
            return 1;
    }
    const auto tagHtml = markdown.render(QStringLiteral("#testing `#code`"),
        app.font(), QColor(Qt::white), QColor(Qt::cyan));
    if (!tagHtml.contains(QStringLiteral("mattermost-hashtag:/testing"))
        || tagHtml.contains(QStringLiteral("mattermost-hashtag:/code")))
        return 1;
    const auto mentionsHtml = markdown.render(
        QStringLiteral("@login.name. @DEV @here @all @channel `@inline` [@explicit](https://example.org) mail@example.org\n\n```\n@fenced\n```"),
        app.font(), QColor(Qt::white), QColor(Qt::cyan),
        {{QStringLiteral("dev"), QStringLiteral("group-id")}});
    rendered.setHtml(mentionsHtml);
    const auto special = rendered.find(QStringLiteral("@here")).charFormat();
    if (!mentionsHtml.contains(QStringLiteral("mattermost-user:///login.name"))
        || !mentionsHtml.contains(QStringLiteral("mattermost-group:///group-id"))
        || mentionsHtml.contains(QStringLiteral("mattermost-user:///login.name."))
        || mentionsHtml.contains(QStringLiteral("mattermost-user:///inline"))
        || mentionsHtml.contains(QStringLiteral("mattermost-user:///fenced"))
        || mentionsHtml.contains(QStringLiteral("mattermost-user:///explicit"))
        || mentionsHtml.contains(QStringLiteral("mattermost-user:///example.org"))
        || mentionsHtml.contains(QStringLiteral("mattermost-user:///here"))
        || special.isAnchor() || special.background().style() == Qt::NoBrush
        || markdown.openLink(QStringLiteral("mattermost-user:///login.name"))) {
        qWarning("Mention smoke: shared recognition, special highlight or safe link dispatch failed");
        return 1;
    }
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
    const auto externalProjection = markdown.project(QStringLiteral(
        "Before\n![Remote](https://image.example.test/picture.png)\nAfter\n"
        "`![Literal](https://image.example.test/code.png)`\n![Local](file:///private.png)"),
        {}, app.font(), QColor(Qt::white), QColor(Qt::cyan));
    int externalCount = 0;
    for (const auto& value : externalProjection.value("parts").toList()) {
        const auto part = value.toMap();
        if (part.contains(QStringLiteral("externalUrl"))) {
            if (part.value("externalUrl").toString() != QStringLiteral("https://image.example.test/picture.png")
                || part.value("mediaIndex").toInt() != -1 || part.value("label").toString() != QStringLiteral("Remote"))
                return 1;
            ++externalCount;
        } else if (part.value("html").toString().contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
            return 1;
        }
    }
    if (externalCount != 1 || !externalProjection.value("remaining").toList().isEmpty())
        return 1;
    const auto quoteProjection = markdown.project(QStringLiteral(
        "Before\n\n> [Quoted link][target]\n>\n> > Nested\n>\n"
        "> ![Inline](/api/v4/files/a)\n>\n> After image\n\n"
        "| Left | Right |\n| --- | --- |\n| A | B |\n\n"
        "> Another quote\n\n[target]: https://example.invalid/target"),
        media, app.font(), QColor(Qt::white), QColor(Qt::cyan));
    const auto quoteRanges = quoteProjection.value("parts").toList();
    if (quoteRanges.size() != 4) {
        qWarning() << "Markdown quote smoke: unexpected top-level range count" << quoteRanges.size();
        return 1;
    }
    const auto quoted = quoteRanges.at(1).toMap().value("quoteParts").toList();
    if (quoted.size() != 3
        || !quoted.first().toMap().value("html").toString().contains(
            QStringLiteral("href=\"https://example.invalid/target\""))
        || !quoted.first().toMap().value("html").toString().contains(QStringLiteral("margin-left:12px"))
        || quoted.at(1).toMap().value("mediaIndex", -1).toInt() != 0
        || !quoted.last().toMap().value("html").toString().contains(QStringLiteral("After image"))
        || quoteRanges.at(2).toMap().value("html").toString().count(QStringLiteral("<table")) != 1
        || quoteRanges.last().toMap().value("quoteParts").toList().size() != 1
        || quoteProjection.value("remaining").toList() != QVariantList{1, 2, 3}) {
        qWarning("Markdown quote smoke: link, nested indent, image or table ownership failed");
        return 1;
    }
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
    const auto waitFor = [](const std::function<bool()>& predicate, int timeout = 1500) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && timer.elapsed() < timeout) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(1);
        }
        return predicate();
    };
    // Exercise real automatic-preview HTTP traffic independently of the
    // platform's active-window state (offscreen CI has no Android activity).
    {
        Mattermost::Test::PreviewHttpServer previewServer;
        if (!previewServer.isListening()) return 1;
        previewServer.holdPath = QStringLiteral("/api/v4/files/preview-c/preview");
        const auto& paths = previewServer.requests;
        Mattermost::Backend backend;
        backend.networkSession().setHost(previewServer.host());
        Mattermost::AttachmentService service;
        service.setBackend(&backend);
        Mattermost::MobileAttachmentImage image;
        image.setPreviewLoadingEnabled(false);
        image.setService(&service);
        image.setFileId(QStringLiteral("preview-a"));
        QCoreApplication::processEvents();
        if (image.loading() || image.ready() || !paths.isEmpty()) {
            qWarning("Background image started a preview transfer");
            return 1;
        }
        image.setPreviewLoadingEnabled(true);
        if (!waitFor([&] { return image.ready(); }, 5000)
            || paths != QStringList{QStringLiteral("/api/v4/files/preview-a/preview")}) {
            qWarning("Foreground image did not resume the deferred preview");
            return 1;
        }
        image.setPreviewLoadingEnabled(false);
        image.setFileId(QStringLiteral("preview-b"));
        QCoreApplication::processEvents();
        if (image.loading() || image.ready() || paths.size() != 1) {
            qWarning("Parked image requested a newly arrived attachment");
            return 1;
        }
        image.setPreviewLoadingEnabled(true);
        if (!waitFor([&] { return image.ready(); }, 5000)
            || paths.size() != 2 || paths.last() != QStringLiteral("/api/v4/files/preview-b/preview")) {
            qWarning("Resumed image loaded the wrong file or made duplicate requests");
            return 1;
        }

        image.setFileId(QStringLiteral("preview-c"));
        if (!waitFor([&] { return !previewServer.held.isNull(); }, 5000)) return 1;
        image.setPreviewLoadingEnabled(false);
        previewServer.failHeld();
        if (!waitFor([&] { return !image.loading(); }, 5000) || paths.size() != 3) {
            qWarning("Hidden image started a thumbnail fallback");
            return 1;
        }
        image.setPreviewLoadingEnabled(true);
        if (!waitFor([&] { return image.ready(); }, 5000) || paths.size() != 4
            || paths.last() != QStringLiteral("/api/v4/files/preview-c/thumbnail")) {
            qWarning("Restored image did not resume the deferred thumbnail stage");
            return 1;
        }
    }
    // Real Flickable integration: a geometry transaction must neither
    // reset the native flick nor displace the visible anchor.
    {
        FlickFixture model;
        QQmlComponent component(&engine);
        component.setData(R"QML(
import QtQuick
import MatterLeast.Mobile
QuickLongList {
    required property var fixture
    listModel: fixture
    rowDelegate: Item {}
    function startFlick() { flick(0, 1800) }
}
)QML", QUrl());
        std::unique_ptr<QObject> item(component.createWithInitialProperties({
            {QStringLiteral("width"), 300}, {QStringLiteral("height"), 400},
            {QStringLiteral("fixture"), QVariant::fromValue(static_cast<QObject*>(&model))}}));
        auto* viewport = qobject_cast<QQuickItem*>(item.get());
        if (!viewport) {
            qWarning() << "Long list flick smoke: missing viewport" << component.errorString();
            return 1;
        }
        viewport->setParentItem(mainWindow->contentItem());
        const int start = 500 * 82;
        viewport->setProperty("contentY", start);
        const auto physicalOffset = [&] { return viewport->property("contentY").toReal(); };
        const auto logicalOffset = [&] { return viewport->property("logicalOffset").toReal(); };
        if (!QMetaObject::invokeMethod(viewport, "startFlick") || !waitFor([&] {
                return viewport->property("flicking").toBool() && physicalOffset() < start - 10;
            })) {
            qWarning("Long list flick smoke: native flick did not start");
            return 1;
        }
        const auto before = physicalOffset();
        const auto beforeLogical = logicalOffset();
        const auto beforeModel = model.viewportOffset();
        if (qAbs(beforeModel - beforeLogical) > 0.5) {
            qWarning() << "Long list flick smoke: viewport/model out of sync"
                       << before << beforeLogical << beforeModel;
            return 1;
        }
        model.prepend();
        if (!viewport->property("flicking").toBool()
            || qAbs(physicalOffset() - before) > 0.01
            || qAbs(logicalOffset() - beforeLogical - 82) > 1) {
            qWarning() << "Long list flick smoke: prepend interrupted motion or displaced anchor"
                       << "before physical/logical/model" << before << beforeLogical << beforeModel
                       << "after" << physicalOffset() << logicalOffset() << model.viewportOffset()
                       << "shift" << viewport->property("coordinateShift")
                       << "moving" << viewport->property("moving")
                       << "flicking" << viewport->property("flicking");
            return 1;
        }
        // A frame of native travel can precede the 16 ms model sample.
        // Reproduce that gap synchronously, independent of CI refresh rate.
        const auto live = logicalOffset();
        model.setViewport(live + 29, 400, 300);
        model.prepend();
        if (!viewport->property("flicking").toBool()
            || qAbs(physicalOffset() - before) > 0.01
            || qAbs(logicalOffset() - live - 82) > 0.01) {
            qWarning() << "Geometry update rewound unsampled native travel"
                       << live << logicalOffset() << model.viewportOffset();
            return 1;
        }
        if (!waitFor([&] { return physicalOffset() < before - 10; })) {
            qWarning("Long list flick smoke: native motion did not continue after prepend");
            return 1;
        }
        model.jump(1000);
        if (viewport->property("flicking").toBool()
            || qAbs(logicalOffset() - 1000) > 0.01
            || qAbs(viewport->property("coordinateShift").toReal()) > 0.01) {
            qWarning("Long list flick smoke: explicit navigation did not reset motion");
            return 1;
        }
        // Continuous model activity must not starve the stationary read sample.
        QSignalSpy settled(viewport, SIGNAL(viewportSettled()));
        viewport->setProperty("observeViewport", true);
        if (!waitFor([&] {
                emit model.edgeChanged();
                return !settled.isEmpty();
            })) {
            qWarning("Long list smoke: model updates starved viewport observation");
            return 1;
        }
        settled.clear();
        emit model.edgeChanged();
        viewport->setProperty("viewportActive", false);
        QTest::qWait(200);
        if (!settled.isEmpty()) {
            qWarning("Long list smoke: parked viewport emitted a pending sample");
            return 1;
        }
        viewport->setProperty("viewportActive", true);
        if (!waitFor([&] { return !settled.isEmpty(); })) {
            qWarning("Long list smoke: reactivated viewport was not sampled");
            return 1;
        }
    }
    // Exercise the production VideoOutput and its actual sink, independent
    // of the host smoke runner's software/offscreen rendering backend.
    {
        QQmlComponent component(&engine);
        component.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("MobileCallVideo"));
        std::unique_ptr<QObject> item(component.createWithInitialProperties({
            {QStringLiteral("width"), 100}, {QStringLiteral("height"), 100}}));
        auto* video = qobject_cast<QQuickItem*>(item.get());
        auto* source = video ? video->findChild<Mattermost::MobileVideoFrameSource*>() : nullptr;
        if (!source || !source->sink()) {
            qWarning() << "Call VideoOutput smoke: missing sink" << component.errorString();
            return 1;
        }
        video->setParentItem(mainWindow->contentItem());
        int readinessChanges = 0;
        QObject::connect(source, &Mattermost::MobileVideoFrameSource::readyChanged,
                         source, [&] { ++readinessChanges; });
        for (const QColor color : {QColor(Qt::red), QColor(Qt::green), QColor(Qt::blue)}) {
            QImage image(80, 40, QImage::Format_RGB32);
            image.fill(color);
            if (!video->setProperty("frame", QVariant::fromValue(image))
                || !waitFor([&] {
                    const QVideoFrame frame = source->sink()->videoFrame();
                    const auto rect = video->property("contentRect").toRectF();
                    return frame.isValid() && frame.size() == image.size()
                        && frame.toImage().pixelColor(40, 20) == color
                        && rect == QRectF(0, 25, 100, 50);
                }) || !video->property("ready").toBool() || readinessChanges != 1) {
                qWarning("Call VideoOutput smoke: frame replacement or aspect fit failed");
                return 1;
            }
        }
        if (!video->setProperty("frame", QVariant::fromValue(QImage()))
            || !waitFor([&] { return !source->sink()->videoFrame().isValid(); })
            || video->property("ready").toBool() || readinessChanges != 2)
            return 1;
    }
    // Check real call button geometry rather than preferred layout sizes.
    {
        QQmlComponent component(&engine);
        component.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("CallControls"));
        const auto state = [](bool incoming) {
            return QVariantMap{{"incoming", incoming}, {"active", !incoming},
                {"pending", false}, {"connected", !incoming}, {"muted", false}, {"finished", false},
                {"cameraEnabled", false}, {"cameraAvailable", false}, {"cameraBusy", false}};
        };
        std::unique_ptr<QObject> item(component.createWithInitialProperties({
            {QStringLiteral("calls"), state(false)}, {QStringLiteral("width"), 360}}));
        auto* row = qobject_cast<QQuickItem*>(item.get());
        if (!row) {
            qWarning() << component.errorString();
            return 1;
        }
        row->setParentItem(mainWindow->contentItem());
        for (const bool incoming : {false, true}) {
            row->setProperty("calls", state(incoming));
            const QStringList names = incoming
                ? QStringList{"acceptCallControl", "endCallControl"}
                : QStringList{"muteCallControl", "cameraCallControl", "audioRouteCallControl", "endCallControl"};
            for (const int width : {320, 360, 480, 720}) {
                row->setWidth(width);
                if (!waitFor([&] {
                    const qreal slot = qreal(width) / names.size();
                    const qreal diameter = qMin(62.0, slot - 12);
                    for (int i = 0; i < names.size(); ++i) {
                        auto* button = row->findChild<QQuickItem*>(names.at(i));
                        if (!button || !button->isVisible()
                            || qAbs(button->width() - diameter) > 0.5
                            || qAbs(button->height() - diameter) > 0.5)
                            return false;
                        const auto center = button->mapToItem(row, QPointF(diameter / 2, diameter / 2));
                        auto* bg = button->property("background").value<QQuickItem*>();
                        if (!bg || qAbs(bg->width() - diameter) > 0.5
                            || qAbs(bg->height() - diameter) > 0.5
                            || qAbs(center.x() - (i + 0.5) * slot) > 0.5)
                            return false;
                    }
                    return true;
                })) {
                    qWarning() << "Call control geometry smoke failed" << incoming << width;
                    return 1;
                }
            }
        }
        auto finished = state(false);
        finished.insert(QStringLiteral("finished"), true);
        finished.insert(QStringLiteral("connected"), false);
        row->setProperty("calls", finished);
        if (!waitFor([&] {
            auto* end = row->findChild<QQuickItem*>(QStringLiteral("endCallControl"));
            auto* mute = row->findChild<QQuickItem*>(QStringLiteral("muteCallControl"));
            auto* camera = row->findChild<QQuickItem*>(QStringLiteral("cameraCallControl"));
            auto* output = row->findChild<QQuickItem*>(QStringLiteral("audioRouteCallControl"));
            return end && mute && camera && output && end->isVisible()
                && !mute->isVisible() && !camera->isVisible() && !output->isVisible()
                && qAbs(end->mapToItem(row, QPointF(end->width()/2, end->height()/2)).x()
                        - row->width()/2) < 0.5;
        })) {
            qWarning("Finished call controls smoke failed");
            return 1;
        }
    }
    // Use the real Main/CallPopup binding with an empty, synthetic call
    // model. No Android services, microphone or network are needed.
    {
        QQmlComponent component(&engine);
        component.setData(R"QML(
import QtQml.Models
ListModel {
    property bool available: true
    property bool active: false
    property bool incoming: false
    property bool pending: false
    property bool connected: false
    property bool finished: false
    property bool declined: false
    property bool retrying: false
    property bool muted: false
    property bool cameraEnabled: false
    property bool cameraAvailable: false
    property bool cameraBusy: false
    property string title: "Call"
    property string status: ""
    property string error: ""
    property string accountId: ""
    property string channelId: ""
    property string featuredSessionId: ""
    property bool presenting: false
    signal changed()
    signal showRequested()
    function elapsedSeconds() { return 0 }
    function setPresentationVisible(value) { presenting = value }
}
)QML", QUrl());
        std::unique_ptr<QObject> model(component.create());
        auto* popup = window->findChild<QObject*>(QStringLiteral("callPopup"));
        const auto previousCalls = window->property("mobileCalls");
        if (!model || !popup || !window->setProperty("mobileCalls", QVariant::fromValue(model.get()))) {
            qWarning() << "Call screen smoke: missing popup or model" << component.errorString();
            return 1;
        }
        auto* conversationMenu = window->findChild<QObject*>(QStringLiteral("conversationActionsMenu"));
        auto* callAction = window->findChild<QObject*>(QStringLiteral("mobileCallAction"));
        if (!conversationMenu || !callAction
            || !conversationMenu->setProperty("state", QVariantMap{{"direct", true}})
            || callAction->property("visible").toBool()
            || !conversationMenu->setProperty("state", QVariantMap{{"group", true}})
            || callAction->property("visible").toBool()) {
            qWarning("Calls smoke: a local provider alone cannot enable server calls");
            return 1;
        }
        conversationMenu->setProperty("state", QVariantMap{});
        const auto awake = [popup] { return popup->property("keepScreenAwake").toBool(); };
        const auto windowAwake = [window] { return window->property("keepCallScreenAwake").toBool(); };
        const auto foreground = [&] {
            return mainWindow->isVisible() && QGuiApplication::applicationState() == Qt::ApplicationActive;
        };
        const auto set = [&](const char* name, bool value) { return model->setProperty(name, value); };
        if (awake() || windowAwake()
            || !set("incoming", true)
            || !QMetaObject::invokeMethod(popup, "open")
            || !waitFor([&] { return popup->property("opened").toBool(); })
            || awake() || windowAwake()
            || !set("incoming", false) || !set("active", true) || !set("connected", true)
            || !waitFor([&] { return awake() && windowAwake() == foreground(); })
            || !QMetaObject::invokeMethod(popup, "close")
            || !waitFor([&] { return !awake() && !windowAwake() && !model->property("presenting").toBool(); })
            || !QMetaObject::invokeMethod(popup, "open")
            || !waitFor([&] { return awake() && windowAwake() == foreground(); })
            || !set("finished", true)
            || !waitFor([&] { return !awake() && !windowAwake(); })
            || !set("finished", false) || !set("active", false)
            || awake() || windowAwake()
            || !QMetaObject::invokeMethod(popup, "close")
            || !waitFor([&] { return !popup->property("visible").toBool(); })) {
            qWarning("Call screen smoke: ringing, foreground call, minimize/restore or completed call policy failed");
            window->setProperty("mobileCalls", previousCalls);
            return 1;
        }
        window->setProperty("mobileCalls", previousCalls);
    }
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
    controller.activateNotification(previousNotice);
    // An invalid or stale native target must not change the active view.
    const auto originalView = runtime.accounts().activeViewId();
    controller.openNotificationTarget({});
    if (runtime.accounts().activeViewId() != originalView
        || controller.notification().value("token").toString() != currentNotice) return 1;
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
    auto* tokenMode = window->findChild<QQuickItem*>(QStringLiteral("loginPersonalAccessTokenCheck"));
    auto* secret = window->findChild<QQuickItem*>(QStringLiteral("loginSecretField"));
    auto* signIn = window->findChild<QQuickItem*>(QStringLiteral("loginSignInButton"));
    auto* cancelSso = window->findChild<QQuickItem*>(QStringLiteral("loginCancelSso"));
    if (!server || !user || !tokenMode || !secret || !signIn || !cancelSso || cancelSso->isVisible())
        return 1;
    // A cold return cannot start a login or mutate the current account.
    const QUrl unsolicited(QStringLiteral("mattermost://chat.example.invalid/login/desktop?client_token=a&server_token=b"));
    if (!QMetaObject::invokeMethod(&controller, "handleSsoReturn", Q_ARG(QUrl, unsolicited))) return 1;
    QCoreApplication::processEvents();
    if (controller.ssoPending() || controller.busy() || controller.hasAccounts()) return 1;
    // Changing modes must discard the previous credential, including a
    // temporarily revealed secret. Submit through the real QML button.
    secret->setProperty("text", QStringLiteral("not-a-real-password"));
    secret->setProperty("passwordVisible", true);
    tokenMode->setProperty("checked", true);
    if (!secret->property("text").toString().isEmpty()
        || secret->property("passwordVisible").toBool() || secret->property("canUndo").toBool()
        || !secret->property("personalAccessToken").toBool())
        return 1;
    {
        Mattermost::SessionTokenStore::useInMemoryBackendForTests();
        Mattermost::Test::FakeMattermostServer loginServer("user-a");
        loginServer.rejectIdentity = true;
        if (!loginServer.listen(QHostAddress::LocalHost))
            return 1;
        server->setProperty("text", loginServer.origin());
        user->setProperty("text", QStringLiteral("smoke-user"));
        secret->setProperty("text", QStringLiteral("not-a-real-token"));
        if (!signIn->isEnabled() || !QMetaObject::invokeMethod(signIn, "clicked")
            || !waitFor([&] { return loginServer.identityRequests == 1 && !controller.busy(); })
            || !loginServer.identityCookies.value(0).contains("MMAUTHTOKEN=not-a-real-token")
            || !controller.hasAccounts() || controller.status().isEmpty()
            || !controller.statusDetails().contains(QStringLiteral("401"))
            || !window->property("loginVisible").toBool() || runtime.accounts().layout().accounts.size() != 1
            || secret->property("text").toString() != QStringLiteral("not-a-real-token")
            || runtime.accounts().layout().toJson().contains("not-a-real-token")) {
            qWarning("Personal access token login smoke failed");
            return 1;
        }
        const auto id = runtime.accounts().layout().accounts.first().id;
        user->setProperty("text", QStringLiteral("retry-user"));
        if (!secret->property("text").toString().isEmpty())
            return 1;
        secret->setProperty("text", QStringLiteral("not-a-real-token"));
        if (!controller.requiresLogin(id) || !QMetaObject::invokeMethod(signIn, "clicked")
            || !waitFor([&] { return loginServer.identityRequests == 2 && !controller.busy(); })
            || runtime.accounts().layout().accounts.size() != 1
            || runtime.accounts().layout().accounts.first().id != id
            || runtime.accounts().layout().accounts.first().loginName != QStringLiteral("retry-user")
            || runtime.accounts().account(id)->backend()) {
            qWarning("Retry must update the submitted account without binding a session");
            return 1;
        }

        // A settings login must switch exclusive profiles like the main form.
        loginServer.rejectIdentity = false;
        Mattermost::Test::FakeMattermostServer secondServer("user-b");
        Mattermost::AccountManager profiles;
        Mattermost::MobileController editor(profiles);
        editor.login(loginServer.origin(), "user-a", "token-a", true, {}, {}, false);
        if (!secondServer.listen(QHostAddress::LocalHost)
            || !waitFor([&] { return profiles.activeBackend() && !editor.busy(); })) return 1;
        auto* first = profiles.account(editor.accountId());
        auto* second = profiles.createAccount();
        if (!first || !second || !second->saveConfiguration(secondServer.origin(), "user-b", "B", {})
            || editor.beginServerEdit(second->id()).isEmpty() || !first->backend()) return 1;
        editor.saveServerEdit("B", secondServer.origin(), "user-b", "token-b", true, {});
        if (!waitFor([&] { return !editor.serverEditBusy() && !first->backend() && second->backend(); })
            || editor.accountId() != second->id() || profiles.activeBackend() != second->backend()) {
            qWarning("Settings sign-in must retire the outgoing profile and activate the edited account");
            return 1;
        }
    }
    // Close without clearing the failed token or changing modes first.
    window->setProperty("showLogin", false);
    {
        auto& manager = runtime.accounts();
        const auto id = manager.layout().accounts.first().id;
        auto* editor = window->findChild<QObject*>(QStringLiteral("serverSettings"));
        auto* confirm = window->findChild<QObject*>(QStringLiteral("confirmAccountRemoval"));
        if (!editor || !confirm || !window->findChild<QQuickItem*>(QStringLiteral("serversPage"))
            || !QMetaObject::invokeMethod(editor, "edit", Q_ARG(QVariant, QVariant(id)))
            || !waitFor([&] { return editor->property("opened").toBool(); }))
            return 1;
        auto* remove = editor->findChild<QQuickItem*>(QStringLiteral("serverEditRemove"));
        auto* endpoint = editor->findChild<QQuickItem*>(QStringLiteral("serverEditUrl"));
        auto* retry = editor->findChild<QQuickItem*>(QStringLiteral("serverEditSecret"));
        if (!remove || !remove->isVisible() || !endpoint || !retry
            || !retry->property("text").toString().isEmpty()
            || retry->property("passwordVisible").toBool() || editor->property("error").toString().isEmpty()
            || !editor->property("errorDetails").toString().contains(QStringLiteral("401"))
            || !retry->setProperty("text", QStringLiteral("temporary-secret"))
            || !retry->setProperty("passwordVisible", true)
            || !QMetaObject::invokeMethod(retry, "clear")
            || !endpoint->setProperty("text", QStringLiteral("https://other.invalid/"))
            || !retry->property("text").toString().isEmpty() || retry->property("canUndo").toBool()
            || !QMetaObject::invokeMethod(remove, "clicked")
            || !waitFor([&] { return confirm->property("opened").toBool(); })
            || !manager.account(id) || !QMetaObject::invokeMethod(confirm, "accept")
            || !waitFor([&] { return !editor->property("visible").toBool() && !controller.hasAccounts(); })) {
            qWarning("Servers must restore only diagnostics, discard secrets and confirm removal");
            return 1;
        }

        // Save without authentication and simulate a catalog reload with no
        // in-process credentials, then restore the original first-run fixture.
        auto* form = loader->property("item").value<QObject*>();
        if (!form) return 1;
        server = form->findChild<QQuickItem*>(QStringLiteral("loginServerField"));
        user = form->findChild<QQuickItem*>(QStringLiteral("loginUserField"));
        auto* alias = form->findChild<QQuickItem*>(QStringLiteral("loginAlias"));
        auto* save = form->findChild<QQuickItem*>(QStringLiteral("loginSave"));
        if (!server || !user || !alias || !save
            || !server->setProperty("text", QStringLiteral("https://server.invalid/"))
            || !user->setProperty("text", QStringLiteral("user-a"))
            || !alias->setProperty("text", QStringLiteral("Server A"))
            || !save->isEnabled() || !QMetaObject::invokeMethod(save, "clicked")
            || manager.layout().accounts.size() != 1 || window->property("loginVisible").toBool())
            return 1;
        const auto saved = manager.layout().accounts.first();
        const auto catalog = manager.layout().toJson();
        if (!saved.isConfigured() || saved.hasConnectionIdentity()
            || saved.name != QStringLiteral("Server A") || manager.account(saved.id)->loginInProgress()
            || !manager.removeAccount(saved.id) || !manager.load(catalog))
            return 1;
        controller.restoreWorkspaceSelection();
        if (!controller.accountId().isEmpty() || !controller.requiresLogin(saved.id)
            || controller.beginLogin(saved.id).contains(QStringLiteral("secret"))
            || !manager.removeAccount(saved.id))
            return 1;
        form = loader->property("item").value<QObject*>();
        if (!form) return 1;
        server = form->findChild<QQuickItem*>(QStringLiteral("loginServerField"));
        user = form->findChild<QQuickItem*>(QStringLiteral("loginUserField"));
        if (!server || !user) return 1;
    }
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
            {QStringLiteral("media"), media},
            {QStringLiteral("attachments"), QVariantList{
                QVariantMap{{"id", "voice-smoke"}, {"name", "voice-12345678-1234-1234-1234-123456789abc.m4a"}, {"audio", true}},
                QVariantMap{{"id", "file-smoke"}, {"name", "document.pdf"}, {"audio", false}}}}
        }));
        auto* bubble = qobject_cast<QQuickItem*>(smokeBubble.get());
        auto* quickWindow = qobject_cast<QQuickWindow*>(window);
        if (!bubble || !quickWindow) {
            app.exit(1);
            return;
        }
        bubble->setParentItem(quickWindow->contentItem());
        QTimer::singleShot(250, &app, [&, windowGuard = QPointer<QQuickWindow>(quickWindow)] {
            if (!windowGuard) {
                app.exit(1);
                return;
            }
            // Use a synthetic catalog without saved secrets, with the second
            // profile active. The inactive first account has a verified identity
            // for the offline server editor regression.
            Mattermost::WorkspaceLayout layout;
            layout.accounts = {{QStringLiteral("a"), QStringLiteral("Server A"),
                                QStringLiteral("http://127.0.0.1:1/"),
                                QStringLiteral("smoke-account-a"), QStringLiteral("smoke-login")},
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
            // A smiley in the full grid must use the same bounded raster as
            // ranked reactions, even with no server session.
            {
                QQmlComponent component(&engine);
                component.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("MobileEmojiPicker"));
                std::unique_ptr<QObject> picker(component.createWithInitialProperties({
                    {"width", 320}, {"height", 440},
                    {"controller", QVariant::fromValue(static_cast<QObject*>(&controller))}
                }));
                auto* item = qobject_cast<QQuickItem*>(picker.get());
                if (!item || !windowGuard) {
                    qWarning() << "Emoji picker smoke:" << component.errors();
                    app.exit(1);
                    return;
                }
                item->setParentItem(windowGuard->contentItem());
                item->setProperty("active", true);
                auto* grid = item->findChild<QQuickItem*>("emojiPickerGrid");
                if (!grid || !waitFor([&] {
                    auto* cell = grid->property("currentItem").value<QQuickItem*>();
                    auto* glyph = cell ? cell->property("contentItem").value<QQuickItem*>() : nullptr;
                    return glyph && cell->width() >= 38 && cell->height() >= 38
                        && grid->width() >= 8 * cell->width() && grid->height() >= 7 * cell->height()
                        && glyph->implicitHeight() >= 36
                        && glyph->property("imageSource").toString().startsWith("image://reaction-glyphs/")
                        && glyph->implicitHeight() <= cell->height() && glyph->implicitWidth() <= cell->width();
                })) {
                    qWarning("Emoji picker smoke: first cell must use a bounded Unicode raster");
                    app.exit(1);
                    return;
                }
            }
            // Exercise the actual QML dependency on the active registry:
            // the existing delegate must update without being recreated or
            // changing its message when the asynchronous image arrives.
            {
                QTemporaryDir emojiDir;
                const QString path = emojiDir.filePath(QStringLiteral("late.gif"));
                QImage image(32, 32, QImage::Format_ARGB32);
                image.fill(Qt::green);
                auto* owner = runtime.accounts().account(QStringLiteral("b"));
                QQmlComponent emojiComponent(&engine);
                emojiComponent.loadFromModule(QStringLiteral("MatterLeast.Mobile"),
                                               QStringLiteral("MessageBubble"));
                const QString shortcode = QStringLiteral(":smoke_late_image:");
                std::unique_ptr<QObject> emojiBubble(emojiComponent.createWithInitialProperties({
                    {"width", 320}, {"outgoing", false}, {"message", shortcode},
                    {"emojiController", QVariant::fromValue(static_cast<QObject*>(&controller))}
                }));
                const auto html = [&]() {
                    const auto value = emojiBubble->property("markdownProjection");
                    return (value.canConvert<QJSValue>()
                        ? value.value<QJSValue>().toVariant().toMap() : value.toMap())
                        .value("html").toString();
                };
                if (!emojiDir.isValid() || !image.save(path, "PNG") || !owner || !emojiBubble
                    || !html().contains(shortcode)) {
                    qWarning("Custom emoji smoke: initial QML projection");
                    app.exit(1);
                    return;
                }
                auto* item = qobject_cast<QQuickItem*>(emojiBubble.get());
                if (!item) {
                    app.exit(1);
                    return;
                }
                if (!windowGuard) {
                    app.exit(1);
                    return;
                }
                item->setParentItem(windowGuard->contentItem());
                item->setZ(100);
                owner->emojiRegistry().addCustomEmoji(QStringLiteral("smoke_late_image"), path);
                if (!waitFor([&] {
                    return html().contains(QStringLiteral("<img")) && html().contains(QStringLiteral(".png"));
                })) {
                    qWarning("Custom emoji smoke: QML did not refresh after registry notification");
                    app.exit(1);
                    return;
                }
                // Validate the actual Text.RichText rendering, not merely
                // the HTML string. No green text/background in this item.
                auto* body = item->findChild<QQuickItem*>(QStringLiteral("messageBody"));
                if (!body || !waitFor([&] { return body->width() > 0 && body->height() > 0; })) {
                    app.exit(1);
                    return;
                }
                QSharedPointer<QQuickItemGrabResult> grab;
                bool rendered = false;
                const auto paintedEmoji = [&] {
                    // waitFor evaluates its predicate again after success.
                    if (rendered)
                        return true;
                    if (!grab) {
                        grab = body->grabToImage();
                        return false;
                    }
                    const auto pixels = grab->image();
                    if (pixels.isNull())
                        return false;
                    int green = 0;
                    for (int y = 0; y < pixels.height(); ++y)
                        for (int x = 0; x < pixels.width(); ++x) {
                            const auto color = pixels.pixelColor(x, y);
                            if (color.green() > 180 && color.red() < 60 && color.blue() < 60 && color.alpha() > 200)
                                ++green;
                        }
                    grab.clear();
                    rendered = green >= 16;
                    return rendered;
                };
                if (!waitFor(paintedEmoji)) {
                    qWarning("Custom emoji smoke: resolved image was not painted by Quick Text");
                    app.exit(1);
                    return;
                }
                if (item->property("message").toString() != shortcode) {
                    qWarning("Custom emoji smoke: rendering mutated the semantic message");
                    app.exit(1);
                    return;
                }

                const QString mention = QStringLiteral("Hello @fixture.user.");
                item->setProperty("message", mention);
                QTextDocument mentionDocument;
                mentionDocument.setHtml(html());
                if (!mentionDocument.toPlainText().contains(QStringLiteral("@fixture.user."))) {
                    qWarning("Mention smoke: unresolved token lost");
                    app.exit(1);
                    return;
                }
                owner->storage()->addUser(QJsonObject{{"id", "mention-fixture-user"},
                    {"username", "fixture.user"}, {"first_name", "User"}, {"last_name", "A"}});
                // Simulate the profile-service notification at the controller
                // boundary; the existing bubble must reproject its own label.
                emit controller.mentionProfileChanged(QStringLiteral("fixture.user"));
                if (!waitFor([&] {
                    mentionDocument.setHtml(html());
                    return mentionDocument.toPlainText().contains(QStringLiteral("@User A."));
                }) || !html().contains(QStringLiteral("mattermost-user:///fixture.user"))
                    || item->property("message").toString() != mention) {
                    qWarning("Mention smoke: display name or canonical target was lost");
                    app.exit(1);
                    return;
                }

                const QString inlineUnicode = QStringLiteral("Example ") + fire;
                item->setProperty("message", inlineUnicode);
                if (!waitFor([&] { return html().contains(QStringLiteral("<img")); })) {
                    qWarning("Unicode emoji smoke: no inline image in the live bubble");
                    app.exit(1);
                    return;
                }
                QTest::qWait(40); // allow the rich-text image load and polish
                if (body->height() <= 0 || body->height() > 3 * QFontInfo(body->property("font").value<QFont>()).pixelSize()
                    || item->property("message").toString() != inlineUnicode) {
                    qWarning() << "Unicode emoji smoke: oversized inline message" << body->height();
                    app.exit(1);
                    return;
                }

                // A real two-frame GIF in mixed prose must animate in the
                // actual message delegate. Do not accept metadata alone.
                const auto gif = emojiDir.filePath(QStringLiteral("animated.gif"));
                if (!AnimatedEmojiFixture::write(gif)) {
                    app.exit(1);
                    return;
                }
                // Repeater delegates are visual children of the TextEdit.
                // Their QObject ownership is an implementation detail, so
                // inspect the actual Quick scene tree.
                const std::function<QQuickItem*(QQuickItem*, const QString&)> findVisual =
                    [&](QQuickItem* root, const QString& name) -> QQuickItem* {
                        if (!root)
                            return nullptr;
                        if (root->objectName() == name)
                            return root;
                        for (auto* child : root->childItems())
                            if (auto* found = findVisual(child, name))
                                return found;
                        return nullptr;
                    };
                // Author status uses the same account registry and animation
                // mode as the desktop status indicator, not Markdown.
                const auto previousMode = Mattermost::MLOptions::instance()->value<int>(EMOJI_ANIMATION_MODE,
                    EMOJI_ANIMATION_MODE_DEFAULT);
                Mattermost::MLOptions::instance()->setValue<int>(EMOJI_ANIMATION_MODE, 1);
                item->setProperty("author", QStringLiteral("User A"));
                item->setProperty("authorAccountId", QStringLiteral("b"));
                item->setProperty("authorStatusName", QStringLiteral("smoke_author_status"));
                item->setProperty("authorStatusText", QStringLiteral("Status A"));
                auto* headerStatus = item->findChild<QQuickItem*>(QStringLiteral("messageAuthorStatus"));
                auto* headerName = item->findChild<QQuickItem*>(QStringLiteral("messageAuthorName"));
                if (!headerStatus || !headerName || headerStatus->isVisible()) {
                    qWarning("Author status smoke: unresolved status should be hidden");
                    app.exit(1);
                    return;
                }
                owner->emojiRegistry().addCustomEmoji(QStringLiteral("smoke_author_status"), gif);
                // The late registry notification makes the Loader visible
                // before the Row's next polish pass assigns its position.
                if (!waitFor([&] {
                    return headerStatus->isVisible() && headerName->width() > 0
                        && qAbs(headerStatus->x() - headerName->x() - headerName->width() - 4) <= 1
                        && !findVisual(headerStatus, QStringLiteral("animatedEmojiFrame"));
                })) {
                    qWarning() << "Author status smoke: inline placement or static mode failed"
                               << "visible" << headerStatus->isVisible()
                               << "available" << headerStatus->property("available")
                               << "fits" << headerStatus->property("fits")
                               << "presentation" << headerStatus->property("presentation")
                               << "status x" << headerStatus->x() << "name x" << headerName->x()
                               << "name width" << headerName->width()
                               << "animated frame" << findVisual(headerStatus, QStringLiteral("animatedEmojiFrame"));
                    app.exit(1);
                    return;
                }
                windowGuard->requestActivate();
                Mattermost::MLOptions::instance()->setValue<int>(EMOJI_ANIMATION_MODE, 2);
                if (!waitFor([&] {
                    auto* statusFrame = findVisual(headerStatus, QStringLiteral("animatedEmojiFrame"));
                    return statusFrame && statusFrame->property("ready").toBool();
                })) {
                    qWarning("Author status smoke: animated custom status was not loaded");
                    app.exit(1);
                    return;
                }
                item->setProperty("authorStatusName", QString());
                if (!waitFor([&] { return !headerStatus->isVisible() && !headerStatus->property("active").toBool(); })) {
                    qWarning("Author status smoke: cleared status retained a delegate");
                    app.exit(1);
                    return;
                }
                item->setProperty("author", QString());
                item->setProperty("authorAccountId", QString());
                Mattermost::MLOptions::instance()->setValue<int>(EMOJI_ANIMATION_MODE, previousMode);
                owner->emojiRegistry().addCustomEmoji(QStringLiteral("smoke_animated_image"), gif);
                const QString mixed = QStringLiteral("Before :smoke_animated_image: [after](https://example.invalid)");
                item->setProperty("message", mixed);
                windowGuard->requestActivate();
                QQuickItem* frame = nullptr;
                if (!waitFor([&] {
                    frame = findVisual(body, QStringLiteral("animatedEmojiFrame"));
                    return frame && frame->property("ready").toBool();
                })) {
                    auto* glyph = findVisual(body, QStringLiteral("inlineAnimatedEmoji"));
                    qWarning() << "Animated emoji smoke: no live inline GIF frame"
                               << "application state" << app.applicationState()
                               << "body size" << body->size()
                               << "glyph" << glyph
                               << "glyph size" << (glyph ? glyph->size() : QSizeF())
                               << "animation visible" << (glyph ? glyph->property("animationVisible") : QVariant())
                               << "frame" << frame
                               << "frame size" << (frame ? frame->size() : QSizeF())
                               << "source" << (frame ? frame->property("source") : QVariant())
                               << "active" << (frame ? frame->property("active") : QVariant())
                               << "subscriptions" << ITEAnimationScheduler::instance().subscriptionCount();
                    app.exit(1);
                    return;
                }
                auto& scheduler = ITEAnimationScheduler::instance();
                if (scheduler.subscriptionCount() != 1) {
                    qWarning("Animated emoji smoke: unexpected subscription count");
                    app.exit(1);
                    return;
                }
                // The first successful scene-graph grab is also the layout
                // synchronization point: ready only means the decoder has a
                // frame, not that Quick has completed its initial polish.
                QSharedPointer<QQuickItemGrabResult> frameGrab;
                QPointer<QQuickItem> grabbedFrame;
                QColor lastPixel;
                int samples = 0;
                const auto sample = [&] {
                    auto* current = findVisual(body, QStringLiteral("animatedEmojiFrame"));
                    if (!current || !current->property("ready").toBool())
                        return false;
                    if (!frameGrab || grabbedFrame != current) {
                        grabbedFrame = current;
                        frameGrab = current->grabToImage();
                        return false;
                    }
                    const auto pixels = frameGrab->image();
                    if (pixels.isNull())
                        return false;
                    lastPixel = pixels.pixelColor(pixels.width() / 2, pixels.height() / 2);
                    ++samples;
                    frameGrab.clear();
                    return true;
                };
                if (!waitFor([&] { return samples > 0 || sample(); })) {
                    qWarning("Animated emoji smoke: first scene-graph grab failed");
                    app.exit(1);
                    return;
                }
                const auto stableHtml = html();
                const qreal stableHeight = item->implicitHeight();
                bool red = false, animatedGreen = false, layoutChanged = false;
                const auto observe = [&] {
                    red |= lastPixel.red() > 180 && lastPixel.green() < 80 && lastPixel.alpha() > 200;
                    animatedGreen |= lastPixel.green() > 90 && lastPixel.red() < 80 && lastPixel.alpha() > 200;
                    layoutChanged |= html() != stableHtml || item->implicitHeight() != stableHeight
                        || item->property("message").toString() != mixed;
                };
                observe();
                const bool bothFrames = waitFor([&] {
                    if (red && animatedGreen)
                        return true;
                    if (sample())
                        observe();
                    return red && animatedGreen;
                });
                if (!bothFrames || layoutChanged || html() != stableHtml
                    || item->implicitHeight() != stableHeight
                    || item->property("message").toString() != mixed) {
                    qWarning() << "Animated emoji smoke: frame/layout verification failed"
                               << "red" << red << "green" << animatedGreen
                               << "samples" << samples << "last pixel" << lastPixel
                               << "height before/after" << stableHeight << item->implicitHeight()
                               << "html unchanged" << (html() == stableHtml)
                               << "message unchanged" << (item->property("message").toString() == mixed)
                               << "layout changed during frames" << layoutChanged
                               << "subscriptions" << scheduler.subscriptionCount();
                    app.exit(1);
                    return;
                }
                frame = findVisual(body, QStringLiteral("animatedEmojiFrame"));
                if (!frame || !frame->property("ready").toBool()) {
                    qWarning("Animated emoji smoke: live frame disappeared after playback");
                    app.exit(1);
                    return;
                }
                // The animated text must not take the exclusive pointer
                // grab from the existing bubble long-press handler.
                QQmlComponent observerComponent(&engine);
                observerComponent.setData(R"QML(
                    import QtQuick
                    Item {
                        id: watcher
                        property var observed
                        property var observedBody
                        property int actions: 0
                        property int taps: 0
                        property string link: ""
                        Connections {
                            target: observed
                            function onActionsRequested() { ++watcher.actions }
                            function onActivated() { ++watcher.taps }
                        }
                        Connections {
                            target: observedBody
                            function onLinkActivated(url) { watcher.link = url }
                        }
                    }
                )QML", QUrl());
                std::unique_ptr<QObject> observer(observerComponent.createWithInitialProperties({
                    {"observed", QVariant::fromValue(static_cast<QObject*>(item))},
                    {"observedBody", QVariant::fromValue(static_cast<QObject*>(body))}
                }));
                auto* edit = body->findChild<QQuickItem*>(QStringLiteral("animatedMessageText"));
                if (!observer || !edit || edit->isEnabled()) {
                    qWarning("Animated emoji smoke: renderer is not input transparent");
                    app.exit(1);
                    return;
                }
                const auto mouse = [&](QEvent::Type type, QPointF pos, Qt::MouseButton button,
                                       Qt::MouseButtons buttons) {
                    QMouseEvent event(type, pos, pos, windowGuard->mapToGlobal(pos.toPoint()),
                                      button, buttons, Qt::NoModifier);
                    QCoreApplication::sendEvent(windowGuard.data(), &event);
                };
                const auto gifPoint = frame->mapToScene(QPointF(frame->width() / 2, frame->height() / 2));
                const auto textPoint = edit->mapToScene(QPointF(2, frame->mapToItem(edit, QPointF(0, frame->height() / 2)).y()));
                for (const auto& point : {gifPoint, textPoint}) {
                    const int expected = observer->property("actions").toInt() + 1;
                    mouse(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
                    const bool opened = waitFor([&] {
                        return observer->property("actions").toInt() == expected;
                    });
                    mouse(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
                    if (!opened || observer->property("actions").toInt() != expected
                        || observer->property("taps").toInt() != 0
                        || !observer->property("link").toString().isEmpty()) {
                        qWarning("Animated emoji smoke: long press did not reach the bubble exactly once");
                        app.exit(1);
                        return;
                    }
                }
                // Locate a real rich-text link and tap it without invoking
                // any QML signal directly. The passive handler must preserve it.
                QPointF linkPoint;
                for (int y = 1; y < int(edit->height()) && linkPoint.isNull(); y += 2) {
                    for (int x = 1; x < int(edit->width()); x += 2) {
                        QString link;
                        if (QMetaObject::invokeMethod(edit, "linkAt", Q_RETURN_ARG(QString, link),
                                                     Q_ARG(qreal, qreal(x)), Q_ARG(qreal, qreal(y)))
                            && link == QStringLiteral("https://example.invalid")) {
                            linkPoint = edit->mapToScene(QPointF(x, y));
                            break;
                        }
                    }
                }
                if (linkPoint.isNull()) {
                    qWarning("Animated emoji smoke: no laid-out link found");
                    app.exit(1);
                    return;
                }
                // Long press on a link opens message actions, not the URL.
                mouse(QEvent::MouseButtonPress, linkPoint, Qt::LeftButton, Qt::LeftButton);
                const bool linkHeld = waitFor([&] { return observer->property("actions").toInt() == 3; });
                mouse(QEvent::MouseButtonRelease, linkPoint, Qt::LeftButton, Qt::NoButton);
                if (!linkHeld || !observer->property("link").toString().isEmpty()) {
                    qWarning("Animated emoji smoke: long press opened a URL");
                    app.exit(1);
                    return;
                }
                mouse(QEvent::MouseButtonPress, linkPoint, Qt::LeftButton, Qt::LeftButton);
                mouse(QEvent::MouseButtonRelease, linkPoint, Qt::LeftButton, Qt::NoButton);
                if (observer->property("link").toString() != QStringLiteral("https://example.invalid")
                    || observer->property("actions").toInt() != 3) {
                    qWarning("Animated emoji smoke: link tap failed or opened message actions");
                    app.exit(1);
                    return;
                }
                item->setVisible(false);
                if (!waitFor([&] { return scheduler.subscriptionCount() == 0; })
                    || scheduler.cachedPixmapCount() != 0) {
                    qWarning("Animated emoji smoke: hidden GIF retained its cache");
                    app.exit(1);
                    return;
                }
            }
            // Exercise the shared setting through the real form and existing
            // delegate; only the avatar-side corner and placement may change.
            {
                auto* alignmentForm = qobject_cast<SettingsForm::Form*>(window->property("settingsForm").value<QObject*>());
                auto* avatar = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageAvatar"));
                auto* surface = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageBubbleSurface"));
                const auto key = QString::fromLatin1(CHAT_BUBBLE_ALLOW_TRAILING);
                if (!alignmentForm || !avatar || !surface) { app.exit(1); return; }
                const auto previous = alignmentForm->values().value(key);
                const auto previousDirection = app.layoutDirection();
                const auto aligned = [&](bool right) {
                    return (avatar->x() > surface->x()) == right
                        && (right ? surface->x() + surface->width() <= avatar->x()
                                  : avatar->x() + avatar->width() <= surface->x())
                        && surface->property("topLeftRadius").toReal() == (right ? 14.0 : 0.0)
                        && surface->property("topRightRadius").toReal() == (right ? 0.0 : 14.0);
                };
                bool ok = true;
                for (const auto direction : {Qt::LeftToRight, Qt::RightToLeft}) {
                    app.setLayoutDirection(direction);
                    const bool leadingRight = direction == Qt::RightToLeft;
                    for (bool own : {false, true}) {
                        smokeBubble->setProperty("outgoing", own);
                        ok = ok && alignmentForm->setValue(key, true)
                            && waitFor([&] { return aligned(own != leadingRight); });
                        const auto color = surface->property("color").value<QColor>();
                        ok = ok && alignmentForm->setValue(key, false)
                            && waitFor([&] { return aligned(leadingRight)
                                && surface->property("color").value<QColor>() == color; });
                    }
                }
                app.setLayoutDirection(previousDirection);
                smokeBubble->setProperty("outgoing", false);
                const bool restored = alignmentForm->setValue(key, previous);
                if (!ok || !restored) {
                    qWarning("Bubble alignment smoke: shared preview, RTL or avatar-side corner failed");
                    app.exit(1);
                    return;
                }
            }
            auto* boundary = smokeBubble->findChild<QQuickItem*>(QStringLiteral("unreadEntrySeparator"));
            const auto ordinaryHeight = smokeBubble->property("implicitHeight").toReal();
            if (!boundary || boundary->isVisible()) { app.exit(1); return; }
            smokeBubble->setProperty("unreadBoundary", true);
            if (!waitFor([&] { return boundary->isVisible() && boundary->height() > 0
                && boundary->width() > 300 && smokeBubble->property("implicitHeight").toReal() > ordinaryHeight; })) {
                qWarning("Unread entry separator smoke failed");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("unreadBoundary", false);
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
            // Open the longest menu on a short screen. All frequent actions must
            // be reachable without an initial scroll, with Quote nearest the thumb.
            auto* menu = window->findChild<QObject*>(QStringLiteral("postActionsPopup"));
            const QVariantMap menuDetails{{"context", "test"}, {"message", "Text"}, {"online", true},
                {"own", true}, {"edit", true}, {"thread", true}, {"reminder", true},
                {"quote", true}, {"follow", true}};
            if (smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageThreadFollowButton"))
                || !menu || !menu->setProperty("details", menuDetails)
                || !QMetaObject::invokeMethod(menu, "open") || !waitFor([&] {
                    if (!menu->property("opened").toBool())
                        return false;
                    auto* view = menu->property("contentItem").value<QQuickItem*>();
                    if (!view)
                        return false;
                    qreal bottom = view->height();
                    for (const auto* name : {"quotePostAction", "linkPostAction", "forwardPostAction",
                                             "savePostAction", "followPostAction"}) {
                        auto* row = view->findChild<QQuickItem*>(QString::fromLatin1(name));
                        if (!row || !row->isVisible() || row->height() < 48)
                            return false;
                        const auto top = row->mapToItem(view, QPointF()).y();
                        if (top < 0 || qAbs(top + row->height() - bottom) > 1)
                            return false;
                        bottom = top;
                    }
                    auto* remove = view->findChild<QQuickItem*>(QStringLiteral("removePostAction"));
                    return remove && remove->mapToItem(view, QPointF()).y() < bottom;
                })) {
                qWarning("Message menu smoke: expected frequent actions at the bottom");
                app.exit(1);
                return;
            }
            menu->setProperty("details", QVariantMap{{"discard", true}});
            auto* actionView = menu->property("contentItem").value<QQuickItem*>();
            auto* discard = actionView->findChild<QQuickItem*>(QStringLiteral("removePostAction"));
            if (!discard || !discard->isVisible()
                || actionView->findChild<QQuickItem*>(QStringLiteral("savePostAction"))->isVisible()) {
                qWarning("Failed attachment smoke: expected local delete only");
                app.exit(1);
                return;
            }
            QMetaObject::invokeMethod(menu, "close");
            menu->setProperty("details", QVariantMap{});
            auto* editMarker = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageEditedIndicator"));
            if (!editMarker || editMarker->isVisible()) {
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("edited", true);
            if (!editMarker->isVisible() || stamp->property("text").toString() != QStringLiteral("12:00")) {
                qWarning("Edited message marker smoke failed");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("outgoing", true);
            if (!editMarker->isVisible()) {
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("outgoing", false);
            smokeBubble->setProperty("edited", false);
            auto* priorityLabel = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messagePriorityLabel"));
            if (!priorityLabel || priorityLabel->isVisible()
                || !smokeBubble->setProperty("priority", QStringLiteral("important"))
                || !priorityLabel->isVisible()
                || priorityLabel->property("text").toString() != QStringLiteral("!")
                || priorityLabel->property("description").toString() != QStringLiteral("Important")) {
                qWarning("Important message marker smoke failed");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("outgoing", true);
            smokeBubble->setProperty("priority", QStringLiteral("urgent"));
            if (!priorityLabel->isVisible()
                || priorityLabel->property("text").toString() != QStringLiteral("!!")
                || priorityLabel->property("description").toString() != QStringLiteral("Urgent")) {
                qWarning("Outgoing urgent message marker smoke failed");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("priority", QString());
            smokeBubble->setProperty("outgoing", false);
            if (priorityLabel->isVisible()) {
                qWarning("Ordinary message must not show a priority marker");
                app.exit(1);
                return;
            }
            auto* receipt = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageReceiptIndicator"));
            if (!receipt || receipt->isVisible()) {
                qWarning("Message receipt must be hidden without an authoritative status");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("outgoing", true);
            smokeBubble->setProperty("receipt", 1);
            if (!receipt->isVisible() || !(receipt->width() > 0) || !(receipt->height() >= 7)
                || !(QQmlProperty::read(receipt, QStringLiteral("icon.width")).toInt() > 0)
                || !(QQmlProperty::read(receipt, QStringLiteral("icon.height")).toInt() >= 7)
                || !QQmlProperty::read(receipt, QStringLiteral("icon.source")).toUrl().path().endsWith("/receipt-sent.svg")
                || QQmlProperty::read(stamp, QStringLiteral("anchors.rightMargin")).toReal() != -5) {
                qWarning("Sent receipt smoke failed");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("receipt", 2);
            if (!receipt->isVisible() || !(receipt->width() > 0) || !(receipt->height() >= 7)
                || !(QQmlProperty::read(receipt, QStringLiteral("icon.width")).toInt() > 0)
                || !(QQmlProperty::read(receipt, QStringLiteral("icon.height")).toInt() >= 7)
                || !QQmlProperty::read(receipt, QStringLiteral("icon.source")).toUrl().path().endsWith("/receipt-read.svg")) {
                qWarning("Read receipt smoke failed");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("receipt", 0);
            smokeBubble->setProperty("outgoing", false);
            smokeBubble->setProperty("replyCount", 0);
            smokeBubble->setProperty("reactions", QVariantList{});
            if (!thread->isVisible() || !thread->property("text").toString().isEmpty()
                || background(thread).alpha() != 0 || !addReaction->isVisible()) {
                qWarning("Message footer smoke: empty thread/reaction affordances failed");
                app.exit(1);
                return;
            }
            // Audio rows are present inline but never start a transfer before a play request.
            // Repeater/Loader delegates are located through the visual tree.
            const std::function<QQuickItem*(QQuickItem*, const QString&)> findVisual =
                [&findVisual](QQuickItem* item, const QString& name) -> QQuickItem* {
                    if (!item) return nullptr;
                    if (item->objectName() == name) return item;
                    for (auto* child : item->childItems()) {
                        if (auto* found = findVisual(child, name)) return found;
                    }
                    return nullptr;
                };
            {
                auto* item = qobject_cast<QQuickItem*>(smokeBubble.get());
                const auto previousMessage = item->property("message");
                const auto previousWidth = item->width();
                item->setWidth(240);
                item->setProperty("message", QStringLiteral("Before\n\n> Quote with enough text to wrap on a narrow screen.\n\nAfter"));
                const bool laidOut = waitFor([&] {
                    auto* card = findVisual(item, QStringLiteral("markdownQuoteCard"));
                    auto* bubble = findVisual(item, QStringLiteral("messageBubbleSurface"));
                    return card && bubble && card->isVisible() && card->height() > 28
                        && card->width() > 0 && card->width() < bubble->width()
                        && card->mapToItem(bubble, QPointF(0, card->height())).y() < bubble->height()
                        && card->property("color").value<QColor>() != bubble->property("color").value<QColor>();
                });
                item->setProperty("message", previousMessage);
                item->setWidth(previousWidth);
                if (!laidOut) {
                    qWarning("Markdown quote smoke: inset card did not lay out inside a narrow bubble");
                    app.exit(1);
                    return;
                }
            }
            // A standalone square preview is narrower than the available
            // conversation width. Its bubble must follow the tile, not a
            // fixed maximum-media-width reservation.
            const auto previousMessage = smokeBubble->property("message");
            const auto previousMedia = smokeBubble->property("media");
            const auto previousAttachments = smokeBubble->property("attachments");
            const auto previousThread = smokeBubble->property("threadAvailable");
            smokeBubble->setProperty("message", QString());
            smokeBubble->setProperty("attachments", QVariantList{});
            smokeBubble->setProperty("threadAvailable", false);
            smokeBubble->setProperty("outgoing", true);
            smokeBubble->setProperty("media", QVariantList{
                QVariantMap{{"id", "square"}, {"name", "Image"}, {"width", 240}, {"height", 240}}});
            auto* surface = smokeBubble->findChild<QQuickItem*>(QStringLiteral("messageBubbleSurface"));
            if (!surface || !waitFor([&] {
                auto* tile = findVisual(qobject_cast<QQuickItem*>(smokeBubble.get()), QStringLiteral("imagePreviewTile"));
                return tile && tile->width() > 0
                    && qAbs(surface->width() - tile->width() - 24) <= 1
                    && surface->width() < 280;
            })) {
                qWarning("Image bubble smoke: singleton preview leaves excess horizontal space");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("message", previousMessage);
            smokeBubble->setProperty("media", previousMedia);
            smokeBubble->setProperty("attachments", previousAttachments);
            smokeBubble->setProperty("threadAvailable", previousThread);
            smokeBubble->setProperty("outgoing", false);
            // Long voting labels must remain usable in the actual narrow
            // message delegate, including read-only/offline cards.
            const QString longOption = QStringLiteral("A long answer that needs to wrap inside a narrow message bubble without losing its beginning or end.");
            smokeBubble->setProperty("poll", QVariantMap{{"title", "Question"},
                {"options", QVariantList{QVariantMap{{"name", longOption}, {"action", "vote0"}}}}});
            auto* pollBubble = qobject_cast<QQuickItem*>(smokeBubble.get());
            if (!waitFor([&] {
                auto* button = findVisual(pollBubble, QStringLiteral("inlinePollOption"));
                auto* label = findVisual(pollBubble, QStringLiteral("inlinePollOptionLabel"));
                return button && label && button->isVisible() && !button->isEnabled()
                    && label->property("text").toString() == longOption
                    && label->property("lineCount").toInt() > 1
                    && button->height() >= label->property("contentHeight").toReal();
            })) {
                qWarning("Inline poll smoke: missing or clipped voting option");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("structuredInteractive", true);
            auto* voteButton = findVisual(pollBubble, QStringLiteral("inlinePollOption"));
            if (!voteButton || !voteButton->isEnabled()) {
                qWarning("Inline poll smoke: voting option is not interactive");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("structuredInteractive", false);
            smokeBubble->setProperty("poll", QVariantMap{});
            auto* audio = findVisual(qobject_cast<QQuickItem*>(smokeBubble.get()),
                                     QStringLiteral("inlineAudioPlayer"));
            if (!audio || !audio->isVisible() || audio->property("selected").toBool()
                || audio->findChild<QObject*>(QStringLiteral("inlineAudioSource"))) {
                qWarning("Inline audio smoke: missing inline controls or eager player");
                app.exit(1);
                return;
            }
            auto* play = audio->findChild<QQuickItem*>(QStringLiteral("mediaPlayButton"));
            auto* seek = audio->findChild<QQuickItem*>(QStringLiteral("mediaSeekSlider"));
            if (!audio->property("voiceMessage").toBool() || !play || !seek
                || !QQmlProperty::read(play, QStringLiteral("icon.source")).toUrl().path().endsWith(
                    QStringLiteral("/icons/media-play.svg"))
                || QQmlProperty::read(play, QStringLiteral("background.color")).value<QColor>().alpha() != 0) {
                qWarning("Inline audio smoke: vector play control or compact voice layout missing");
                app.exit(1);
                return;
            }
            // Positive decoder metadata belongs to the account/file, not the
            // selected player or recycled delegate. No network/decoder is needed
            // to verify the metadata admission and presentation path.
            QTemporaryDir cacheDirectory;
            if (!cacheDirectory.isValid()) { app.exit(1); return; }
            Mattermost::PostCacheService attachmentCache(
                cacheDirectory.filePath(QStringLiteral("posts.sqlite3")), QByteArray(32, 'k'));
            Mattermost::AttachmentService metadataOwner;
            Mattermost::AttachmentService otherOwner;
            const auto cacheServer = QStringLiteral("https://example.invalid");
            metadataOwner.setCacheScope(attachmentCache, cacheServer, QStringLiteral("alice"));
            otherOwner.setCacheScope(attachmentCache, cacheServer, QStringLiteral("bob"));
            smokeBubble->setProperty("attachmentService", QVariant::fromValue(static_cast<QObject*>(&metadataOwner)));
            const auto previewPost = QStringLiteral("preview-smoke");
            smokeBubble->setProperty("postId", previewPost);
            auto* imageTile = findVisual(qobject_cast<QQuickItem*>(smokeBubble.get()), QStringLiteral("imagePreviewTile"));
            if (!imageTile) {
                qWarning("Image preview smoke: missing initial image tiles");
                app.exit(1);
                return;
            }
            auto* automaticImage = imageTile->findChild<Mattermost::MobileAttachmentImage*>();
            smokeBubble->setProperty("previewLoadingEnabled", false);
            if (!automaticImage || automaticImage->previewLoadingEnabled()) {
                qWarning("Parked message did not suppress automatic image preview demand");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("previewLoadingEnabled", true);
            if (!automaticImage->previewLoadingEnabled()) {
                qWarning("Foreground message did not re-enable automatic preview demand");
                app.exit(1);
                return;
            }
            auto* previewForm = qobject_cast<SettingsForm::Form*>(window->property("settingsForm").value<QObject*>());
            const auto previewKey = QStringLiteral("config/imagePreviews");
            if (!previewForm || !previewForm->setValue(previewKey, false)) { app.exit(1); return; }
            if (!waitFor([&] {
                auto* item = qobject_cast<QQuickItem*>(smokeBubble.get());
                return !smokeBubble->property("imagePreviewsVisible").toBool()
                    && !findVisual(item, QStringLiteral("imagePreviewTile"))
                    && findVisual(item, QStringLiteral("hiddenImageFile"))
                    && !findVisual(item, QStringLiteral("videoPreviewTile"))
                    && !findVisual(item, QStringLiteral("inlineAudioPlayer"))
                    && !findVisual(item, QStringLiteral("imagePreviewToggle"));
            })) {
                qWarning("Image preview smoke: hidden images still have preview delegates or cross-account state");
                app.exit(1);
                return;
            }
            if (!previewForm->setValue(previewKey, true)) { app.exit(1); return; }
            if (!waitFor([&] {
                return findVisual(qobject_cast<QQuickItem*>(smokeBubble.get()), QStringLiteral("imagePreviewTile"));
            })) {
                qWarning("Image preview smoke: explicit reveal did not restore tiles");
                app.exit(1);
                return;
            }
            // The audio delegate is recreated when the global policy changes.
            audio = findVisual(qobject_cast<QQuickItem*>(smokeBubble.get()), QStringLiteral("inlineAudioPlayer"));
            seek = audio ? audio->findChild<QQuickItem*>(QStringLiteral("mediaSeekSlider")) : nullptr;
            if (!audio || !seek) { app.exit(1); return; }
            const auto voiceId = QStringLiteral("voice-smoke");
            metadataOwner.updateMediaMetadata(voiceId, {{QStringLiteral("durationMs"), 24000}});
            metadataOwner.updateMediaMetadata(QStringLiteral("other-voice"), {{QStringLiteral("durationMs"), 17000}});
            metadataOwner.updateMediaMetadata(voiceId, {{QStringLiteral("durationMs"), 0}});
            metadataOwner.updateMediaMetadata(voiceId, {{QStringLiteral("videoWidth"), 640}});
            if (audio->property("cachedDuration").toLongLong() != 24000
                || seek->property("to").toLongLong() != 24000
                || audio->findChild<QObject*>(QStringLiteral("inlineAudioSource"))) {
                qWarning("Inline audio smoke: idle duration lost or transferred between files/accounts");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("attachmentService", QVariant::fromValue(static_cast<QObject*>(&otherOwner)));
            if (audio->property("cachedDuration").toLongLong() != 0) { app.exit(1); return; }
            smokeBubble->setProperty("attachmentService", QVariant::fromValue(static_cast<QObject*>(&metadataOwner)));
            // Rebinding the same file must fetch its durable metadata without
            // creating a player. The SQL worker delivers the result asynchronously.
            QElapsedTimer durationWait;
            durationWait.start();
            while (audio->property("cachedDuration").toLongLong() != 24000
                   && durationWait.elapsed() < 3000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(1);
            }
            if (audio->property("cachedDuration").toLongLong() != 24000) { app.exit(1); return; }
            // Reuse the real application-wide playback owner: a different
            // player must release the lazy audio decoder without losing metadata.
            auto* playbackSession = window->findChild<QObject*>(QStringLiteral("attachmentPlaybackSession"));
            auto* gallery = window->findChild<QObject*>(QStringLiteral("attachmentMediaGallery"));
            if (!playbackSession || !gallery
                || gallery->property("session").value<QObject*>() != playbackSession) {
                qWarning("Attachment playback smoke: gallery and audio must share an owner");
                app.exit(1);
                return;
            }
            smokeBubble->setProperty("audioSession", QVariant::fromValue(playbackSession));
            if (!QMetaObject::invokeMethod(audio, "requestPlay")
                || !audio->property("selected").toBool()) {
                app.exit(1);
                return;
            }
            playbackSession->setProperty("activePlayer", QVariant::fromValue(gallery));
            if (audio->property("selected").toBool()
                || audio->property("cachedDuration").toLongLong() != 24000) {
                qWarning("Attachment playback smoke: previous audio still owns playback or lost metadata");
                app.exit(1);
                return;
            }
            playbackSession->setProperty("activePlayer", QVariant::fromValue(static_cast<QObject*>(nullptr)));
            metadataOwner.clearSessionState();
            if (audio->property("cachedDuration").toLongLong() != 0) { app.exit(1); return; }
            smokeBubble->setProperty("attachmentService", QVariant::fromValue(static_cast<QObject*>(nullptr)));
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
            // Sidebar actions resolve the row's account/channel without selecting it.
            auto* sidebarTeam = storage.addTeam(QJsonObject{{"id", "sidebar-smoke-team"},
                {"name", "sidebar-smoke"}, {"display_name", "Sidebar smoke"}});
            auto* sidebarChannel = sidebarTeam ? storage.addTeamChannel(*sidebarTeam,
                QJsonObject{{"id", "sidebar-smoke-channel"}, {"type", "O"}, {"team_id", "sidebar-smoke-team"},
                    {"name", "sidebar-channel"}, {"display_name", "Sidebar channel"},
                    {"header", "Sidebar topic"}, {"purpose", "Sidebar purpose"}}) : nullptr;
            const auto originalChannel = controller.channelId();
            const auto sidebarDetails = controller.sidebarConversationState(QStringLiteral("b"),
                QStringLiteral("sidebar-smoke-team"), QStringLiteral("sidebar-smoke-channel"));
            const auto groupDetails = controller.sidebarConversationState(QStringLiteral("b"), {},
                QStringLiteral("smoke-one"));
            if (!sidebarChannel || !sidebarDetails.value("teamChannel").toBool()
                || sidebarDetails.value("topic").toString() != QStringLiteral("Sidebar topic")
                || groupDetails.isEmpty() || groupDetails.value("teamChannel").toBool()
                || groupDetails.value("canLeave").toBool()
                || !controller.sidebarConversationState(QStringLiteral("b"), QStringLiteral("wrong-team"),
                    QStringLiteral("sidebar-smoke-channel")).isEmpty()
                || !controller.sidebarConversationState(QStringLiteral("a"), {},
                    QStringLiteral("sidebar-smoke-channel")).isEmpty()
                || controller.channelId() != originalChannel) {
                qWarning("Sidebar conversation smoke: wrong semantic target or channel type");
                app.exit(1);
                return;
            }
            auto* detailsPage = window->findChild<QQuickItem*>(QStringLiteral("channelDetailsPage"));
            auto* navigationStack = window->findChild<QQuickItem*>(QStringLiteral("mobileNavigationStack"));
            auto* workspace = window->findChild<QQuickItem*>(QStringLiteral("mobileWorkspace"));
            if (!detailsPage || !navigationStack || !workspace
                || !QMetaObject::invokeMethod(window, "openChannelDetails",
                    Q_ARG(QVariant, QVariant(sidebarDetails)), Q_ARG(QVariant, QVariant(QString())),
                    Q_ARG(QVariant, QVariant(true)))
                || !waitFor([&] { return detailsPage->property("pageActive").toBool()
                    && detailsPage->isVisible() && !workspace->isVisible()
                    && navigationStack->property("depth").toInt() == 2; })
                || qAbs(detailsPage->height() - navigationStack->height()) > 1
                || qAbs(detailsPage->width() - navigationStack->width()) > 1
                || window->property("activeBackPopup").value<QObject*>()
                || controller.channelId() != originalChannel) {
                qWarning("Channel details smoke: full-screen page did not retain workspace");
                app.exit(1);
                return;
            }
            // The fixture is offline: verify read-only admission, then deliver
            // a synthetic positive permission result for field geometry.
            // The actual role lookup is covered by ChannelTopicTest.
            auto* nameField = detailsPage->findChild<QQuickItem*>(QStringLiteral("channelDisplayNameField"));
            auto* topicField = detailsPage->findChild<QQuickItem*>(QStringLiteral("channelTopicField"));
            auto* purposeField = detailsPage->findChild<QQuickItem*>(QStringLiteral("channelPurposeField"));
            auto* saveProperties = detailsPage->findChild<QQuickItem*>(QStringLiteral("saveChannelPropertiesButton"));
            auto* propertiesScroll = detailsPage->findChild<QQuickItem*>(QStringLiteral("channelPropertiesScroll"));
            if (!nameField || !topicField || !purposeField || !saveProperties || !propertiesScroll
                || !nameField->isVisible() || !topicField->isVisible() || !purposeField->isVisible()
                || !nameField->property("readOnly").toBool() || !topicField->property("readOnly").toBool()
                || !purposeField->property("readOnly").toBool()
                || detailsPage->property("editing").toBool()) {
                qWarning("Channel details smoke: offline properties not available read-only");
                app.exit(1);
                return;
            }
            const auto originalDetailsHeight = detailsPage->property("height").toReal();
            const QString permissionToken = QStringLiteral("smoke-permission");
            detailsPage->setProperty("permissionRequest", permissionToken);
            emit controller.channelPropertiesPermissionReceived(QStringLiteral("b"),
                QStringLiteral("sidebar-smoke-channel"), QStringLiteral("stale-request"), true);
            if (detailsPage->property("editing").toBool()) {
                qWarning("Channel details smoke: accepted stale permission");
                app.exit(1);
                return;
            }
            emit controller.channelPropertiesPermissionReceived(QStringLiteral("b"),
                QStringLiteral("sidebar-smoke-channel"), permissionToken, true);
            if (!waitFor([&] { return detailsPage->property("editing").toBool()
                    && !nameField->property("readOnly").toBool() && !topicField->property("readOnly").toBool()
                    && !purposeField->property("readOnly").toBool(); })
                || qAbs(detailsPage->property("height").toReal() - originalDetailsHeight) > 1) {
                qWarning("Channel details smoke: granted permission did not enable fields");
                app.exit(1);
                return;
            }
            if (!nameField || !topicField || !purposeField || !saveProperties
                || !waitFor([&] {
                    return nameField->isVisible() && topicField->isVisible() && purposeField->isVisible()
                        && topicField->height() >= 72 && purposeField->height() >= 56
                        && qAbs(nameField->width() - topicField->width()) < 1
                        && qAbs(topicField->width() - purposeField->width()) < 1
                        && topicField->property("background").value<QObject*>()
                        && purposeField->property("background").value<QObject*>()
                        && saveProperties->isVisible();
                })) {
                qWarning("Channel details smoke: inconsistent input geometry or missing field background");
                app.exit(1);
                return;
            }
            if (saveProperties->isEnabled()) {
                qWarning("Channel details smoke: unchanged properties should not be submitted");
                app.exit(1);
                return;
            }
            // Long wrapped text must scroll inside the page, not
            // resize the navigation surface or starve the Quick event loop.
            topicField->setProperty("text", QStringLiteral("Long topic line with wrapping.\n").repeated(30));
            bool dispatched = false;
            QTimer heartbeat;
            heartbeat.setSingleShot(true);
            QObject::connect(&heartbeat, &QTimer::timeout, &heartbeat, [&] { dispatched = true; });
            heartbeat.start(0);
            if (!waitFor([&] { return dispatched && saveProperties->isEnabled()
                    && propertiesScroll->property("contentHeight").toReal() > propertiesScroll->height(); })
                || qAbs(detailsPage->property("height").toReal() - originalDetailsHeight) > 1) {
                qWarning("Channel properties smoke: long text changed page geometry or blocked dispatch");
                app.exit(1);
                return;
            }
            if (!pressBack() || !waitFor([&] { return !detailsPage->isVisible()
                    && workspace->isVisible() && navigationStack->property("depth").toInt() == 1; })
                || controller.channelId() != originalChannel
                || window->findChild<QQuickItem*>(QStringLiteral("mobileWorkspace")) != workspace) {
                qWarning("Channel properties smoke: Back did not restore the original workspace");
                app.exit(1);
                return;
            }

            // Account-relative links must actually reach Quick's presentation,
            // even without a live transport and from a different conversation.
            storage.confirmChannelMembership(QStringLiteral("sidebar-smoke-channel"));
            controller.openChannel(QStringLiteral("smoke-one"));
            controller.openMentionLink(QStringLiteral("smoke-one"), QStringLiteral("/sidebar-smoke/channels/sidebar-channel"));
            auto* propertiesMenu = window->findChild<QObject*>(QStringLiteral("conversationActionsMenu"));
            auto* propertiesAction = window->findChild<QObject*>(QStringLiteral("viewChannelDetailsAction"));
            if (!propertiesMenu || !propertiesAction
                || !QMetaObject::invokeMethod(propertiesMenu, "open")
                || !waitFor([&] { return propertiesMenu->property("opened").toBool()
                    && propertiesAction->property("visible").toBool(); })
                || !QMetaObject::invokeMethod(propertiesAction, "triggered")
                || !waitFor([&] { return detailsPage->property("pageActive").toBool(); })
                || detailsPage->property("editing").toBool()
                || saveProperties->isVisible()
                || window->property("activeBackPopup").value<QObject*>()
                || navigationStack->property("depth").toInt() != 2
                || !pressBack() || !waitFor([&] { return !detailsPage->isVisible()
                    && workspace->isVisible() && navigationStack->property("depth").toInt() == 1; })) {
                qWarning("Channel properties smoke: offline header action, read-only state or Back failed");
                app.exit(1);
                return;
            }
            if (controller.channelId() != QStringLiteral("sidebar-smoke-channel")
                || !controller.historyBack() || controller.channelId() != QStringLiteral("smoke-one")) {
                qWarning("Channel-link smoke: semantic navigation or Back failed");
                app.exit(1);
                return;
            }
            controller.back();
            storage.eraseTeam(QStringLiteral("sidebar-smoke-team"));
            controller.setQueueMode(1);
            auto* queue = window->findChild<QQuickItem*>(QStringLiteral("mobileQueuePage"));
            auto* queueList = queue ? queue->findChild<QQuickItem*>(QStringLiteral("mobileQueueList")) : nullptr;
            if (!queue || !queue->isVisible() || !queueList
                || queueList->property("maximumFlickVelocity").toReal() != 10000
                || queueList->property("flickDeceleration").toReal() != 1000) {
                qWarning("Queue smoke: missing list or unexpected touch scroll policy");
                app.exit(1);
                return;
            }
            auto* activityToolbar = findVisual(queue, QStringLiteral("activityToolbar"));
            auto* markReadButton = findVisual(queue, QStringLiteral("markActivityReadButton"));
            if (!activityToolbar || !markReadButton || !waitFor([&] {
                    return activityToolbar->isVisible()
                        && !markReadButton->property("background").value<QQuickItem*>()
                        && qAbs(markReadButton->x()) <= 1
                        && activityToolbar->property("contentWidth").toReal() > 0;
                })) {
                qWarning("Activity smoke: missing shared horizontal toolbar or left action");
                app.exit(1);
                return;
            }
            const int activityTestWidth = mainWindow->width();
            mainWindow->resize(240, mainWindow->height());
            if (!waitFor([&] {
                    return activityToolbar->width() <= 240
                        && activityToolbar->property("contentWidth").toReal() > activityToolbar->width()
                        && activityToolbar->property("interactive").toBool();
                })) {
                qWarning("Activity smoke: toolbar expands instead of scrolling at narrow width");
                app.exit(1);
                return;
            }
            const auto activityEnd = activityToolbar->property("contentWidth").toReal() - activityToolbar->width();
            if (!activityToolbar->setProperty("contentX", activityEnd)
                || qAbs(activityToolbar->property("contentX").toReal() - activityEnd) > 1) {
                qWarning("Activity smoke: trailing filter is unreachable");
                app.exit(1);
                return;
            }
            activityToolbar->setProperty("contentX", 0);
            mainWindow->resize(activityTestWidth, mainWindow->height());
            // Reproduce an offline followed thread launched directly from
            // each queue, not from its parent conversation. Use the real
            // model/activation and Back routes, with the sidebar still mounted.
            auto* queueChannel = storage.getChannelById(QStringLiteral("smoke-one"));
            const auto rootId = QStringLiteral("queue-back-root");
            const auto replyId = QStringLiteral("queue-back-reply");
            if (!queueChannel
                || !queueChannel->addPost(QJsonObject{{"id", rootId}, {"channel_id", "smoke-one"},
                    {"user_id", "smoke-user"}, {"message", "Root"}, {"create_at", 1000}})
                || !queueChannel->addPost(QJsonObject{{"id", replyId}, {"channel_id", "smoke-one"},
                    {"user_id", "smoke-user"}, {"message", "Reply"}, {"root_id", rootId},
                    {"create_at", 2000}})) {
                app.exit(1);
                return;
            }
            controller.setUnreadFilters(true, true, false);
            // The combined unread counter remains live while Channels is selected.
            controller.setQueueMode(0);
            // Repeater delegates are visual children, not necessarily QObject
            // descendants of the window (as with inline poll options above).
            auto* modePanel = window->findChild<QQuickItem*>(QStringLiteral("sidebarModePanel"));
            auto* unreadBadge = findVisual(modePanel, QStringLiteral("unreadQueueBadge"));
            auto* attentionBadge = findVisual(modePanel, QStringLiteral("attentionQueueBadge"));
            auto* modeFrame = findVisual(modePanel, QStringLiteral("sidebarModeFrame"));
            if (!unreadBadge || attentionBadge || !modeFrame || modeFrame->z() <= 0
                || QQmlProperty::read(modeFrame, QStringLiteral("border.width")).toInt() != 1) {
                qWarning("Queue badge smoke: missing tab badges or foreground frame");
                app.exit(1);
                return;
            }
            int modeDividerCount = 0;
            for (auto* item : modeFrame->childItems()) {
                if (item->objectName() != QStringLiteral("sidebarModeDivider"))
                    continue;
                ++modeDividerCount;
                if (qAbs(item->x() - modeFrame->width() / 2) > 1) {
                    qWarning("Queue mode smoke: divider is not centered");
                    app.exit(1);
                    return;
                }
            }
            if (modeDividerCount != 1) {
                qWarning("Queue mode smoke: expected exactly one divider");
                app.exit(1);
                return;
            }
            const auto previousUnread = controller.unreadQueueCount();
            account->following().markPostUnread(QStringLiteral("smoke-one"), rootId, replyId, 2000);
            if (!waitFor([&] {
                    return controller.unreadQueueCount() == previousUnread + 1
                        && unreadBadge->isVisible();
                }) || controller.queue()->rowCount() != 0) {
                qWarning("Queue badge smoke: counters did not update in Channels");
                app.exit(1);
                return;
            }
            controller.setUnreadFilters(false, false, false);
            if (controller.unreadQueueCount() == 0 || !unreadBadge->isVisible()) {
                qWarning("Queue badge smoke: priority entries disappeared when filters were disabled");
                app.exit(1);
                return;
            }
            controller.setUnreadFilters(false, false, true);
            {
                // Recreate the controller before binding a workspace or loading
                // the Activity page. Its first badge must use the saved filters.
                Mattermost::AccountManager freshManager;
                Mattermost::MobileController restored(freshManager);
                if (restored.unreadFollowing() || restored.unreadChannels() || !restored.unreadMuted()) {
                    qWarning("Activity smoke: filter settings lost on controller recreation");
                    app.exit(1);
                    return;
                }
            }
            controller.setUnreadFilters(true, true, false);
            QPointer<QQuickItem> retainedQueue(queue);
            for (const bool systemBack : {true, false}) {
                controller.setQueueMode(1);
                account->following().markPostUnread(QStringLiteral("smoke-one"), rootId, replyId, 2000);
                if (!waitFor([&] {
                    const auto* model = controller.queue();
                    for (int row = 0; row < model->rowCount(); ++row)
                        if (model->index(row, 0).data(Mattermost::SidebarItem::ThreadIdRole).toString() == rootId)
                            return true;
                    return false;
                })) {
                    qWarning("Queue history smoke: followed thread missing");
                    app.exit(1);
                    return;
                }
                QList<QVariantMap> pendingEntries;
                const auto pendingConnection = QObject::connect(&controller,
                    &Mattermost::MobileController::pendingQueueEntryChanged, &controller,
                    [&] { pendingEntries.append(controller.pendingQueueEntry()); });
                controller.activateQueueEntry(QStringLiteral("b"), QStringLiteral("smoke-one"),
                                              QStringLiteral("absent-thread"));
                controller.activateQueueEntry(QStringLiteral("b"), QStringLiteral("smoke-one"), rootId);
                const bool openedThread = waitFor([&] { return controller.rootId() == rootId; });
                QObject::disconnect(pendingConnection);
                const QVariantMap expectedEntry{{"account", QStringLiteral("b")},
                                                {"channel", QStringLiteral("smoke-one")}, {"thread", rootId}};
                if (!openedThread || pendingEntries != QList<QVariantMap>{expectedEntry, {}}
                    || controller.historySwipeTitle(false) != QStringLiteral("Activity")) {
                    qWarning("Queue history smoke: wrong pending row or failure to open the thread");
                    app.exit(1);
                    return;
                }
                if (systemBack) {
                    // Borrow the retained storage only for this offline outbox test.
                    Mattermost::Backend session(nullptr, std::shared_ptr<Mattermost::Storage>(
                        &storage, [](Mattermost::Storage*) {}), {});
                    session.networkSession().setHost(QStringLiteral("https://outbox.invalid"));
                    storage.attachSession(&session.networkSession());
                    auto& outbox = account->outbox();
                    outbox.setBackend(&session);
                    QTemporaryDir missing;
                    const auto id = outbox.enqueue(*queueChannel, {},
                        {{{}, missing.filePath(QStringLiteral("missing.bin")), {}}},
                        rootId, {}, outbox.newPendingPostId());
                    const auto details = controller.postActionDetails(id);
                    const auto context = details.value("context").toString();
                    if (id.isEmpty() || !details.value("discard").toBool()
                        || controller.performPostAction(id, context, "delete", {})
                        || controller.performPostAction(id, context + "!", "discard", {})
                        || !controller.performPostAction(id, context, "discard", {})
                        || outbox.pendingPost(id)
                        || controller.performPostAction(id, context, "discard", {})) {
                        qWarning("Failed attachment smoke: offline discard failed");
                        app.exit(1);
                        return;
                    }
                }
                // A hidden reply is hidden only in the parent channel;
                // copying it from its actual thread is an offline action.
                if (!waitFor([&] { return !controller.postActionDetails(replyId).isEmpty(); })
                    || !controller.performPostAction(replyId,
                        controller.postActionDetails(replyId).value("context").toString(), QStringLiteral("copy"), {})
                    || QGuiApplication::clipboard()->text() != QStringLiteral("Reply")) {
                    qWarning("Thread reply smoke: action admission failed");
                    app.exit(1);
                    return;
                }
                auto* conversationMenu = window->findChild<QObject*>(QStringLiteral("conversationActionsMenu"));
                if (!conversationMenu || !QMetaObject::invokeMethod(conversationMenu, "open")
                    || !waitFor([&] { return topBackLayer() == conversationMenu; })) {
                    qWarning("Conversation menu smoke: could not open thread menu");
                    app.exit(1);
                    return;
                }
                for (const auto* name : {"toggleConversationMuteAction", "viewChannelDetailsAction",
                                         "viewChannelMembersAction", "convertGroupMessageAction",
                                         "viewConversationProfileAction", "mobileCallAction",
                                         "moveConversationToCategoryMenu"}) {
                    auto* action = window->findChild<QObject*>(QString::fromLatin1(name));
                    if (!action || action->property("visible").toBool()) {
                        qWarning() << "Conversation menu smoke: unexpected thread action" << name;
                        app.exit(1);
                        return;
                    }
                }
                if (!pressBack() || !waitFor([&] { return topBackLayer() != conversationMenu; })) {
                    qWarning("Conversation menu smoke: Back did not dismiss menu");
                    app.exit(1);
                    return;
                }
                auto* headerBack = window->findChild<QQuickItem*>(QStringLiteral("headerBackButton"));
                const bool returned = systemBack ? pressBack()
                    : headerBack && QMetaObject::invokeMethod(headerBack, "clicked");
                if (!returned || !controller.channelId().isEmpty() || !controller.rootId().isEmpty()
                    || controller.queueMode() != 1 || !retainedQueue || !retainedQueue->isVisible()
                    || !controller.canHistoryForward()) {
                    qWarning("Queue history smoke: Back did not restore the originating queue");
                    app.exit(1);
                    return;
                }
            }
            const auto missingChannel = QStringLiteral("missing-activity-channel");
            const auto missingThread = QStringLiteral("missing-activity-thread");
            account->following().markPostUnread(missingChannel, missingThread,
                                                QStringLiteral("missing-activity-reply"), 3000);
            if (!waitFor([&] {
                    const auto* model = controller.queue();
                    for (int row = 0; row < model->rowCount(); ++row) {
                        if (model->index(row, 0).data(Mattermost::SidebarItem::ThreadIdRole).toString() == missingThread)
                            return true;
                    }
                    return false;
                })) {
                qWarning("Queue failure smoke: missing synthetic Activity entry");
                app.exit(1);
                return;
            }
            auto* headerActions = window->findChild<QQuickItem*>(QStringLiteral("headerActionsButton"));
            auto* channelMenu = window->findChild<QObject*>(QStringLiteral("channelActionsMenu"));
            auto* filter = window->findChild<QQuickItem*>(QStringLiteral("conversationSearch"));
            auto* filterButton = window->findChild<QQuickItem*>(QStringLiteral("channelSearchButton"));
            if (!headerActions || !headerActions->isVisible() || !channelMenu
                || !QMetaObject::invokeMethod(headerActions, "clicked")
                || !waitFor([&] { return topBackLayer() == channelMenu; })
                || !pressBack() || !waitFor([&] { return topBackLayer() == nullptr; })) {
                qWarning("Activity header smoke: cannot open and dismiss the sidebar menu");
                app.exit(1);
                return;
            }
            const auto activityUnread = controller.unreadQueueCount();
            const int activityRows = controller.queue()->rowCount();
            if (!filter || !filterButton || !filterButton->isVisible()
                || !QMetaObject::invokeMethod(filterButton, "clicked")
                || !waitFor([&] { return filter->hasActiveFocus(); })
                || headerActions->isVisible() || filterButton->isVisible()
                || !filter->setProperty("text", QStringLiteral("  MISSING-ACTIVITY  "))
                || controller.queue()->rowCount() != 1
                || controller.queue()->index(0, 0).data(Mattermost::SidebarItem::ThreadIdRole).toString() != missingThread
                || !filter->setProperty("text", QStringLiteral("no-match-in-activity"))
                || controller.queue()->rowCount() != 0
                || controller.unreadQueueCount() != activityUnread || account->conversations().conversationSearchActive()) {
                qWarning("Activity header smoke: search must filter only the displayed queue");
                app.exit(1);
                return;
            }
            QSignalSpy failedQueueEntry(&controller, &Mattermost::MobileController::pendingQueueEntryChanged);
            controller.activateQueueEntry(QStringLiteral("b"), missingChannel, missingThread);
            if (!failedQueueEntry.isEmpty() || !pressBack() || filter->isVisible()
                || !headerActions->isVisible() || !filterButton->isVisible()
                || controller.queueMode() != 1 || controller.queue()->rowCount() != activityRows) {
                qWarning("Activity header smoke: hidden entry activated or Back failed to restore the list");
                app.exit(1);
                return;
            }
            controller.activateQueueEntry(QStringLiteral("b"), missingChannel, missingThread);
            if (failedQueueEntry.size() != 2 || !controller.pendingQueueEntry().isEmpty()
                || !controller.channelId().isEmpty() || controller.status().isEmpty()) {
                qWarning("Queue failure smoke: a failed open must release the highlight and report an error");
                app.exit(1);
                return;
            }
            controller.setQueueMode(0);
            // Channel actions and the on-demand filter share the header.
            auto* searchAction = window->findChild<QObject*>(QStringLiteral("searchMessagesAction"));
            auto* channelPage = loader->property("item").value<QObject*>();
            auto* backButton = window->findChild<QQuickItem*>(QStringLiteral("headerBackButton"));
            auto* navigationTitle = window->findChild<QQuickItem*>(QStringLiteral("mobileNavigationTitle"));
            auto* channelTree = channelPage ? channelPage->findChild<QQuickItem*>(QStringLiteral("mobileChannelTree")) : nullptr;
            if (!channelTree || channelTree->property("maximumFlickVelocity").toReal() != 10000
                || channelTree->property("flickDeceleration").toReal() != 1000) {
                qWarning("Channels smoke: missing tree or unexpected touch scroll policy");
                app.exit(1);
                return;
            }
            // Diagnostics are not a public hamburger action, even on builds
            // that provide the native probe.
            auto* aboutAction = window->findChild<QObject*>(QStringLiteral("aboutAction"));
            // Menu.count includes hidden entries. Host builds have no APK installer
            // and must reserve no space for the Android-only action.
            auto* updatesAction = window->findChild<QQuickItem*>(QStringLiteral("updatesAction"));
            if (!channelMenu || channelMenu->property("count").toInt() != 11
                || !updatesAction || updatesAction->height() != 0 || updatesAction->isVisible()
                || !aboutAction || window->findChild<QObject*>(QStringLiteral("rtcProbeAction"))) {
                qWarning("Channels smoke: unexpected menu or diagnostic visibility");
                app.exit(1);
                return;
            }
            // Creating a channel uses the retained page stack even offline,
            // where no connected team can be selected and submission is disabled.
            auto* creationPage = window->findChild<QQuickItem*>(QStringLiteral("channelCreationPage"));
            auto* creationAction = window->findChild<QObject*>(QStringLiteral("newChannelAction"));
            auto* createButton = creationPage ? creationPage->findChild<QQuickItem*>(QStringLiteral("createChannelButton")) : nullptr;
            if (!creationPage || !creationAction || !createButton
                || !QMetaObject::invokeMethod(creationAction, "triggered")
                || !waitFor([&] { return creationPage->property("pageActive").toBool(); })
                || !creationPage->findChild<QQuickItem*>(QStringLiteral("newChannelTopic"))
                || !creationPage->findChild<QQuickItem*>(QStringLiteral("newChannelPurpose"))
                || createButton->isEnabled() || !pressBack()
                || !waitFor([&] { return !creationPage->isVisible(); })) {
                qWarning("Channel creation smoke: missing page fields, offline guard or Back");
                app.exit(1);
                return;
            }
            auto* ownStatusDialog = window->findChild<QObject*>(QStringLiteral("ownStatusPopup"));
            auto* ownStatusAction = window->findChild<QObject*>(QStringLiteral("myStatusAction"));
            auto* ownStatusSave = ownStatusDialog ? ownStatusDialog->findChild<QQuickItem*>(QStringLiteral("ownStatusSave")) : nullptr;
            if (!ownStatusDialog || !ownStatusAction || !ownStatusSave
                || !QMetaObject::invokeMethod(ownStatusAction, "triggered")
                || !waitFor([&] { return ownStatusDialog->property("opened").toBool(); })
                || ownStatusSave->isEnabled() || !pressBack()
                || !waitFor([&] { return !ownStatusDialog->property("visible").toBool(); })) {
                qWarning("Own status smoke: missing separate status action, offline guard or Back");
                app.exit(1);
                return;
            }
            auto* bookmarkDialog = window->findChild<QObject*>(QStringLiteral("channelBookmarkDialog"));
            auto* bookmarkTitle = bookmarkDialog ? bookmarkDialog->findChild<QQuickItem*>("bookmarkTitleField") : nullptr;
            const QVariant bookmarkEntry = QVariantMap{{"display_name", "Link A"}, {"emoji", "eyes"}, {"type", "link"}};
            if (!bookmarkTitle || !QMetaObject::invokeMethod(bookmarkDialog, "edit", Q_ARG(QVariant, bookmarkEntry))
                || !waitFor([&] { return bookmarkDialog->property("opened").toBool(); })
                || bookmarkTitle->property("emoji").toString() != QStringLiteral("eyes")) {
                qWarning("Bookmark smoke: missing combined title and emoji field");
                app.exit(1);
                return;
            }
            bookmarkTitle->setProperty("text", QStringLiteral("Link B"));
            bookmarkTitle->setProperty("choosingEmoji", true);
            if (!waitFor([&] { return bookmarkTitle->findChild<QQuickItem*>("fieldEmojiPicker") != nullptr; })
                || !pressBack() || !waitFor([&] { return !bookmarkTitle->property("choosingEmoji").toBool(); })
                || !bookmarkDialog->property("opened").toBool()
                || bookmarkTitle->property("text").toString() != QStringLiteral("Link B")
                || bookmarkTitle->property("emoji").toString() != QStringLiteral("eyes")
                || !pressBack() || !waitFor([&] { return !bookmarkDialog->property("visible").toBool(); })) {
                qWarning("Bookmark smoke: picker Back must preserve title, emoji and editor");
                app.exit(1);
                return;
            }
            // All public channel menu actions use a consistently sized icon.
            for (const auto* name : {"searchMessagesAction", "newConversationAction",
                                     "newChannelAction", "browsePublicChannelsAction", "addTeamAction",
                                     "userGroupsAction", "applicationSettingsAction",
                                     "updatesAction", "aboutAction", "myProfileAction", "myStatusAction"}) {
                auto* action = window->findChild<QObject*>(QString::fromLatin1(name));
                if (!action || QQmlProperty::read(action, QStringLiteral("icon.source")).toUrl().isEmpty()
                    || QQmlProperty::read(action, QStringLiteral("icon.width")).toInt() != 22) {
                    qWarning() << "Channels smoke: missing menu icon" << name;
                    app.exit(1);
                    return;
                }
            }
            auto* about = window->findChild<QObject*>(QStringLiteral("mobileAboutPopup"));
            auto* version = window->findChild<QQuickItem*>(QStringLiteral("aboutVersionButton"));
            auto* probe = window->findChild<QQuickItem*>(QStringLiteral("aboutRtcProbeButton"));
            if (!about || !version || !probe
                || !QMetaObject::invokeMethod(aboutAction, "triggered")
                || !waitFor([&] { return about->property("opened").toBool(); })
                || about->property("diagnosticsUnlocked").toBool() || probe->isVisible()) {
                qWarning("About smoke: diagnostics must start locked");
                app.exit(1);
                return;
            }
            for (int tap = 1; tap <= 7; ++tap) {
                if (!QMetaObject::invokeMethod(version, "clicked")
                    || about->property("diagnosticsUnlocked").toBool() != (tap == 7)) {
                    qWarning("About smoke: diagnostics unlock threshold");
                    app.exit(1);
                    return;
                }
            }
            if (!pressBack() || !waitFor([&] { return !about->property("visible").toBool(); })) {
                qWarning("About smoke: Back must close About");
                app.exit(1);
                return;
            }
            // Test actual result membership, not just opening the header field.
            const auto searchTeamId = QStringLiteral("live-filter-team");
            auto* searchTeam = storage.addTeam(QJsonObject{{"id", searchTeamId},
                {"name", "live-filter"}, {"display_name", "Live filter"}});
            if (!searchTeam) { app.exit(1); return; }
            const auto firstId = QStringLiteral("live-filter-first");
            const auto secondId = QStringLiteral("live-filter-second");
            const auto firstLabel = fire + QStringLiteral(" First project");
            if (!storage.addTeamChannel(*searchTeam, QJsonObject{{"id", firstId}, {"type", "O"},
                    {"team_id", searchTeamId}, {"name", "first"}, {"display_name", firstLabel}})
                || !storage.addTeamChannel(*searchTeam, QJsonObject{{"id", secondId}, {"type", "P"},
                    {"team_id", searchTeamId}, {"name", "second"}, {"display_name", "Second project"}})) {
                app.exit(1);
                return;
            }
            Mattermost::SidebarCategory channels;
            channels.id = QStringLiteral("live-filter-channels");
            channels.teamId = searchTeamId;
            channels.type = QStringLiteral("channels");
            channels.displayName = QStringLiteral("Channels");
            channels.channelIds = {firstId, secondId};
            Mattermost::SidebarCategory directs;
            directs.id = QStringLiteral("live-filter-directs");
            directs.teamId = searchTeamId;
            directs.type = QStringLiteral("direct_messages");
            directs.displayName = QStringLiteral("Direct messages");
            directs.channelIds = {QStringLiteral("smoke-one"), QStringLiteral("smoke-two")};
            Mattermost::SidebarTeamState searchState;
            searchState.order = {channels.id, directs.id};
            searchState.categories.insert(channels.id, channels);
            searchState.categories.insert(directs.id, directs);
            account->conversations().applyLocalTeamState(searchTeamId, searchState);
            const auto containsRow = [&](const QString& id) {
                const auto* model = controller.sidebar();
                const auto find = [&](auto&& self, const QModelIndex& parent) -> bool {
                    for (int i = 0; i < model->rowCount(parent); ++i) {
                        const auto index = model->index(i, 0, parent);
                        if (index.data(Mattermost::SidebarItem::IdRole).toString() == id || self(self, index))
                            return true;
                    }
                    return false;
                };
                return find(find, controller.sidebarTeamRootIndex());
            };
            if (!waitFor([&] { return controller.sidebarTeamRootIndex().isValid()
                    && containsRow(firstId) && containsRow(secondId); })) {
                qWarning("Channel filter smoke: fixture rows not visible");
                app.exit(1);
                return;
            }
            auto* sidebarProxy = qobject_cast<QSortFilterProxyModel*>(controller.sidebar());
            if (!sidebarProxy) { app.exit(1); return; }
            const auto teamRoot = controller.sidebarTeamRootIndex();
            const QPersistentModelIndex retainedTeam(sidebarProxy->mapToSource(teamRoot));
            {
                QModelIndex category;
                for (int i = 0; i < sidebarProxy->rowCount(teamRoot); ++i) {
                    const auto index = sidebarProxy->index(i, 0, teamRoot);
                    if (index.data(Mattermost::SidebarItem::IdRole).toString() == channels.id)
                        category = index;
                }
                if (!category.isValid()) { app.exit(1); return; }
                auto* source = sidebarProxy->sourceModel();
                const QPersistentModelIndex retained(source->index(0, 0, sidebarProxy->mapToSource(category)));
                // The offline override differs from the incoming server value.
                controller.setCategoryCollapsed(category, true);
                QSignalSpy roles(source, &QAbstractItemModel::dataChanged);
                QSignalSpy teamChanges(&controller, &Mattermost::MobileController::sidebarTeamChanged);
                QSignalSpy moves(source, &QAbstractItemModel::rowsMoved);
                controller.restoreWorkspaceSelection();
                if (!retained.isValid() || !roles.isEmpty() || !teamChanges.isEmpty() || !moves.isEmpty()
                    || !category.data(Mattermost::SidebarItem::CategoryCollapsedRole).toBool()) {
                    qWarning("Sidebar refresh changed an identical snapshot or its local collapse override");
                    app.exit(1);
                    return;
                }
                controller.setCategoryCollapsed(category, false);
            }
            if (!headerActions || !headerActions->isVisible() || !searchAction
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
            const auto findEmojiChannel = [&](auto&& self, QQuickItem* visual) -> QQuickItem* {
                if (!visual) return nullptr;
                if (visual->objectName() == QStringLiteral("sidebarEntryLabel")
                    && visual->property("plainName").toString() == firstLabel)
                    return visual;
                for (auto* child : visual->childItems())
                    if (auto* found = self(self, child)) return found;
                return nullptr;
            };
            if (!waitFor([&] {
                auto* currentPage = loader->property("item").value<QObject*>();
                auto* currentTree = currentPage
                    ? currentPage->findChild<QQuickItem*>(QStringLiteral("mobileChannelTree")) : nullptr;
                auto* label = findEmojiChannel(findEmojiChannel, currentTree);
                return containsRow(firstId) && !containsRow(secondId) && label
                    && label->isVisible() && label->width() > 0 && label->height() > 0
                    && label->height() <= 32 && label->property("text").toString().contains(QStringLiteral("<img"));
            })
                || !filter->setProperty("text", QStringLiteral(" SECOND "))
                || !waitFor([&] { return !containsRow(firstId) && containsRow(secondId); })
                || !filter->setProperty("text", QStringLiteral("nonexistent-filter-xyz"))
                || !waitFor([&] { return controller.sidebarTeamRootIndex().isValid()
                    && !containsRow(firstId) && !containsRow(secondId)
                    && !containsRow(channels.id) && !containsRow(directs.id); })
                || !filter->setProperty("text", QStringLiteral("first"))
                || !waitFor([&] { return containsRow(firstId) && !containsRow(secondId); })) {
                qWarning("Channel filter smoke: live typing, case-insensitive match or empty categories failed");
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
            if (!waitFor([&] { return containsRow(firstId) && containsRow(secondId); })) {
                qWarning("Channel filter smoke: clearing search must restore the full sidebar");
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
                || !filterButton->isVisible() || !headerActions->isVisible()
                || account->conversations().conversationSearchActive()
                || window->property("teamTitleVisible").toBool()
                || !QMetaObject::invokeMethod(filterButton, "clicked")
                || !filter->setProperty("text", QStringLiteral("no-match-in-activity"))) {
                qWarning("Sidebar filter smoke: switching to Activity must reset search and keep both actions");
                app.exit(1);
                return;
            }
            controller.setQueueMode(0);
            if (filter->isVisible() || !filter->property("text").toString().isEmpty()
                || !headerActions->isVisible() || !filterButton->isVisible()
                || !QMetaObject::invokeMethod(searchAction, "triggered")
                || controller.collection()->property("mode").toInt() != 4
                || headerActions->isVisible()) {
                qWarning("Channel header menu smoke: missing actions, filter or search routing");
                app.exit(1);
                return;
            }
            controller.back();
            storage.eraseTeam(searchTeamId);
            controller.restoreWorkspaceSelection();
            if (retainedTeam.isValid() || controller.sidebarTeamCount() || !controller.sidebarEmpty()) {
                qWarning("Sidebar refresh retained a removed top-level team");
                app.exit(1);
                return;
            }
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
            // The fixed search field must remain below the viewport and above
            // the simulated Android IME, including an already resized window.
            for (const auto& pair : {
                     qMakePair(QStringLiteral("directoryPopup"), QStringLiteral("directoryBottomFilter")),
                     qMakePair(QStringLiteral("userPickerPopup"), QStringLiteral("userPickerBottomFilter")),
                     qMakePair(QStringLiteral("userGroupsPopup"), QStringLiteral("groupsBottomFilter"))}) {
                auto* directory = window->findChild<QObject*>(pair.first);
                if (!directory || !QMetaObject::invokeMethod(directory, "open")) {
                    qWarning() << "Directory smoke: could not open" << pair.first;
                    app.exit(1);
                    return;
                }
                auto* content = directory->property("contentItem").value<QQuickItem*>();
                auto* filterField = findVisual(content, pair.second);
                const qreal keyboardTop = mainWindow->height() - 180;
                window->setProperty("keyboardTop", keyboardTop);
                if (!filterField || !waitFor([&] {
                        return filterField->isVisible()
                            && filterField->mapToScene(QPointF(0, filterField->height())).y() <= keyboardTop + 1
                            && content->mapToScene(QPointF(0, content->height())).y() <= keyboardTop + 1;
                    })) {
                    qWarning() << "Directory smoke: filter obscured by IME" << pair.first;
                    app.exit(1);
                    return;
                }
                const int originalHeight = mainWindow->height();
                mainWindow->resize(mainWindow->width(), originalHeight - 180);
                if (!waitFor([&] {
                        return filterField->isVisible()
                            && filterField->mapToScene(QPointF(0, filterField->height())).y() <= keyboardTop + 1
                            && content->mapToScene(QPointF(0, content->height())).y() <= keyboardTop + 1;
                    })) {
                    qWarning() << "Directory smoke: resized-window filter obscured" << pair.first;
                    app.exit(1);
                    return;
                }
                window->setProperty("keyboardTop", -1);
                mainWindow->resize(mainWindow->width(), originalHeight);
                QMetaObject::invokeMethod(directory, "close");
                if (!waitFor([&] { return !directory->property("visible").toBool(); })) {
                    app.exit(1);
                    return;
                }
            }
            auto* settingsAction = window->findChild<QObject*>(QStringLiteral("applicationSettingsAction"));
            auto* settingsPopup = window->findChild<QObject*>(QStringLiteral("applicationSettingsPopup"));
            auto* form = qobject_cast<SettingsForm::Form*>(window->property("settingsForm").value<QObject*>());
            const auto originalFont = Mattermost::MLOptions::instance()->value<QString>(CHAT_FONT);
            const QString schemeKey = QString::fromLatin1(APPEARANCE_SCHEME);
            const auto originalScheme = Mattermost::MLOptions::instance()->value<QString>(schemeKey, QStringLiteral("default"));
            auto previewFont = app.font();
            previewFont.setPointSize(21);
            if (!settingsAction || !settingsPopup || !form
                || !QMetaObject::invokeMethod(settingsAction, "triggered")
                || !waitFor([&] { return topBackLayer() == settingsPopup; })
                || !settingsPopup->property("currentPage").toString().isEmpty()) {
                qWarning("Settings smoke: menu routing or appearance selection failed");
                app.exit(1);
                return;
            }
            auto* settingsContent = settingsPopup->property("contentItem").value<QQuickItem*>();
            settingsPopup->setProperty("currentPage", QStringLiteral("sidebar"));
            const auto& setting = ActivitySettings[0];
            if (!waitFor([&] {
                    auto* spin = findVisual(settingsContent, QString::fromLatin1(setting.priority));
                    auto* check = findVisual(settingsContent, QString::fromLatin1(setting.enabled));
                    return spin && check && spin->isVisible() && check->isVisible()
                        && spin->width() > 0 && check->isEnabled()
                        && spin->isEnabled()
                        && spin->mapToItem(settingsContent, QPointF(spin->width(), 0)).x()
                            <= check->mapToItem(settingsContent, QPointF()).x();
                })) {
                qWarning("Activity priority controls are missing or overlap");
                app.exit(1);
                return;
            }
            settingsPopup->setProperty("currentPage", QString());
            QQuickItem* appearanceSection = nullptr;
            if (!waitFor([&] {
                    appearanceSection = findVisual(settingsContent, QStringLiteral("settingsSection_appearance"));
                    return appearanceSection && appearanceSection->isVisible();
                }) || !QMetaObject::invokeMethod(appearanceSection, "clicked")
                || settingsPopup->property("currentPage").toString() != QStringLiteral("appearance")) {
                qWarning("Settings smoke: section list routing failed");
                app.exit(1);
                return;
            }
            // Loader/Repeater delegates need not be QObject children of the
            // Popup. Search its actual visual content tree instead.
            const std::function<QQuickItem*(QQuickItem*)> fontButton = [&](QQuickItem* item) -> QQuickItem* {
                if (!item)
                    return nullptr;
                if (item->objectName() == QStringLiteral("chatFontButton"))
                    return item;
                for (auto* child : item->childItems())
                    if (auto* found = fontButton(child))
                        return found;
                return nullptr;
            };
            if (!waitFor([&] {
                    return fontButton(settingsPopup->property("contentItem").value<QQuickItem*>());
                })) {
                qWarning("Settings smoke: appearance font control missing");
                app.exit(1);
                return;
            }
            for (const auto& scheme : {QStringLiteral("light"), QStringLiteral("dark")}) {
                const auto expected = Mattermost::AppearancePalette::forScheme(scheme);
                if (!form->setValue(schemeKey, scheme)
                    || !waitFor([&] { return window->property("color").value<QColor>() == expected.window
                        && window->property("darkAppearance").toBool() == (scheme == QLatin1String("dark")); })
                    || Mattermost::MLOptions::instance()->value<QString>(schemeKey) != scheme) {
                    qWarning("Settings smoke: manual scheme preview failed");
                    app.exit(1);
                    return;
                }
            }
            if (!form->setValue(QString::fromLatin1(CHAT_FONT), previewFont.toString())
                || Mattermost::MLOptions::instance()->value<QString>(CHAT_FONT) != previewFont.toString()) {
                qWarning("Settings smoke: font preview not persisted");
                app.exit(1);
                return;
            }
            if (!pressBack() || topBackLayer() != settingsPopup
                || !settingsPopup->property("currentPage").toString().isEmpty()
                || Mattermost::MLOptions::instance()->value<QString>(CHAT_FONT) != previewFont.toString()) {
                qWarning("Settings smoke: section Back discarded the editing session");
                app.exit(1);
                return;
            }
            if (!pressBack() || !waitFor([&] {
                    return topBackLayer() != settingsPopup
                        && Mattermost::MLOptions::instance()->value<QString>(CHAT_FONT) == originalFont
                        && Mattermost::MLOptions::instance()->value<QString>(schemeKey) == originalScheme
                        && window->property("color").value<QColor>() == Mattermost::AppearancePalette::forScheme(originalScheme).window;
                })) {
                qWarning("Settings smoke: Back did not restore font preview");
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
            QVariantList manyCategories;
            for (int i = 0; i < 40; ++i)
                manyCategories.append(QVariantMap{{"id", QString::number(i)},
                    {"label", QStringLiteral("Category %1").arg(i)}, {"current", i == 0}});
            auto* categoryScroll = category->findChild<QQuickItem*>(QStringLiteral("sidebarCategoryBodyScroll"));
            auto* categoryFooter = category->findChild<QQuickItem*>(QStringLiteral("sidebarCategoryFooter"));
            auto* moveCategory = category->findChild<QObject*>(QStringLiteral("sidebarMoveCategoryAction"));
            if (!categoryScroll || !categoryFooter || !moveCategory
                || !category->setProperty("target", QVariantMap{{"channel", "contact"}, {"label", "Contact"}})
                || !category->setProperty("categories", manyCategories)
                || !QMetaObject::invokeMethod(category, "open")
                || !waitFor([&] { return topBackLayer() == category; })
                || !QMetaObject::invokeMethod(moveCategory, "clicked")
                || !waitFor([&] {
                    return category->property("mode").toString() == QStringLiteral("move")
                        && categoryScroll->height() > 0
                        && categoryScroll->property("contentHeight").toReal() > categoryScroll->height()
                        && category->property("height").toReal() <= mainWindow->height()
                        && categoryFooter->isVisible()
                        && categoryFooter->mapToScene(QPointF(0, categoryFooter->height())).y() <= mainWindow->height();
                })
                || !pressBack() || topBackLayer() != category
                || !category->property("mode").toString().isEmpty()
                || !category->setProperty("mode", QStringLiteral("rename"))
                || !pressBack() || topBackLayer() != category
                || !category->property("mode").toString().isEmpty()
                || !pressBack() || !waitFor([&] { return topBackLayer() == join; })) {
                qWarning("Back smoke: category overflow, substep or underlying popup restoration failed");
                app.exit(1);
                return;
            }
            category->setProperty("target", QVariantMap{});
            category->setProperty("categories", QVariantList{});
            auto* answersEdit = newPoll->findChild<QQuickItem*>(QStringLiteral("pollAnswersEdit"));
            auto* voteChoices = newPoll->findChild<QQuickItem*>(QStringLiteral("pollMaximumVotes"));
            if (!QMetaObject::invokeMethod(newPoll, "open")
                || !waitFor([&] { return topBackLayer() == newPoll; })
                || !answersEdit || !voteChoices
                || !answersEdit->property("background").value<QObject*>()
                || !answersEdit->setProperty("text", QStringLiteral("First\nSecond\n\nThird\nFourth"))
                || !waitFor([&] { return voteChoices->property("count").toInt() == 5; })
                || !voteChoices->setProperty("currentIndex", 3)
                || !QMetaObject::invokeMethod(voteChoices, "activated", Q_ARG(int, 3))
                || newPoll->property("maximumVotes").toInt() != 3
                || !answersEdit->setProperty("text", QStringLiteral("First\nSecond"))
                || !waitFor([&] { return voteChoices->property("count").toInt() == 3
                    && voteChoices->property("currentIndex").toInt() == 2
                    && newPoll->property("maximumVotes").toInt() == 2; })
                || !voteChoices->setProperty("currentIndex", 0)
                || !QMetaObject::invokeMethod(voteChoices, "activated", Q_ARG(int, 0))
                || newPoll->property("maximumVotes").toInt() != 0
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
            const auto flatChatAction = [chatPage](const char* name, const char* glyph) {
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
                || !flatChatAction("composerAttachButton", "paperclip.svg")
                || !flatChatAction("composerEmojiButton", "emoji.svg")
                || !flatChatAction("composerSendButton", "voice-microphone.svg")) {
                qWarning("Composer smoke: unexpected formatting toolbar or flat shared icons missing");
                app.exit(1);
                return;
            }
            // The offscreen platform has no native keyboard. Simulate only
            // its visibility input; exercise the actual QML focus binding.
            auto* composer = editor();
            auto* chatItem = qobject_cast<QQuickItem*>(chatPage);
            auto* timelineViewport = findVisual(chatItem, QStringLiteral("mobileTimelineViewport"));
            if (!timelineViewport || timelineViewport->property("maximumFlickVelocity").toReal() != 10000
                || timelineViewport->property("flickDeceleration").toReal() != 1000) {
                qWarning("Timeline smoke: unexpected touch scroll policy");
                app.exit(1);
                return;
            }
            if (!composer || !chatItem) {
                app.exit(1);
                return;
            }
            // The offline fixture has no bookmarks. Exercise the real row in both layouts.
            auto* bookmarkBar = findVisual(chatItem, QStringLiteral("channelBookmarkBar"));
            if (!bookmarkBar || bookmarkBar->isVisible() || !waitFor([&] { return timelineViewport->height() > 44; })) {
                qWarning("Bookmark smoke: expected a hidden channel bar");
                app.exit(1);
                return;
            }
            const auto heightWithoutBookmarks = timelineViewport->height();
            auto* bookmarks = findVisual(bookmarkBar, QStringLiteral("channelBookmarkList"));
            if (!bookmarks || !flatChatAction("channelBookmarkAdd", "add.svg")) {
                qWarning("Bookmark smoke: missing list or flat add action");
                app.exit(1);
                return;
            }
            bookmarkBar->setVisible(true);
            bookmarks->setProperty("model", QVariantList{QVariantMap{
                {"id", "note"}, {"type", "file"}, {"display_name", "Note A"}}});
            const bool oneRow = waitFor([&] {
                auto* button = findVisual(bookmarks, QStringLiteral("channelBookmarkButton"));
                auto* icon = findVisual(bookmarks, QStringLiteral("channelBookmarkIcon"));
                return bookmarkBar->height() == 44 && qAbs(timelineViewport->height() + 44 - heightWithoutBookmarks) <= 1
                    && button && icon && icon->isVisible() && icon->width() > 0
                    && icon->property("source").toUrl().path().startsWith(QStringLiteral("/file/"))
                    && QQmlProperty::read(button, QStringLiteral("background.color")).value<QColor>() == QColor(Qt::transparent);
            });
            bookmarks->setProperty("model", QVariantList{});
            bookmarkBar->setVisible(false);
            if (!oneRow || !waitFor([&] { return qAbs(timelineViewport->height() - heightWithoutBookmarks) <= 1; })) {
                qWarning("Bookmark smoke: bar must consume exactly one row of chat history");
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
            // Offscreen has no keyboard to finalize a synthetic preedit. A single
            // composing word must select Send, but must not submit a partial draft.
            {
                auto* send = chatPage->findChild<QQuickItem*>(QStringLiteral("composerSendButton"));
                const QVariant destination = composer->property("loadedDestination");
                const auto ready = [&](bool expected) {
                    QVariant result;
                    return QMetaObject::invokeMethod(composer, "prepareSubmission",
                               Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, destination))
                        && result.isValid() && result.toBool() == expected;
                };
                const auto word = QStringLiteral("final");
                QInputMethodEvent composing(word, {});
                QCoreApplication::sendEvent(composer, &composing);
                if (!send || !send->property("hasContent").toBool()
                    || composer->property("preeditText").toString() != word || !ready(false)) {
                    qWarning("Composer smoke: uncommitted word must not be sent or start recording");
                    app.exit(1);
                    return;
                }
                QInputMethodEvent commit;
                commit.setCommitString(word);
                QCoreApplication::sendEvent(composer, &commit);
                if (!ready(true) || !verifyEditor(QStringLiteral("smoke-one"), word)) {
                    qWarning("Composer smoke: a committed single word must be ready to send");
                    app.exit(1);
                    return;
                }
                const auto prefix = QStringLiteral("first ");
                composer->setProperty("text", prefix);
                composer->setProperty("cursorPosition", int(prefix.size()));
                QInputMethodEvent tail(word, {});
                QCoreApplication::sendEvent(composer, &tail);
                if (!ready(false) || !verifyEditor(QStringLiteral("smoke-one"), prefix)) {
                    qWarning("Composer smoke: the committed prefix alone must not be sent");
                    app.exit(1);
                    return;
                }
                QInputMethodEvent finish;
                finish.setCommitString(word);
                QCoreApplication::sendEvent(composer, &finish);
                if (!ready(true) || !verifyEditor(QStringLiteral("smoke-one"), prefix + word)
                    || !composer->setProperty("text", QString()) || send->property("hasContent").toBool()) {
                    qWarning("Composer smoke: committed word must enter the draft exactly once");
                    app.exit(1);
                    return;
                }
            }
            // Narrow viewports must not stretch the strip or move its menu.
            auto* formatScroll = chatPage->findChild<QQuickItem*>(QStringLiteral("composerFormattingScroll"));
            auto* formatMenuButton = chatPage->findChild<QQuickItem*>(QStringLiteral("composerFormattingMenuButton"));
            auto* formatMenu = chatPage->findChild<QObject*>(QStringLiteral("composerFormattingMenu"));
            const int toolbarTestWidth = mainWindow->width();
            for (const int width : {240, 320, 400}) {
                mainWindow->resize(width, mainWindow->height());
                if (!formatScroll || !formatMenuButton || !formatMenu || !waitFor([&] {
                    return formattingToolbar->isVisible()
                        && qAbs(formattingToolbar->height() - 40) < 1
                        && qAbs(formatScroll->height() - formattingToolbar->height()) < 1
                        && qAbs(formatMenuButton->height() - formattingToolbar->height()) < 1
                        && qAbs(formatMenuButton->x() + formatMenuButton->width() - formattingToolbar->width()) < 1
                        && qAbs(formatScroll->width() - formatMenuButton->x()) < 1
                        && formatScroll->property("contentWidth").toReal() > formatScroll->width();
                })) {
                    qWarning() << "Composer smoke: formatting strip overflows at width" << width;
                    app.exit(1);
                    return;
                }
                const auto end = formatScroll->property("contentWidth").toReal() - formatScroll->width();
                if (!formatScroll->setProperty("contentX", end)
                    || qAbs(formatScroll->property("contentX").toReal() - end) > 1
                    || qAbs(formatMenuButton->x() + formatMenuButton->width() - formattingToolbar->width()) > 1
                    || formatMenu->property("count").toInt() != 12) {
                    qWarning("Composer smoke: formatting scroll or complete menu unavailable");
                    app.exit(1);
                    return;
                }
                formatScroll->setProperty("contentX", 0);
            }
            mainWindow->resize(toolbarTestWidth, mainWindow->height());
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
            // Simulate an edge-to-edge window with an overlapping IME, then
            // an already resized window with the same keyboard boundary.
            // The shell retains the sidebar at its own geometry. Check the
            // active conversation viewport, not the full-height page host.
            auto* pageItem = chatItem;
            if (!pageItem || !pageItem->parentItem()) {
                app.exit(1);
                return;
            }
            const qreal originalBottom = pageItem->mapToScene(QPointF(0, pageItem->height())).y();
            const qreal originalHeight = pageItem->height();
            const auto followKeyboard = [&](int overlap) {
                const qreal top = originalBottom - overlap;
                window->setProperty("keyboardTop", top);
                return waitFor([&] {
                    return qAbs(pageItem->mapToScene(QPointF(0, pageItem->height())).y() - top) < 1
                        && composer->mapToScene(QPointF(0, composer->height())).y() <= top + 1;
                });
            };
            // The system provides intermediate geometry during opening and
            // closing; the view must follow every sample, not animate twice.
            for (const int overlap : {0, 35, 90, 160, 200, 120, 40, 0, 200}) {
                if (!followKeyboard(overlap)) {
                    qWarning() << "Composer smoke: viewport does not follow IME animation" << overlap;
                    app.exit(1);
                    return;
                }
            }
            const int fullHeight = mainWindow->height();
            mainWindow->resize(mainWindow->width(), fullHeight - 200);
            if (!waitFor([&] {
                return qAbs(pageItem->height() - (originalHeight - 200)) < 1;
            })) {
                qWarning("Composer smoke: IME inset applied twice");
                app.exit(1);
                return;
            }
            window->setProperty("keyboardTop", -1);
            mainWindow->resize(mainWindow->width(), fullHeight);
            if (!waitFor([&] { return qAbs(pageItem->height() - originalHeight) < 1; })) {
                qWarning("Composer smoke: keyboard dismissal did not restore viewport");
                app.exit(1);
                return;
            }
            // A channel-to-thread round trip keeps the actual bounded
            // presentation, not just a bookmark or a set of cached bodies.
            {
                auto* parentModel = qobject_cast<Mattermost::TimelineModel*>(controller.channelTimeline());
                auto* threadModel = qobject_cast<Mattermost::TimelineModel*>(controller.threadTimeline());
                const QPointer<Mattermost::AbstractPostSource> parentSource(parentModel ? parentModel->source() : nullptr);
                if (!parentSource || !threadModel || threadModel->source()) {
                    qWarning("Thread return smoke: missing parent model or unexpected retained thread");
                    app.exit(1);
                    return;
                }
                controller.cancelViewportRestore();
                parentModel->jumpToEnd();
                const auto addLiveRoot = [&](int n) {
                    const auto id = QStringLiteral("retained-timeline-%1").arg(n);
                    auto* post = queueChannel->addPost(QJsonObject{{"id", id}, {"channel_id", "smoke-one"},
                        {"user_id", "smoke-user"}, {"message", QStringLiteral("A synthetic message.\n").repeated(16)},
                        {"create_at", 3000 + n * 100}, {"reply_count", n == 4 ? 1 : 0}});
                    if (post) emit queueChannel->onNewPost(*post);
                    return post && parentSource->indexOfPost(id) >= 0;
                };
                for (int n = 0; n < 9; ++n) {
                    if (!addLiveRoot(n)) {
                        qWarning() << "Thread return smoke: synthetic root did not reach active source" << n;
                        app.exit(1);
                        return;
                    }
                }
                if (!waitFor([&] { return parentModel->extent() > timelineViewport->height() + 200
                        && parentModel->rowCount() > 0; })) {
                    qWarning() << "Thread return smoke: insufficient channel rows"
                               << parentModel->extent() << timelineViewport->height()
                               << parentModel->rowCount() << parentSource->itemCount();
                    app.exit(1);
                    return;
                }
                QTest::qWait(80); // allow the initial height batch to commit
                QString retainedRoot = QStringLiteral("retained-timeline-8");
                const std::function<QQuickItem*(QQuickItem*)> findRoot =
                    [&](QQuickItem* item) -> QQuickItem* {
                        if (!item) return nullptr;
                        if (item->property("rowKey").toString() == retainedRoot) return item;
                        for (auto* child : item->childItems())
                            if (auto* found = findRoot(child)) return found;
                        return nullptr;
                    };
                // A fling into older history must keep the measured tail
                // delegate alive but exclude its subtree from painting.
                QPointer<QQuickItem> tail = findRoot(timelineViewport);
                const auto bubble = [&]() { return tail ? tail->property("item").value<QQuickItem*>() : nullptr; };
                QPointer<QQuickItem> tailBubble = bubble();
                if (!tailBubble || tail->opacity() != 1 || tail->height() <= 0
                    || !QMetaObject::invokeMethod(timelineViewport, "flick",
                        Q_ARG(qreal, 0.0), Q_ARG(qreal, 4200.0))
                    || !waitFor([&] { return tail && tail->opacity() == 0; })
                    || bubble() != tailBubble || tail->height() <= 0) {
                    qWarning("Timeline smoke: distant tail was not buffered with its measured bubble");
                    app.exit(1);
                    return;
                }
                parentModel->jumpToEnd();
                if (!waitFor([&] { return tail && tail->opacity() == 1 && bubble() == tailBubble
                        && !timelineViewport->property("moving").toBool(); })) {
                    qWarning("Timeline smoke: returning to tail lost its bubble");
                    app.exit(1);
                    return;
                }
                QTest::qWait(80);
                retainedRoot.clear();
                const qreal targetOffset = qMax<qreal>(1, parentModel->extent() - timelineViewport->height() - 120);
                const auto shift = timelineViewport->property("coordinateShift").toReal();
                if (!timelineViewport->setProperty("contentY", targetOffset - shift)
                    || !waitFor([&] { return !parentModel->atTail() && parentModel->viewportOffset() > 0; })) {
                    qWarning() << "Thread return smoke: could not establish a scrolled channel viewport"
                               << parentModel->viewportOffset() << targetOffset
                               << timelineViewport->property("contentY") << timelineViewport->property("contentHeight")
                               << parentModel->atTail();
                    app.exit(1);
                    return;
                }
                if (!waitFor([&] {
                    const auto keys = parentModel->residentPostKeysBetween(parentModel->viewportOffset(),
                        parentModel->viewportOffset() + timelineViewport->height());
                    for (const auto& key : keys)
                        if (key.startsWith(QStringLiteral("retained-timeline-"))) {
                            retainedRoot = key;
                            return true;
                        }
                    return false;
                })) {
                    qWarning("Thread return smoke: no measured synthetic root in visible viewport");
                    app.exit(1);
                    return;
                }
                if (!waitFor([&] { return findRoot(timelineViewport) != nullptr; })) {
                    qWarning("Thread return smoke: root delegate unavailable");
                    app.exit(1);
                    return;
                }
                // Allow queued height hints to commit before capturing the
                // scroll anchor; no physical gesture is in progress.
                QTest::qWait(80);
                const QPointer<QQuickItem> originalViewport(timelineViewport);
                const QPointer<QQuickItem> originalBubble(findRoot(timelineViewport));
                const auto originalOffset = parentModel->viewportOffset();
                QSignalSpy resets(parentModel, &QAbstractItemModel::modelReset);
                controller.openThread(retainedRoot);
                const QPointer<Mattermost::AbstractPostSource> threadSource(threadModel->source());
                if (!threadSource || controller.timeline() != threadModel || !originalViewport
                    || !originalBubble || originalViewport->isVisible()
                    || originalViewport->property("observeReads").toBool()
                    || parentModel->source() != parentSource.data()
                    || resets.count() != 0
                    || !waitFor([&] { return findVisual(chatItem, QStringLiteral("mobileTimelineViewport"))
                        && findVisual(chatItem, QStringLiteral("mobileTimelineViewport")) != originalViewport.data(); })) {
                    qWarning("Thread return smoke: parent was rebuilt or stayed active");
                    app.exit(1);
                    return;
                }
                // A channel update while the thread is visible is still
                // applied to the retained source; it must not acknowledge it.
                if (!addLiveRoot(9)
                    || parentSource->indexOfPost(QStringLiteral("retained-timeline-9")) < 0) {
                    qWarning("Thread return smoke: retained channel missed a live root");
                    app.exit(1);
                    return;
                }
                controller.back();
                if (!waitFor([&] { return controller.rootId().isEmpty() && originalViewport
                        && originalViewport->isVisible() && originalBubble
                        && findRoot(originalViewport) == originalBubble.data()
                        && qAbs(parentModel->viewportOffset() - originalOffset) <= 2; })
                    || controller.timeline() != parentModel || parentModel->source() != parentSource.data()
                    || resets.count() != 0 || threadSource || threadModel->rowCount() != 0
                    || loader->property("item").value<QObject*>() != chatPage || editor() != composer) {
                    qWarning("Thread return smoke: viewport, delegate, offset or composer was not preserved");
                    app.exit(1);
                    return;
                }

                // Unlike Back, tapping the title must center this root in the
                // channel even when automatic post navigation would reopen it.
                retainedRoot = QStringLiteral("retained-timeline-4");
                controller.openThread(retainedRoot);
                if (!waitFor([&] { return controller.rootId() == retainedRoot
                        && navigationTitle->property("threadLink").toBool(); })) {
                    qWarning("Thread header smoke: missing channel link");
                    app.exit(1);
                    return;
                }
                const QPoint titlePoint = navigationTitle->mapToScene(
                    QPointF(navigationTitle->width() / 2, navigationTitle->height() / 2)).toPoint();
                auto titleTouch = QTest::touchEvent(windowGuard.data(), QTest::createTouchDevice(), false);
                titleTouch.press(0, titlePoint).commit();
                titleTouch.release(0, titlePoint).commit();
                if (!waitFor([&] {
                    const auto anchor = parentModel->viewportBookmark();
                    return controller.rootId().isEmpty() && controller.channelId() == QStringLiteral("smoke-one")
                        && !navigationTitle->property("threadLink").toBool()
                        && originalViewport && originalViewport->isVisible() && findRoot(originalViewport)
                        && anchor && anchor->postId == retainedRoot
                        && qAbs(anchor->fraction * originalViewport->height()) <= 2;
                }) || parentModel->source() != parentSource.data() || resets.count() != 0) {
                    qWarning("Thread header smoke: title tap did not center the root in the retained channel");
                    app.exit(1);
                    return;
                }
            }
            const auto firstContext = controller.composerDraft().value("context").toString();
            if (controller.personalConversation()) {
                qWarning("Personal swipe smoke: ordinary channel must not enable personal deletion");
                app.exit(1);
                return;
            }
            // The edit affordance is part of the ordinary composer, not a
            // second text editor. It must not appear without an active edit.
            auto* editBanner = chatPage->findChild<QQuickItem*>(QStringLiteral("composerPostEditBanner"));
            if (!editBanner || editBanner->isVisible() || controller.cancelPostEdit()
                || controller.composerDraft().value("context").toString() != firstContext) {
                qWarning("Composer smoke: inactive edit mode must not change the ordinary draft");
                app.exit(1);
                return;
            }
            // Use real retained posts and the existing draft service. Quote
            // decoration must not consume the history's stretch allocation.
            auto* quoteChannel = storage.getChannelById(QStringLiteral("smoke-one"));
            auto* quotePreview = chatPage->findChild<QQuickItem*>(QStringLiteral("composerQuotePreview"));
            auto* quoteText = chatPage->findChild<QQuickItem*>(QStringLiteral("composerQuoteText"));
            auto* quoteMore = chatPage->findChild<QQuickItem*>(QStringLiteral("composerQuoteMore"));
            auto* quoteRemove = chatPage->findChild<QQuickItem*>(QStringLiteral("composerQuoteRemove"));
            auto* quoteScroll = chatPage->findChild<QQuickItem*>(QStringLiteral("composerQuoteScroll"));
            if (!quoteChannel || !quotePreview || !quoteText || !quoteMore || !quoteRemove || !quoteScroll) {
                app.exit(1);
                return;
            }
            const auto addQuote = [&](const QString& id, const QString& body) {
                return quoteChannel->addPost(QJsonObject{{"id", id}, {"channel_id", "smoke-one"},
                    {"user_id", "smoke-user"}, {"message", body}, {"create_at", 1000}});
            };
            const QString shortId = QStringLiteral("quote-short");
            const QString longId = QStringLiteral("quote-long");
            if (!addQuote(shortId, QStringLiteral("Pp"))
                || !addQuote(longId, QStringLiteral("First line\nSecond line\nThird line\nFourth line\nFifth line\n").repeated(8))) {
                app.exit(1);
                return;
            }
            const auto selectQuote = [&](const QString& id) {
                account->drafts().updateDraft(QStringLiteral("smoke-one"), {}, QStringLiteral("quote smoke"), id);
                return waitFor([&] { return quotePreview->isVisible()
                    && quotePreview->property("quoteId").toString() == id; });
            };
            // Text and visible bindings update before the deferred Quick
            // layout pass. Check the allocated geometry, not just the
            // new line count, before recording a height for comparison.
            const auto quoteLayoutReady = [&] {
                const auto height = quotePreview->height();
                if (qAbs(height - quotePreview->implicitHeight()) >= 1
                    || quoteScroll->height() <= 0 || quoteText->implicitHeight() <= 0)
                    return false;
                const auto scrollTop = quoteScroll->mapToItem(quotePreview, QPointF()).y();
                const auto scrollBottom = scrollTop + quoteScroll->height();
                if (scrollTop < 0 || scrollBottom > height + 1)
                    return false;
                if (!quoteMore->isVisible())
                    return true;
                const auto moreTop = quoteMore->mapToItem(quotePreview, QPointF()).y();
                return quoteMore->height() > 0 && moreTop >= scrollBottom - 1
                    && moreTop + quoteMore->height() <= height + 1
                    && height >= quoteScroll->height() + quoteMore->height();
            };
            const auto collapsedQuoteReady = [&] {
                return !quotePreview->property("expanded").toBool()
                    && quoteText->property("lineCount").toInt() == 3
                    && quoteMore->isVisible() && quotePreview->height() <= 130
                    && qAbs(quoteScroll->height() - quoteText->implicitHeight()) < 1
                    && quoteLayoutReady();
            };
            window->setProperty("keyboardTop", originalBottom - 200);
            if (!selectQuote(shortId) || !waitFor([&] {
                    return quoteText->property("text").toString() == QStringLiteral("Pp")
                        && quotePreview->height() <= 64 && !quoteMore->isVisible()
                        && quoteLayoutReady();
                }) || !selectQuote(longId) || !waitFor(collapsedQuoteReady)) {
                qWarning() << "Composer smoke: quote preview is not compact or has no overflow affordance"
                           << quotePreview->property("quoteId") << quotePreview->height()
                           << quoteText->property("lineCount") << quoteText->property("implicitHeight")
                           << quoteMore->isVisible() << quoteText->property("truncated");
                app.exit(1);
                return;
            }
            const auto collapsedHeight = quotePreview->height();
            if (!QMetaObject::invokeMethod(quoteMore, "clicked") || !waitFor([&] {
                    return quotePreview->property("expanded").toBool()
                        && quoteText->property("lineCount").toInt() > 3
                        && quoteScroll->property("interactive").toBool()
                        && quotePreview->height() > collapsedHeight && quotePreview->height() <= 230
                        && quoteLayoutReady();
                }) || !QMetaObject::invokeMethod(quoteMore, "clicked") || !waitFor([&] {
                    return collapsedQuoteReady() && qAbs(quotePreview->height() - collapsedHeight) < 1;
                }) || !QMetaObject::invokeMethod(quoteRemove, "clicked") || !waitFor([&] {
                    return !quotePreview->isVisible();
                })) {
                qWarning() << "Composer smoke: quote expansion, collapse or removal failed"
                           << quotePreview->property("expanded") << quotePreview->height()
                           << collapsedHeight << quoteText->property("lineCount")
                           << quotePreview->isVisible();
                app.exit(1);
                return;
            }
            window->setProperty("keyboardTop", -1);
            account->drafts().updateDraft(QStringLiteral("smoke-one"), {}, {}, {});
            // Repeater owns its delegates independently of their visual parent.
            auto* priorityAction = findVisual(chatItem, QStringLiteral("messagePriorityAction"));
            // The popup belongs to the application shell, not the loaded chat page.
            auto* priorityPopup = window->findChild<QObject*>(QStringLiteral("messagePriorityPopup"));
            const bool priorityAccepted = controller.setComposerPriority(firstContext, QStringLiteral("urgent"), true, true);
            if (!priorityAction || !priorityPopup || priorityAction->isEnabled()
                || priorityAccepted || !controller.composerPriority().value("value").toString().isEmpty()) {
                qWarning() << "Priority smoke: offline composer must not accept priority mutation"
                           << "action" << bool(priorityAction) << "popup" << bool(priorityPopup)
                           << "enabled" << (priorityAction && priorityAction->isEnabled())
                           << "accepted" << priorityAccepted << controller.composerPriority();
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
            // Native Unicode is never rewritten; only explicitly marked
            // classic glyphs round-trip to the canonical stored shortcode.
            const auto classicContext = controller.composerDraft().value("context").toString();
            const auto classic = controller.composerClassicSmiley(QStringLiteral(":)"), 2, classicContext);
            const auto canonicalClassic = QStringLiteral(":slightly_smiling_face: 🙂 ` :slightly_smiling_face: `");
            const auto classicLoaded = controller.composerClassicLoad(canonicalClassic);
            if (classic.value("glyph").toString() != QStringLiteral("🙂")
                || classicLoaded.value("text").toString() != QStringLiteral("🙂 🙂 ` :slightly_smiling_face: `")
                || controller.composerClassicWireText(classicLoaded.value("text").toString(),
                       classicLoaded.value("marks").toList()) != canonicalClassic
                || !controller.composerClassicSmiley(QStringLiteral("` :)"), 4, classicContext).isEmpty()) {
                qWarning("Composer smoke: classic smiley conversion or round-trip failed");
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
            if (!editor()->setProperty("text", QStringLiteral("foobar"))
                || !QMetaObject::invokeMethod(editor(), "select", Q_ARG(int, 3), Q_ARG(int, 6))
                || !QMetaObject::invokeMethod(editor(), "formatMarkdown", Q_ARG(QVariant, QVariant(QStringLiteral("italic"))))
                || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("foo*bar*"))) {
                qWarning("Composer smoke: italic formatting within a word failed");
                app.exit(1);
                return;
            }
            if (!editor()->setProperty("text", QStringLiteral("  word  with spaces "))
                || !QMetaObject::invokeMethod(editor(), "select", Q_ARG(int, 0), Q_ARG(int, 20))
                || !QMetaObject::invokeMethod(editor(), "formatMarkdown", Q_ARG(QVariant, QVariant(QStringLiteral("italic"))))
                || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("  *word  with spaces* "))) {
                qWarning("Composer smoke: emphasis whitespace boundaries failed");
                app.exit(1);
                return;
            }
            // A large paste must leave the previous draft intact and become a file.
            const auto pasteContext = controller.composerDraft().value("context").toString();
            const auto beforePaste = controller.composerDraft().value("message").toString();
            const QString hugePaste(100000, QLatin1Char('x'));
            if (!controller.attachOversizedPaste(beforePaste, {}, hugePaste, pasteContext)) {
                qWarning("Oversized mobile paste was not attached");
                app.exit(1);
                return;
            }
            const auto pastedPaths = controller.composerDraft().value("attachments").toStringList();
            QFile pastedFile(pastedPaths.isEmpty() ? QString() : pastedPaths.last());
            if (pastedPaths.size() != 1 || !pastedFile.open(QIODevice::ReadOnly)
                || pastedFile.readAll() != hugePaste.toUtf8()
                || controller.composerDraft().value("message").toString() != beforePaste) {
                qWarning("Oversized mobile paste lost text or file content");
                app.exit(1);
                return;
            }
            pastedFile.close();
            controller.removeDraftFile(0, pastedPaths.last(), pasteContext);
            // Preserve the draft expected by the following attachment checks.
            editor()->setProperty("text", QStringLiteral("**bold**"));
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
            // A draft notification can navigate away during import handoff.
            const auto navigateOnImport = QObject::connect(&controller, &Mattermost::MobileController::draftChanged, &app, [&] {
                if (controller.channelId() == QStringLiteral("smoke-one")
                    && !controller.composerDraft().value("attachments").toStringList().isEmpty())
                    controller.openChannel(QStringLiteral("smoke-two"));
            });
            const bool imported = controller.addDraftFiles({QUrl::fromLocalFile(path)}, context)
                && waitFor([&] { return !controller.importingFiles(); });
            QObject::disconnect(navigateOnImport);
            Mattermost::DraftEntry retained;
            if (!imported || controller.channelId() != QStringLiteral("smoke-two")
                || !account->drafts().findDraft(QStringLiteral("smoke-one"), {}, retained)
                || retained.attachmentPaths.size() != 1 || !QFile::exists(retained.attachmentPaths.first())) {
                qWarning("Import handoff lost the original draft attachment");
                app.exit(1);
                return;
            }
            controller.openChannel(QStringLiteral("smoke-one"));
            controller.removeDraftFile(0, retained.attachmentPaths.first(), controller.composerDraft().value("context").toString());
            Mattermost::AttachmentUploadService::removeManagedLocalFile(retained.attachmentPaths.first());
            // Pinned collection must use the existing channel snapshot
            // even offline and return to the owning conversation.
            auto* pinnedChannel = storage.getChannelById(QStringLiteral("smoke-one"));
            if (!pinnedChannel) {
                app.exit(1);
                return;
            }
            pinnedChannel->addPinnedPosts(QJsonArray{QStringLiteral("pin-smoke")}, QJsonObject{
                {"pin-smoke", QJsonObject{{"id", "pin-smoke"}, {"channel_id", "smoke-one"},
                                          {"user_id", "smoke-user"}, {"message", "@smoke-user"}}}});
            controller.openPinnedPosts();
            if (controller.collection()->rowCount() != 1 || !controller.channelId().isEmpty()) {
                qWarning("Pinned collection smoke: missing cached pin");
                app.exit(1);
                return;
            }
            auto* profilePopup = window->findChild<QObject*>(QStringLiteral("userProfilePopup"));
            if (!profilePopup) { app.exit(1); return; }
            controller.openMentionLink(QStringLiteral("smoke-one"), QStringLiteral("mattermost-user:///smoke-user"));
            if (!waitFor([&] { return profilePopup->property("visible").toBool(); })
                || profilePopup->property("account").toString() != QStringLiteral("b")
                || profilePopup->property("user").toString() != QStringLiteral("smoke-user")
                || !controller.copyProfileUsername(QStringLiteral("b"), QStringLiteral("smoke-user"))
                || controller.copyProfileUsername(QStringLiteral("a"), QStringLiteral("smoke-user"))
                || QGuiApplication::clipboard()->text() != QStringLiteral("@smoke-user")
                || !controller.channelId().isEmpty() || !pressBack()
                || !waitFor([&] { return !profilePopup->property("visible").toBool(); })) {
                qWarning("Mention smoke: offline profile link from a collection lost its account or destination");
                app.exit(1);
                return;
            }
            controller.openMentionLink(QStringLiteral("smoke-one"), QStringLiteral("mattermost-user:///smoke-user"));
            if (!waitFor([&] { return profilePopup->property("visible").toBool(); })) {
                app.exit(1);
                return;
            }
            // Check the actual layout at both the ordinary phone size and a narrow
            // viewport with a long valid Mattermost username. The copy target
            // must never overlap the handle or escape its row.
            auto* usernameRow = profilePopup->findChild<QQuickItem*>(QStringLiteral("profileUsernameRow"));
            auto* usernameLabel = profilePopup->findChild<QQuickItem*>(QStringLiteral("profileUsernameLabel"));
            auto* copyButton = profilePopup->findChild<QQuickItem*>(QStringLiteral("profileCopyUsername"));
            auto* presenceLabel = profilePopup->findChild<QQuickItem*>(QStringLiteral("profilePresenceLabel"));
            auto* profileUser = storage.getUserById(QStringLiteral("smoke-user"));
            if (!usernameRow || !usernameLabel || !copyButton || !presenceLabel || !profileUser) {
                qWarning("Profile smoke: missing header controls");
                app.exit(1);
                return;
            }
            const auto headerFits = [&] {
                return usernameRow->width() > 0 && usernameLabel->width() > 0
                    && copyButton->width() >= 44 && usernameLabel->x() >= -0.5
                    && usernameLabel->x() + usernameLabel->width() <= copyButton->x() + 0.5
                    && copyButton->x() + copyButton->width() <= usernameRow->width() + 0.5;
            };
            const auto originalUsername = profileUser->username;
            const auto originalWidth = mainWindow->width();
            const bool normalFits = waitFor(headerFits);
            profileUser->username = QStringLiteral("long.username-12345678");
            emit profileUser->onStatusChanged();
            mainWindow->resize(320, mainWindow->height());
            const bool narrowFits = waitFor([&] {
                return usernameLabel->property("text").toString() == QStringLiteral("@long.username-12345678")
                    && usernameRow->width() < 220 && headerFits();
            });
            mainWindow->resize(originalWidth, mainWindow->height());
            profileUser->username = originalUsername;
            emit profileUser->onStatusChanged();
            if (!normalFits || !narrowFits || !presenceLabel->isVisible()
                || profilePopup->findChild<QObject*>(QStringLiteral("profilePresenceMenu"))) {
                qWarning("Profile smoke: username/copy overlap or editable offline presence");
                app.exit(1);
                return;
            }
            auto* statusRow = profilePopup->findChild<QQuickItem*>(QStringLiteral("profileCustomStatusRow"));
            auto* statusEdit = profilePopup->findChild<QQuickItem*>(QStringLiteral("profileEditCustomStatus"));
            auto* statusClear = profilePopup->findChild<QQuickItem*>(QStringLiteral("profileClearCustomStatus"));
            if (!statusRow || statusEdit || statusClear || statusRow->isVisible() || !pressBack()
                || !waitFor([&] { return !profilePopup->property("visible").toBool(); })) {
                qWarning("Profile smoke: empty self status must be hidden and profile must not contain status editors");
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
            auto* swipeTitle = window->findChild<QQuickItem*>(QStringLiteral("mobileNavigationTitle"));
            const auto firstTitle = controller.historySwipeTitle(true);
            // Exercise the production swipe presentation and its settling
            // animation without depending on host mouse grab timing.
            if (!swipeTitle || window->findChild<QObject*>(QStringLiteral("historyForwardButton"))
                || !controller.canHistoryForward() || firstTitle.isEmpty()
                || !QMetaObject::invokeMethod(swipeTitle, "beginSwipe")
                || !QMetaObject::invokeMethod(swipeTitle, "updateSwipe", Q_ARG(QVariant, -24.0))
                || !QMetaObject::invokeMethod(swipeTitle, "finishSwipe", Q_ARG(QVariant, true))
                || !waitFor([&] { return !swipeTitle->property("swiping").toBool(); })
                || !controller.channelId().isEmpty()
                || !controller.canHistoryForward()
                || !QMetaObject::invokeMethod(swipeTitle, "beginSwipe")
                || !QMetaObject::invokeMethod(swipeTitle, "updateSwipe", Q_ARG(QVariant, -90.0))
                || swipeTitle->property("swipeOffset").toReal() >= -60
                || swipeTitle->property("nextTitle").toString() != firstTitle
                || !QMetaObject::invokeMethod(swipeTitle, "finishSwipe", Q_ARG(QVariant, true))
                || !waitFor([&] { return !swipeTitle->property("swiping").toBool(); })
                || swipeTitle->property("text").toString() != firstTitle
                || !verifyEditor(QStringLiteral("smoke-one"), QStringLiteral("**bold**"))
                || !pressBack() || !controller.channelId().isEmpty()
                || !controller.canHistoryForward()) {
                qWarning("History smoke: parent Back must leave a usable Forward destination");
                app.exit(1);
                return;
            }
            // A normal channel-list activation is a new visit, not a
            // Forward gesture. History alone may restore previous anchors.
            {
                auto* session = runtime.accounts().viewSession(runtime.accounts().activeViewId());
                if (!session) { app.exit(1); return; }
                auto snapshot = session->snapshot();
                auto* timeline = qobject_cast<Mattermost::TimelineModel*>(controller.channelTimeline());
                if (!timeline || snapshot.forward.isEmpty()
                    || snapshot.forward.last().channelId != QStringLiteral("smoke-one")) {
                    qWarning("Channel entry smoke: missing forward chat location");
                    app.exit(1);
                    return;
                }
                auto older = snapshot.forward.last();
                older.postId = QStringLiteral("retained-timeline-4");
                older.viewportAnchor = Mattermost::NavigationTabsModel::ViewportAnchor{older.postId, false, 0};
                snapshot.back.append(older);
                auto& latest = snapshot.forward.last();
                latest.postId = QStringLiteral("retained-timeline-7");
                latest.viewportAnchor = Mattermost::NavigationTabsModel::ViewportAnchor{latest.postId, false, 0};
                const auto latestPost = latest.postId;
                if (!session->restoreSnapshot(snapshot) || !controller.historyForward()
                    || controller.channelId() != QStringLiteral("smoke-one")
                    || !session->currentLocation().viewportAnchor
                    || session->currentLocation().viewportAnchor->postId != latestPost
                    || !pressBack() || !controller.channelId().isEmpty()) {
                    qWarning("Channel entry smoke: chronological Forward did not restore its own anchor");
                    app.exit(1);
                    return;
                }

                // All roots are read, but this channel still has an unread
                // followed-thread reply. A normal tap must open latest and
                // create a new history entry even with older saved anchors.
                account->conversations().markChannelViewedLocally(*queueChannel);
                account->following().markPostUnread(QStringLiteral("smoke-one"), rootId, replyId, 2000);
                const auto* unreadThread = account->following().findEntry(QStringLiteral("smoke-one"), rootId);
                if (!unreadThread || !unreadThread->unreadReplies
                    || account->conversations().channelUnreadMessageCount(*queueChannel, true)
                    || !session->restoreSnapshot(snapshot)) {
                    qWarning("Channel entry smoke: could not seed read roots and unread replies");
                    app.exit(1);
                    return;
                }
                controller.openChannel(QStringLiteral("smoke-one"));
                const auto opened = session->snapshot();
                if (controller.channelId() != QStringLiteral("smoke-one")
                    || opened.current.viewportAnchor || !opened.current.postId.isEmpty()
                    || !opened.forward.isEmpty() || opened.back.size() != snapshot.back.size() + 1
                    || !opened.back.last().sameDestination(snapshot.current)
                    || !waitFor([&] { return timeline->atTail() && !timeline->restoringViewport()
                            && !timeline->unreadCount(); })
                    || !pressBack() || !controller.channelId().isEmpty()) {
                    qWarning("Channel entry smoke: fresh read-channel activation reused history or left the tail");
                    app.exit(1);
                    return;
                }
                // Immediate re-entry after returning from the newest posts
                // is also a fresh visit, never a jump into older history.
                controller.openChannel(QStringLiteral("smoke-one"));
                if (session->currentLocation().viewportAnchor
                    || !waitFor([&] { return timeline->atTail() && !timeline->restoringViewport(); })
                    || !pressBack() || !controller.channelId().isEmpty()) {
                    qWarning("Channel entry smoke: reopening from the list jumped away from newest posts");
                    app.exit(1);
                    return;
                }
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
            controller.openHashtagSearch(QStringLiteral("mattermost-hashtag:/testing"));
            auto* searchCollection = qobject_cast<Mattermost::PostCollectionModel*>(controller.collection());
            if (!searchCollection || searchCollection->searchTerms() != QStringLiteral("#testing")
                || searchCollection->property("mode").toInt() != 4) {
                qWarning("History smoke: hashtag must open a prefilled search");
                app.exit(1);
                return;
            }
            controller.openHashtagSearch(QStringLiteral("mattermost-hashtag:/second"));
            // Search remains one semantic destination: a new query updates
            // its bookmark, rather than creating a second search page.
            if (searchCollection->searchTerms() != QStringLiteral("#second")
                || !controller.historyBack()
                || !verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))
                || !controller.historyForward()
                || searchCollection->searchTerms() != QStringLiteral("#second")
                || !controller.historyBack()
                || !verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))) {
                qWarning("History smoke: successive hashtag search history failed");
                app.exit(1);
                return;
            }
            controller.searchConversation();
            if (!waitFor([&] {
                auto* loader = window->findChild<QObject*>(QStringLiteral("mobilePageLoader"));
                auto* active = loader ? qobject_cast<QQuickItem*>(loader->property("item").value<QObject*>()) : nullptr;
                auto* input = active ? findVisual(active, QStringLiteral("collectionSearchEdit")) : nullptr;
                return input && input->hasActiveFocus() && input->property("text").toString() == searchCollection->searchTerms() + QLatin1Char(' ')
                    && !searchCollection->searchTerms().endsWith(QLatin1Char(' '))
                    && input->property("cursorPosition").toInt() == input->property("text").toString().size();
            })) {
                qWarning("Scoped search smoke: trailing separator or editor focus missing");
                app.exit(1);
                return;
            }
            controller.openCollection(4);
            if (!searchCollection) {
                app.exit(1);
                return;
            }
            searchCollection->search(QStringLiteral("history smoke"));
            QQuickItem* activeCollection = nullptr;
            QQuickItem* favoriteButton = nullptr;
            QQuickItem* searchField = nullptr;
            // The previous Loader item can still exist in the QObject tree
            // until deferred deletion. Exercise only the current visual page.
            if (!waitFor([&] {
                    auto* loader = window->findChild<QObject*>(QStringLiteral("mobilePageLoader"));
                    activeCollection = loader ? qobject_cast<QQuickItem*>(loader->property("item").value<QObject*>()) : nullptr;
                    if (!activeCollection || activeCollection->objectName() != QStringLiteral("mobileCollectionPage"))
                        return false;
                    searchField = findVisual(activeCollection, QStringLiteral("collectionSearchEdit"));
                    favoriteButton = findVisual(activeCollection, QStringLiteral("favoriteSearchButton"));
                    return searchField && favoriteButton && favoriteButton->parentItem() == searchField
                        && favoriteButton->x() >= 0
                        && favoriteButton->x() + favoriteButton->width() <= searchField->width()
                        && searchField->property("rightPadding").toReal() >= favoriteButton->width()
                        && favoriteButton->isVisible() && favoriteButton->isEnabled()
                        && searchField->property("text").toString() == QStringLiteral("history smoke");
                }) || !QMetaObject::invokeMethod(favoriteButton, "clicked")) {
                qWarning() << "Favorite search smoke: missing enabled star on current page"
                           << activeCollection << favoriteButton
                           << (searchField ? searchField->property("text") : QVariant());
                app.exit(1);
                return;
            }
            auto* favoritePopup = activeCollection->findChild<QObject*>(QStringLiteral("favoriteSearchPopup"));
            auto* favoriteName = favoritePopup ? favoritePopup->findChild<QQuickItem*>(QStringLiteral("favoriteSearchName")) : nullptr;
            if (!favoritePopup || !favoriteName
                || !waitFor([&] { return favoritePopup->property("opened").toBool(); })
                || !favoriteName->setProperty("text", QStringLiteral("Search A"))
                || !QMetaObject::invokeMethod(favoritePopup, "save")
                || !waitFor([&] {
                    return !favoritePopup->property("visible").toBool()
                        && favoriteButton->property("text").toString() == QStringLiteral("★");
                })) {
                qWarning("Favorite search smoke: named save popup failed");
                app.exit(1);
                return;
            }
            const auto favorites = account->savedSearches();
            if (favorites.size() != 1 || favorites.first().terms != QStringLiteral("history smoke")
                || favorites.first().name != QStringLiteral("Search A")
                || !searchCollection->removeSearchFavorite(favorites.first().id)
                || !account->savedSearches().isEmpty()) {
                qWarning("Favorite search smoke: wrong account/query or removal failed");
                app.exit(1);
                return;
            }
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
                || !verifyEditor(QStringLiteral("smoke-two"), QStringLiteral("second draft"))
                || !pressBack() || !controller.channelId().isEmpty()
                || controller.accountId() != QStringLiteral("b")
                || !pressBack(Qt::Key_Escape)
                || !controller.accountId().isEmpty()) {
                qWarning("Back smoke: Search -> conversation -> channel list -> Servers failed");
                app.exit(1);
                return;
            }
            if (!window->findChild<QQuickItem*>(QStringLiteral("serversPage"))
                || !pressBack() || !mainWindow->isVisible()) {
                qWarning("Back smoke: root Back must not close the window");
                app.exit(1);
                return;
            }
            // The real Android account editor can edit an inactive, configured
            // account without selecting it or creating a pending login.
            {
                auto* owner = runtime.accounts().account(QStringLiteral("a"));
                auto* dialog = window->findChild<QObject*>(QStringLiteral("serverSettings"));
                const auto field = [&](const char* name) {
                    return dialog ? dialog->findChild<QQuickItem*>(QString::fromLatin1(name)) : nullptr;
                };
                auto* alias = field("serverEditAlias");
                auto* mirrors = field("editMirrors");
                auto* url = field("serverEditUrl");
                auto* login = field("serverEditLogin");
                auto* secretField = field("serverEditSecret");
                auto* mode = field("serverEditTokenMode");
                auto* userId = field("serverEditUserId");
                auto* save = field("serverEditSave");
                const auto open = [&] {
                    return QMetaObject::invokeMethod(dialog, "edit", Q_ARG(QVariant, QVariant(QStringLiteral("a"))))
                        && waitFor([&] { return dialog->property("opened").toBool(); });
                };
                const auto state = owner ? owner->state() : Mattermost::AccountConnectionState::SetupRequired;
                const auto before = runtime.accounts().layout().toJson();
                if (!owner || !dialog || !alias || !mirrors || !url || !login || !secretField || !mode || !userId || !save
                    || !open() || owner->backend() || owner->loginInProgress() || owner->state() != state
                    || !controller.accountId().isEmpty() || runtime.accounts().layout().toJson() != before
                    || !alias->isEnabled() || !url->isEnabled() || url->property("readOnly").toBool()
                    || !login->isEnabled() || login->property("readOnly").toBool()
                    || !secretField->isEnabled() || !mode->isEnabled()
                    || url->property("text").toString() != owner->record()->serverBaseUrl
                    || login->property("text").toString() != owner->record()->loginName
                    || !userId->isVisible() || !userId->property("readOnly").toBool()
                    || userId->property("text").toString() != owner->record()->serverUserId
                    || !secretField->property("text").toString().isEmpty()
                    || !login->setProperty("text", QString())
                    || !QMetaObject::invokeMethod(save, "clicked")
                    || !dialog->property("opened").toBool() || dialog->property("error").toString().isEmpty()
                    || owner->state() != state || runtime.accounts().layout().toJson() != before
                    || !secretField->setProperty("text", QStringLiteral("synthetic-password"))
                    || !mode->setProperty("checked", true)
                    || !secretField->property("text").toString().isEmpty()
                    || !pressBack()
                    || !waitFor([&] { return !dialog->property("visible").toBool(); })
                    || owner->state() != state || runtime.accounts().layout().toJson() != before
                    || !open() || login->property("text").toString() != owner->record()->loginName
                    || !mirrors->setProperty("text", QStringLiteral("https://mirror.invalid/"))
                    || !alias->setProperty("text", QStringLiteral("Renamed A"))
                    || !QMetaObject::invokeMethod(save, "clicked")
                    || !waitFor([&] { return !dialog->property("visible").toBool(); })
                    || owner->record()->name != QStringLiteral("Renamed A")
                    || owner->backend() || owner->loginInProgress() || owner->state() != state
                    || !controller.accountId().isEmpty()
                    || !open() || mirrors->property("text").toString() != QStringLiteral("https://mirror.invalid")
                    || !mirrors->setProperty("text", QString())
                    || !alias->setProperty("text", QStringLiteral("Server A"))
                    || !QMetaObject::invokeMethod(save, "clicked")
                    || !waitFor([&] { return !dialog->property("visible").toBool(); })
                    || runtime.accounts().layout().toJson() != before) {
                    qWarning("Server editor smoke: offline fields, validation, cancel or alias save failed");
                    app.exit(1);
                    return;
                }
                // A credential save must target the edited row even while
                // no chat account is selected. Keep the local HTTP request
                // pending so Back exercises cancellation of this attempt.
                QTcpServer pendingLogin;
                if (!pendingLogin.listen(QHostAddress::LocalHost)
                    || !open()
                    || !url->setProperty("text", QStringLiteral("http://127.0.0.1:%1/").arg(pendingLogin.serverPort()))
                    || !login->setProperty("text", QStringLiteral("changed-login"))
                    || !mode->setProperty("checked", true)
                    || !secretField->setProperty("text", QStringLiteral("synthetic-token"))
                    || !QMetaObject::invokeMethod(save, "clicked")
                    || !controller.serverEditBusy() || !owner->loginInProgress()
                    || !url->property("readOnly").toBool() || save->isEnabled()
                    || !controller.accountId().isEmpty()
                    || !pressBack()
                    || !waitFor([&] { return !dialog->property("visible").toBool(); })
                    || controller.serverEditBusy() || owner->loginInProgress() || owner->backend()
                    || owner->record()->loginName != QStringLiteral("changed-login")
                    || owner->record()->serverBaseUrl != QStringLiteral("http://127.0.0.1:%1/").arg(pendingLogin.serverPort())
                    || !owner->record()->serverUserId.isEmpty()
                    || runtime.accounts().layout().toJson().contains("synthetic-token")
                    || !secretField->property("text").toString().isEmpty() || secretField->property("canUndo").toBool()) {
                    qWarning("Server editor smoke: credential submission or cancellation targeted the wrong account");
                    app.exit(1);
                    return;
                }
            }
            // Profile editing is a staged, full-screen Servers action.
            auto* layoutButton = window->findChild<QQuickItem*>(QStringLiteral("serversEditLayout"));
            auto* layoutPage = window->findChild<QQuickItem*>(QStringLiteral("workspaceLayoutPage"));
            auto* layoutName = layoutPage ? layoutPage->findChild<QQuickItem*>(QStringLiteral("workspaceProfileName")) : nullptr;
            auto* layoutSave = layoutPage ? layoutPage->findChild<QQuickItem*>(QStringLiteral("workspaceLayoutSave")) : nullptr;
            const auto beforeLayout = runtime.accounts().layout().toJson();
            if (!layoutButton || !layoutButton->isVisible() || !layoutPage || !layoutName || !layoutSave
                || !QMetaObject::invokeMethod(layoutButton, "clicked")
                || !waitFor([&] { return layoutPage->isVisible() && layoutSave->isVisible(); })
                || qAbs(layoutPage->height() - navigationStack->height()) > 1
                || !layoutName->setProperty("text", QStringLiteral("   "))
                || !QMetaObject::invokeMethod(layoutSave, "clicked")
                || !layoutPage->isVisible() || layoutPage->property("error").toString().isEmpty()
                || runtime.accounts().layout().toJson() != beforeLayout
                || !pressBack()
                || !waitFor([&] { return !layoutPage->isVisible(); })
                || runtime.accounts().layout().toJson() != beforeLayout
                || !QMetaObject::invokeMethod(layoutButton, "clicked")
                || !waitFor([&] { return layoutPage->isVisible(); })
                || layoutName->property("text").toString().trimmed().isEmpty()
                || !QMetaObject::invokeMethod(layoutSave, "clicked")
                || !waitFor([&] { return !layoutPage->isVisible(); })) {
                qWarning("Server layout smoke: entry, validation, cancel or save failed");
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
            storage.addTeam(QJsonObject{{"id", "same-team"}, {"name", "team"}, {"display_name", "Team B"}});
            // B is ready before the selected A. A pending login must not
            // expose a temporary B page or reset the scroll twice.
            {
                QTcpServer slowLogin;
                if (!slowLogin.listen(QHostAddress::LocalHost)) { app.exit(1); return; }
                Mattermost::BackendLoginData credentials;
                credentials.domain = QStringLiteral("http://127.0.0.1:%1/").arg(slowLogin.serverPort());
                credentials.username = QStringLiteral("smoke-login");
                credentials.token = QStringLiteral("pending-token");
                other->login(credentials, {});
                controller.openWorkspace(QStringLiteral("vab"), QStringLiteral("a"));
                if (!other->loginInProgress() || controller.accountId() != QStringLiteral("a")
                    || !controller.sidebarTeamTitle().isEmpty() || controller.sidebar()->rowCount() != 0) {
                    qWarning("Merged sidebar smoke: pending account showed another account's page");
                    app.exit(1);
                    return;
                }
                other->cancelLogin();
                if (!waitFor([&] { return controller.sidebarTeamTitle().contains(QStringLiteral("Team B")); })) {
                    qWarning("Merged sidebar smoke: login cancellation did not release fallback");
                    app.exit(1);
                    return;
                }
            }
            // Cancel kept the edited address and invalidated the old user.
            // Verify the new account before exercising its offline sidebar.
            {
                Mattermost::Test::FakeMattermostServer server("smoke-user-a");
                if (!server.listen(QHostAddress::LocalHost)) { app.exit(1); return; }
                other->login({server.origin(), "smoke-login", {}, "token-a"}, {});
                if (!waitFor([&] { return other->backend() != nullptr; })
                    || !runtime.accounts().disconnectAccount(other->id())
                    || !waitFor([&] { return !other->backend(); })
                    || !other->record()->hasConnectionIdentity() || !other->storage()->loginUser) {
                    qWarning("Sidebar smoke: failed to prepare verified offline account");
                    app.exit(1);
                    return;
                }
            }
            other->storage()->addTeam(QJsonObject{{"id", "same-team"}, {"name", "team"}, {"display_name", "Team A"}});
            // Use a real account catalog so subsequent refreshes can revoke
            // one of the recent conversations while the view is scrolled.
            QJsonArray scrollCatalog;
            for (int i = 0; i < 36; ++i) {
                const auto id = QStringLiteral("scroll-smoke-%1").arg(i);
                scrollCatalog.append(QJsonObject{{"id", id}, {"type", "G"},
                    {"name", id}, {"display_name", QStringLiteral("smoke-user, ") + id},
                    {"last_post_at", i == 0 ? 10000 : 0}});
            }
            storage.reconcileOwnChannels(scrollCatalog);
            other->storage()->addGroupChannel(QJsonObject{{"id", "scroll-smoke-a"}, {"type", "G"},
                {"name", "scroll-smoke-a"}, {"display_name", "smoke-user, scroll-smoke-a"}});
            auto* statusPeer = storage.addUser({{"id", "status-peer"}, {"username", "status-peer"}});
            if (!statusPeer || !storage.addDirectChannel({{"id", "status-dm"}, {"type", "D"},
                    {"name", "smoke-user__status-peer"}, {"last_post_at", 5000}})) {
                qWarning("Sidebar status smoke: failed to create synthetic DM");
                app.exit(1);
                return;
            }
            account->conversations().synchronizeChannelActivity();
            statusPeer->props.customStatus.emoji = QStringLiteral("smoke_sidebar_status");
            statusPeer->props.customStatus.text = QStringLiteral("Status B");
            QTemporaryDir statusEmojiDir;
            const auto otherEmoji = statusEmojiDir.filePath(QStringLiteral("other.gif"));
            const auto owningEmoji = statusEmojiDir.filePath(QStringLiteral("owning.gif"));
            if (!statusEmojiDir.isValid() || !AnimatedEmojiFixture::write(otherEmoji)
                || !AnimatedEmojiFixture::write(owningEmoji)) {
                app.exit(1);
                return;
            }
            other->emojiRegistry().addCustomEmoji(QStringLiteral("smoke_sidebar_status"), otherEmoji);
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
            for (bool interacted : {true, false}) {
                // Recreate the catalog with B first. Both accounts have a team
                // with the same ID, and A's team arrives after initial binding.
                auto restarted = runtime.accounts().layout();
                for (auto& view : restarted.views) {
                    if (view.id == restarted.activeViewId)
                        view.accountIds = QStringList{QStringLiteral("b"), QStringLiteral("a")};
                }
                Mattermost::AccountManager freshManager;
                if (!freshManager.load(restarted.toJson()) || freshManager.selectedAccountId() != QStringLiteral("b")) {
                    qWarning("Merged sidebar smoke: restart fixture did not default to B");
                    app.exit(1);
                    return;
                }
                auto* first = freshManager.account(QStringLiteral("a"));
                auto* second = freshManager.account(QStringLiteral("b"));
                if (!first || !second) { app.exit(1); return; }
                if (!interacted)
                    first->storage()->addTeam({{"id", "early-team"}, {"name", "early"}, {"display_name", "Early team"}});
                second->storage()->addTeam({{"id", "same-team"}, {"name", "team"}, {"display_name", "Team B"}});
                Mattermost::MobileController restored(freshManager);
                restored.restoreWorkspaceSelection();
                if (restored.accountId() != QStringLiteral("a")
                    || restored.sidebarTeamIdentity() != (interacted ? QStringLiteral("b/same-team")
                                                                      : QStringLiteral("a/early-team"))) {
                    qWarning("Merged sidebar smoke: lost selected team owner on restart");
                    app.exit(1);
                    return;
                }
                if (interacted)
                    restored.cancelSidebarRestore();
                first->storage()->addTeam({{"id", "same-team"}, {"name", "team"}, {"display_name", "Team A"}});
                restored.setConversationSearch(QStringLiteral("example"));
                restored.setConversationSearch({});
                const auto expectedTeam = interacted ? QStringLiteral("b/same-team") : QStringLiteral("a/same-team");
                if (!waitFor([&] { return restored.sidebarTeamCount() == (interacted ? 2 : 3); })
                    || restored.sidebarTeamIdentity() != expectedTeam) {
                    qWarning("Merged sidebar smoke: delayed restore ignored the first interaction");
                    app.exit(1);
                    return;
                }
                restored.openWorkspace(QStringLiteral("vab"), QStringLiteral("b"));
                if (restored.sidebarTeamIdentity() != QStringLiteral("b/same-team")) {
                    qWarning("Merged sidebar smoke: saved team overrode explicit navigation");
                    app.exit(1);
                    return;
                }
            }
            // Merged DM/GM is a local group, not a server category.
            if (sharedDms.data(CategoryCollapsedRole).toBool()) {
                qWarning("Merged sidebar smoke: new shared DM group must be expanded");
                app.exit(1);
                return;
            }
            controller.setCategoryCollapsed(sharedDms, true);
            if (!sharedDms.data(CategoryCollapsedRole).toBool()
                || runtime.accounts().layout().views.last().sidebarCollapsed.isEmpty()) {
                qWarning("Merged sidebar smoke: collapse not persisted immediately");
                app.exit(1);
                return;
            }
            controller.setCategoryCollapsed(sharedDms, false);
            if (sharedDms.data(CategoryCollapsedRole).toBool()) {
                app.exit(1);
                return;
            }
            // Root synchronization is also scheduled by the layout change
            // when a branch is toggled. An unchanged root must not reposition
            // a scrolled production TreeView.
            QQuickItem* mergedTree = nullptr;
            if (!waitFor([&] {
                auto* page = loader->property("item").value<QObject*>();
                mergedTree = page ? page->findChild<QQuickItem*>(QStringLiteral("mobileChannelTree")) : nullptr;
                sharedDms = {};
                teams = 0;
                inspect({});
                return mergedTree && mergedTree->height() > 0
                    && sharedDms.isValid() && sidebar->rowCount(sharedDms) >= 30;
            })) {
                qWarning("Merged sidebar smoke: missing long model fixture");
                app.exit(1);
                return;
            }
            // Expand the fixture explicitly: automatic branch expansion is
            // delegate-driven, and an offscreen group need not have a delegate.
            if (!QMetaObject::invokeMethod(mergedTree, "expandToIndex",
                    Q_ARG(QModelIndex, sidebar->index(0, 0, sharedDms)))
                || !QMetaObject::invokeMethod(mergedTree, "forceLayout")
                || !waitFor([&] {
                    return mergedTree->property("contentHeight").toReal() > mergedTree->height() + 180;
                })) {
                qWarning() << "Merged sidebar smoke: missing scrollable fixture"
                           << mergedTree->property("rows") << mergedTree->property("contentHeight")
                           << mergedTree->height();
                app.exit(1);
                return;
            }
            {
                // Scroll the production tree until the account-B DM status
                // loader is resident. Unknown on B must not use A's image.
                const std::function<QQuickItem*(QQuickItem*)> findStatus = [&](QQuickItem* item) -> QQuickItem* {
                    if (item->objectName() == QStringLiteral("sidebarCustomStatus")
                        && item->property("accountId").toString() == QStringLiteral("b")
                        && item->property("emojiName").toString() == QStringLiteral("smoke_sidebar_status"))
                        return item;
                    for (auto* child : item->childItems())
                        if (auto* found = findStatus(child)) return found;
                    return nullptr;
                };
                const auto origin = mergedTree->property("originY").toReal();
                const auto contentHeight = mergedTree->property("contentHeight").toReal();
                const auto step = qMax<qreal>(48, mergedTree->height() / 2);
                QQuickItem* indicator = findStatus(mergedTree);
                for (qreal y = origin; !indicator && y <= origin + contentHeight; y += step) {
                    mergedTree->setProperty("contentY", y);
                    QTest::qWait(30);
                    indicator = findStatus(mergedTree);
                }
                if (!indicator || indicator->isVisible() || controller.accountId() != QStringLiteral("a")) {
                    qWarning("Sidebar status smoke: missing DM row or leaked status from another account");
                    app.exit(1);
                    return;
                }
                account->emojiRegistry().addCustomEmoji(QStringLiteral("smoke_sidebar_status"), owningEmoji);
                if (!waitFor([&] {
                    indicator = findStatus(mergedTree);
                    return indicator && indicator->isVisible();
                })) {
                    qWarning("Sidebar status smoke: owning account emoji did not appear");
                    app.exit(1);
                    return;
                }
                const auto value = indicator->property("presentation");
                const auto presentation = value.canConvert<QJSValue>()
                    ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
                if (presentation.value("image").toUrl() != QUrl::fromLocalFile(owningEmoji)) {
                    qWarning("Sidebar status smoke: wrong account's image");
                    app.exit(1);
                    return;
                }
                statusPeer->props.customStatus = {};
                emit statusPeer->onCustomStatusChanged();
                if (!waitFor([&] { return !findStatus(mergedTree); })) {
                    qWarning("Sidebar status smoke: cleared status remained on DM row");
                    app.exit(1);
                    return;
                }
            }
            const auto initialScroll = mergedTree->property("originY").toReal() + 120;
            mergedTree->setProperty("contentY", initialScroll);
            if (!waitFor([&] {
                return qAbs(mergedTree->property("contentY").toReal() - initialScroll) < 1;
            }) || !QMetaObject::invokeMethod(mergedTree, "synchronizeTeamRoot")) {
                qWarning("Merged sidebar smoke: failed to set scroll position");
                app.exit(1);
                return;
            }
            // Qt positions the view on the next layout pass, not necessarily
            // inside the root setter.
            QEventLoop sidebarLayout;
            QTimer::singleShot(100, &sidebarLayout, &QEventLoop::quit);
            sidebarLayout.exec();
            if (mergedTree->property("contentY").toReal()
                    - mergedTree->property("originY").toReal() < 60) {
                qWarning("Merged sidebar smoke: unchanged root reset scroll position");
                app.exit(1);
                return;
            }
            const auto visibleChannelRow = [&]() -> QQuickItem* {
                for (int row = mergedTree->property("topRow").toInt();
                     row <= mergedTree->property("bottomRow").toInt(); ++row) {
                    QQuickItem* item = nullptr;
                    if (!QMetaObject::invokeMethod(mergedTree, "itemAtCell", Q_RETURN_ARG(QQuickItem*, item),
                            Q_ARG(QPoint, QPoint(0, row))) || !item
                        || item->property("kind").toInt() != Channel || item->property("pooled").toBool())
                        continue;
                    const auto y = item->mapToItem(mergedTree, QPointF(0, item->height() / 2)).y();
                    if (y > 90 && y < mergedTree->height() - 30)
                        return item;
                }
                return nullptr;
            };
            const QPointer<QQuickItem> retainedTree(mergedTree);
            {
                // The manager delivers catalog and membership updates on the
                // controller's deferred refresh path, including for merged DMs.
                const auto refresh = [&] {
                    storage.reconcileOwnChannels(scrollCatalog);
                    account->conversations().synchronizeChannelActivity();
                };
                const QPointer<QQuickItem> delegate(visibleChannelRow());
                const auto offset = mergedTree->property("contentY").toReal()
                    - mergedTree->property("originY").toReal();
                const auto rows = mergedTree->property("rows").toInt();
                const auto count = sidebar->rowCount(sharedDms);
                const QPersistentModelIndex last(sidebar->index(count - 1, 0, sharedDms));
                const auto lastId = last.data(ChannelIdRole).toString();
                QSignalSpy resets(sidebar, &QAbstractItemModel::modelReset);
                QSignalSpy layouts(sidebar, &QAbstractItemModel::layoutChanged);
                QSignalSpy moves(sidebar, &QAbstractItemModel::rowsMoved);
                QSignalSpy inserts(sidebar, &QAbstractItemModel::rowsInserted);
                QSignalSpy removes(sidebar, &QAbstractItemModel::rowsRemoved);
                QSignalSpy updates(sidebar, &QAbstractItemModel::dataChanged);
                refresh();
                QTest::qWait(80); // Let the coalesced refresh and next layout run.
                if (!retainedTree || !delegate || visibleChannelRow() != delegate.data()
                    || qAbs(mergedTree->property("contentY").toReal()
                            - mergedTree->property("originY").toReal() - offset) >= 2
                    || !resets.isEmpty() || !layouts.isEmpty() || !moves.isEmpty()
                    || !inserts.isEmpty() || !removes.isEmpty() || !updates.isEmpty()) {
                    qWarning() << "Merged sidebar smoke: identical snapshot disturbed the scrolled tree"
                               << resets.count() << layouts.count() << moves.count()
                               << inserts.count() << removes.count() << updates.count();
                    app.exit(1);
                    return;
                }
                // Losing a recent GM must not shift every surviving row via
                // individual moves. The proxy reports those as layout changes.
                scrollCatalog.removeFirst();
                refresh();
                if (!waitFor([&] { return retainedTree && mergedTree->property("rows").toInt() == rows - 1; })
                    || !QMetaObject::invokeMethod(mergedTree, "forceLayout")
                    || !last.isValid() || lastId.isEmpty() || last.data(ChannelIdRole).toString() != lastId
                    || last.row() != count - 2 || removes.count() != 1 || !inserts.isEmpty()
                    || !resets.isEmpty() || !layouts.isEmpty() || !moves.isEmpty()) {
                    qWarning() << "Merged sidebar smoke: single disappearance disturbed retained rows"
                               << last.row() << count << removes.count() << inserts.count()
                               << resets.count() << layouts.count() << moves.count();
                    app.exit(1);
                    return;
                }
            }
            // Opening a conversation must retain the production sidebar
            // object and its position, not recreate the TreeView at row zero.
            const auto scrollBeforeChat = mergedTree->property("contentY").toReal()
                - mergedTree->property("originY").toReal();
            controller.openChannel(QStringLiteral("scroll-smoke-a"));
            if (controller.channelId() != QStringLiteral("scroll-smoke-a")
                || !waitFor([&] {
                    return retainedTree && !retainedTree->isVisible()
                        && editor() && editor()->isVisible();
                })
                || !pressBack() || !controller.channelId().isEmpty()
                || !waitFor([&] {
                    auto* page = loader->property("item").value<QObject*>();
                    return retainedTree && retainedTree->isVisible() && page
                        && page->findChild<QQuickItem*>(QStringLiteral("mobileChannelTree")) == retainedTree.data()
                        && qAbs(retainedTree->property("contentY").toReal()
                            - retainedTree->property("originY").toReal() - scrollBeforeChat) < 2;
                })) {
                qWarning() << "Sidebar smoke: chat round-trip lost the scroll position"
                           << scrollBeforeChat << (retainedTree
                               ? retainedTree->property("contentY").toReal()
                                   - retainedTree->property("originY").toReal() : -1);
                app.exit(1);
                return;
            }
            // Exercise real touch admission and the confirmed-tap surface in
            // the same retained, scrollable production tree.
            const auto touchPoint = [](QQuickItem* item) {
                return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
            };
            auto* tapRow = visibleChannelRow();
            QSignalSpy tapChanges(mergedTree, SIGNAL(pendingTapChanged()));
            if (!tapRow || !tapChanges.isValid()) {
                qWarning("Sidebar tap smoke: missing visible channel or tap state");
                app.exit(1);
                return;
            }
            auto sidebarTouch = QTest::touchEvent(windowGuard.data(), QTest::createTouchDevice(), false);
            auto sidebarPoint = touchPoint(tapRow);
            sidebarTouch.press(0, sidebarPoint).commit();
            QTest::qWait(20);
            sidebarTouch.move(0, sidebarPoint - QPoint(0, 80)).commit();
            QTest::qWait(20);
            sidebarTouch.release(0, sidebarPoint - QPoint(0, 80)).commit();
            QTest::qWait(20);
            QMetaObject::invokeMethod(mergedTree, "cancelFlick");
            if (!waitFor([&] { return !mergedTree->property("moving").toBool(); })
                || !tapChanges.isEmpty() || !controller.channelId().isEmpty()) {
                qWarning("Sidebar tap smoke: vertical scrolling armed or opened a row");
                app.exit(1);
                return;
            }
            tapRow = visibleChannelRow();
            QModelIndex tappedIndex;
            if (!tapRow || !QMetaObject::invokeMethod(mergedTree, "index", Q_RETURN_ARG(QModelIndex, tappedIndex),
                    Q_ARG(int, tapRow->property("row").toInt()), Q_ARG(int, 0))
                || !tappedIndex.isValid()) {
                qWarning("Sidebar tap smoke: missing target after scroll");
                app.exit(1);
                return;
            }
            const auto tappedChannel = tappedIndex.data(ChannelIdRole).toString();
            const auto tappedAccount = tappedIndex.data(AccountIdRole).toString();
            QPointer<QQuickItem> tapSurface(tapRow->findChild<QQuickItem*>(QStringLiteral("sidebarRowSurface")));
            if (!tapSurface || tapSurface->isVisible() || tappedChannel.isEmpty()) {
                qWarning("Sidebar tap smoke: an idle row is highlighted or missing its surface");
                app.exit(1);
                return;
            }
            bool shownBeforeOpen = false;
            const auto feedbackConnection = QObject::connect(tapSurface.data(), &QQuickItem::visibleChanged,
                &controller, [&] {
                    if (tapSurface && tapSurface->isVisible() && controller.channelId().isEmpty())
                        shownBeforeOpen = true;
                });
            sidebarPoint = touchPoint(tapRow);
            sidebarTouch.press(0, sidebarPoint).commit();
            QTest::qWait(20);
            const bool flatWhilePressed = tapChanges.isEmpty() && tapSurface && !tapSurface->isVisible();
            sidebarTouch.release(0, sidebarPoint).commit();
            const bool openedTappedChannel = waitFor([&] {
                return controller.channelId() == tappedChannel && controller.accountId() == tappedAccount;
            });
            QObject::disconnect(feedbackConnection);
            if (!flatWhilePressed || !shownBeforeOpen || !openedTappedChannel || tapChanges.size() != 2
                || !pressBack() || !waitFor([&] { return retainedTree && retainedTree->isVisible(); })) {
                qWarning("Sidebar tap smoke: feedback did not bracket the confirmed row activation");
                app.exit(1);
                return;
            }
            // Reacquire model indexes after deferred reconciliation.
            draftA = {};
            sharedDms = {};
            teams = 0;
            inspect({});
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
            other->drafts().updateDraft(QStringLiteral("draft-delete-smoke"), {}, QStringLiteral("Discard me"), {});
            Mattermost::DraftEntry deletionDraft;
            if (!other->drafts().findDraft(QStringLiteral("draft-delete-smoke"), {}, deletionDraft)) {
                app.exit(1);
                return;
            }
            controller.activateSidebar(draftA);
            if (controller.accountId() != QStringLiteral("a")
                || controller.collection()->property("mode").toInt() != 2
                || !waitFor([&] {
                    return window->findChild<QQuickItem*>(QStringLiteral("mobileCollectionPage"));
                })) {
                qWarning("Merged sidebar smoke: routed to wrong account");
                app.exit(1);
                return;
            }
            auto* retry = window->findChild<QQuickItem*>(QStringLiteral("collectionRetryButton"));
            if (!retry || retry->isVisible()) {
                qWarning("Collection smoke: healthy drafts must not show Retry");
                app.exit(1);
                return;
            }
            auto* draftCollection = qobject_cast<Mattermost::PostCollectionModel*>(controller.collection());
            const QString deletionKey = deletionDraft.key();
            const auto secondChannel = QStringLiteral("draft-delete-second");
            other->drafts().updateDraft(secondChannel, {}, QStringLiteral("Second discard"), {});
            Mattermost::DraftEntry secondDraft;
            if (!draftCollection || !other->drafts().findDraft(secondChannel, {}, secondDraft)
                || !waitFor([&] { return !draftCollection->entry(secondDraft.key()).isEmpty(); })
                || draftCollection->stageDraftRemoval(QStringLiteral("b"), deletionKey)
                || !draftCollection->stageDraftRemoval(QStringLiteral("a"), deletionKey)
                || !draftCollection->stageDraftRemoval(QStringLiteral("a"), secondDraft.key())
                || draftCollection->pendingDraftRemovalCount() != 2
                || !draftCollection->entry(deletionKey).isEmpty()
                || !other->drafts().findDraftByKey(deletionKey, deletionDraft)) {
                qWarning("Draft collection smoke: staging must hide without deleting");
                app.exit(1);
                return;
            }
            auto* undoRemoval = window->findChild<QQuickItem*>(QStringLiteral("undoDraftRemovalButton"));
            auto* confirmRemovals = window->findChild<QQuickItem*>(QStringLiteral("confirmDraftRemovalsButton"));
            if (!undoRemoval || !confirmRemovals || !undoRemoval->isVisible() || !confirmRemovals->isVisible()) {
                qWarning("Draft collection smoke: pending removals must expose header actions");
                app.exit(1);
                return;
            }
            draftCollection->undoDraftRemoval();
            if (draftCollection->pendingDraftRemovalCount() != 1
                || draftCollection->entry(secondDraft.key()).isEmpty()
                || !draftCollection->entry(deletionKey).isEmpty()) {
                qWarning("Draft collection smoke: undo must restore the last row");
                app.exit(1);
                return;
            }
            controller.setApplicationActive(true);
            controller.setApplicationActive(false);
            if (draftCollection->pendingDraftRemovalCount() || draftCollection->entry(deletionKey).isEmpty()
                || !other->drafts().findDraftByKey(deletionKey, deletionDraft)) {
                qWarning("Draft collection smoke: suspend must cancel unconfirmed deletion");
                app.exit(1);
                return;
            }
            controller.setApplicationActive(true);
            if (!draftCollection->stageDraftRemoval(QStringLiteral("a"), deletionKey)
                || !draftCollection->stageDraftRemoval(QStringLiteral("a"), secondDraft.key())) {
                app.exit(1);
                return;
            }
            draftCollection->commitDraftRemovals();
            if (draftCollection->pendingDraftRemovalCount()
                || other->drafts().findDraftByKey(deletionKey, deletionDraft)
                || other->drafts().findDraftByKey(secondDraft.key(), secondDraft)) {
                qWarning("Draft collection smoke: only explicit commit deletes the staged rows");
                app.exit(1);
                return;
            }
            other->drafts().updateDraft(secondChannel, {}, QStringLiteral("New draft"), {});
            if (!waitFor([&] { return !draftCollection->entry(secondDraft.key()).isEmpty(); })
                || !draftCollection->stageDraftRemoval(QStringLiteral("a"), secondDraft.key())) {
                app.exit(1);
                return;
            }
            other->drafts().updateDraft(secondChannel, {}, QStringLiteral("Changed draft"), {});
            draftCollection->commitDraftRemovals();
            if (!other->drafts().findDraftByKey(secondDraft.key(), secondDraft)
                || secondDraft.message != QStringLiteral("Changed draft")
                || !draftCollection->stageDraftRemoval(QStringLiteral("a"), secondDraft.key())) {
                qWarning("Draft collection smoke: stale staged revision must not delete a changed draft");
                app.exit(1);
                return;
            }
            controller.back();
            if (draftCollection->pendingDraftRemovalCount()
                || !other->drafts().findDraftByKey(secondDraft.key(), secondDraft)) {
                qWarning("Draft collection smoke: leaving must cancel pending removals");
                app.exit(1);
                return;
            }
            other->drafts().removeDraftByKey(secondDraft.key());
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
            {
                const auto selected = controller.sidebarTeamIdentity();
                Mattermost::AccountManager freshManager;
                if (!freshManager.load(runtime.accounts().layout().toJson())) { app.exit(1); return; }
                auto* owner = freshManager.account(QStringLiteral("a"));
                if (!owner) { app.exit(1); return; }
                owner->storage()->addTeam({{"id", "same-team"}, {"name", "team"}, {"display_name", "Team A"}});
                owner->storage()->addTeam({{"id", "another-team"}, {"name", "another"}, {"display_name", "Another team"}});
                Mattermost::MobileController restored(freshManager);
                restored.restoreWorkspaceSelection();
                if (restored.sidebarTeamIdentity() != selected) {
                    qWarning("Single-account sidebar smoke: selected team lost on restart");
                    app.exit(1);
                    return;
                }
            }
            controller.back();
            QTimer::singleShot(250, &app, [&app, &qmlWarnings] { app.exit(qmlWarnings ? 1 : 0); });
        });
    });
    loginEdits.start(50);
    return app.exec();
}
