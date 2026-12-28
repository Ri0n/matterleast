#include <QtTest>
#include "ui/ContextMenus.h"
#include "ui/ClickableLabel.h"

#include <QAction>
#include <QBuffer>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QMenu>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDialogButtonBox>
#include <QLabel>
#include <QKeyEvent>
#include <QTextEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextLayout>
#include <QVBoxLayout>

#include "backend/Backend.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include <QScopeGuard>
#include "AccountTestSession.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ThreadNavigationOptions.h"
#include "backend/Storage.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/post/attachments/AttachedImageFile.h"
#include "info-dialogs/UserProfileDialog.h"
#include "preview-window/MediaViewer.h"

using namespace Mattermost;

namespace {

const QString RootId = QStringLiteral("rootrootrootrootrootrootro");
const QString ImagePostId = QStringLiteral("imageimageimageimageimagei");
const QString FileId = QStringLiteral("ffffffffffffffffffffffffff");
const QString ChannelSlug = QStringLiteral("linked-channel");

QByteArray portraitPng()
{
    QImage image(QSize(60, 120), QImage::Format_ARGB32);
    image.fill(Qt::darkGreen);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

QJsonObject post(const QString& id, const QString& message, qint64 createAt,
                 bool withImage)
{
    QJsonObject result {
        {QStringLiteral("id"), id},
        {QStringLiteral("channel_id"), QStringLiteral("channel")},
        {QStringLiteral("user_id"), QStringLiteral("user")},
        {QStringLiteral("root_id"), id == RootId ? QString() : RootId},
        {QStringLiteral("message"), message},
        {QStringLiteral("create_at"), static_cast<double>(createAt)},
        {QStringLiteral("update_at"), static_cast<double>(createAt)},
    };
    if (id == RootId) {
        result.insert(QStringLiteral("reply_count"), 1);
        result.insert(QStringLiteral("last_reply_at"), static_cast<double>(createAt + 1000));
    }
    if (withImage) {
        result.insert(QStringLiteral("metadata"), QJsonObject {
            {QStringLiteral("files"), QJsonArray {QJsonObject {
                {QStringLiteral("id"), FileId},
                {QStringLiteral("name"), QStringLiteral("portrait.png")},
                {QStringLiteral("mime_type"), QStringLiteral("image/png")},
                {QStringLiteral("extension"), QStringLiteral("png")},
            }}},
        });
    }
    return result;
}

class Server final : public QTcpServer
{
public:
    QString secondMessage;
    bool secondHasImage = true;
    bool secondEdited = false;
    bool channelMode = false;
    int extraRows = 0;

    Server()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray input =
                        socket->property("input").toByteArray() + socket->readAll();
                    socket->setProperty("input", input);
                    if (!input.contains("\r\n\r\n") || socket->property("replied").toBool()) {
                        return;
                    }
                    socket->setProperty("replied", true);
                    const QString path =
                        QUrl(QString::fromUtf8(input.split(' ').value(1))).path();

                    const qint64 base = 1790000000000LL;
                    const QJsonObject root =
                        post(RootId, QStringLiteral("Message above the picture"), base, false);
                    QJsonObject image =
                        post(ImagePostId, secondMessage, base + 1000, secondHasImage);
                    if (secondEdited) image.insert(QStringLiteral("edit_at"), double(base + 2000));
                    if (channelMode) image.insert(QStringLiteral("root_id"), QString());

                    QByteArray contentType = "application/json";
                    QByteArray body = "[]";
                    if (path.startsWith(QStringLiteral("/api/v4/files/") + FileId)) {
                        contentType = "image/png";
                        body = portraitPng();
                    } else if (path == QStringLiteral("/api/v4/teams/name/team/channels/name/")
                                   + ChannelSlug) {
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("linkedlinkedlinkedlinkedli")},
                            {QStringLiteral("name"), ChannelSlug},
                            {QStringLiteral("display_name"), QStringLiteral("Linked Channel")},
                        }).toJson(QJsonDocument::Compact);
                    } else if (path == QStringLiteral("/api/v4/channels/channel/posts")) {
                        QJsonObject posts {{RootId, root}, {ImagePostId, image}};
                        QJsonArray order {ImagePostId, RootId};
                        for (int i = 0; i < extraRows; ++i) {
                            const auto id = QStringLiteral("row%1").arg(i);
                            auto row = post(id, QStringLiteral("Line %1").arg(i), base + 2000 + i, false);
                            row.insert(QStringLiteral("root_id"), QString());
                            posts.insert(id, row);
                            order.prepend(id);
                        }
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("posts"), posts},
                            {QStringLiteral("order"), order},
                            {QStringLiteral("has_next"), false},
                        }).toJson(QJsonDocument::Compact);
                    } else if (path == QStringLiteral("/api/v4/posts/") + RootId) {
                        body = QJsonDocument(root).toJson(QJsonDocument::Compact);
                    } else if (path == QStringLiteral("/api/v4/posts/") + RootId
                                           + QStringLiteral("/thread")) {
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("posts"), QJsonObject {
                                {RootId, root}, {ImagePostId, image}}},
                            {QStringLiteral("order"), QJsonArray {RootId, ImagePostId}},
                            {QStringLiteral("has_next"), false},
                        }).toJson(QJsonDocument::Compact);
                    }
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: " + contentType
                                  + "\r\nConnection: close\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

bool previewOpen()
{
    for (QWidget* topLevel : QApplication::topLevelWidgets()) {
        if (qobject_cast<MediaViewer*>(topLevel) && topLevel->isVisible()) {
            return true;
        }
    }
    return false;
}

bool hasPixmap(const QLabel* label)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    return label && !label->pixmap(Qt::ReturnByValue).isNull();
#else
    return label && !label->pixmap().isNull();
#endif
}

struct Thread {
    std::unique_ptr<Server> server;
    std::unique_ptr<AccountManager> manager;
    Account* account = nullptr;
    std::unique_ptr<Backend> backend;
    std::unique_ptr<ChatArea> area;
    ChatLogWidget* log = nullptr;
    PostWidget* rootPost = nullptr;
    PostWidget* secondPost = nullptr;
};

void openThread(Thread& thread, const QString& secondMessage, bool secondHasImage,
                bool channelMode = false, bool secondEdited = false, int extraRows = 0)
{
    thread.server = std::make_unique<Server>();
    thread.server->secondMessage = secondMessage;
    thread.server->secondHasImage = secondHasImage;
    thread.server->channelMode = channelMode;
    thread.server->secondEdited = secondEdited;
    thread.server->extraRows = extraRows;
    QVERIFY(thread.server->listen(QHostAddress::LocalHost));
    thread.manager = std::make_unique<AccountManager>();
    thread.account = &AccountTestSession::createAccount(*thread.manager, QStringLiteral("fixture-account"));
    thread.backend = AccountTestSession::create(*thread.account);
    thread.backend->networkSession().setHost(
        QStringLiteral("http://127.0.0.1:%1/").arg(thread.server->serverPort()));
    Storage& storage = thread.backend->getStorage();
    storage.addUser(QJsonObject {{"id", "user"}, {"username", "tester"}}, true);
    BackendTeam* team = storage.addTeam(
        QJsonObject {{"id", "team"}, {"name", "team"}, {"display_name", "Team"}});
    QVERIFY(team);
    BackendChannel* channel = storage.addTeamChannel(*team, QJsonObject {
        {"id", "channel"}, {"type", "O"}, {"name", "chan"},
        {"display_name", "Chan"}, {"team_id", "team"}});
    QVERIFY(channel);

    if (channelMode) {
        thread.area = std::make_unique<ChatArea>(thread.account, *channel, QStringLiteral("team"), true);
    } else {
        thread.area = std::make_unique<ChatArea>(thread.account, *channel, RootId, nullptr);
    }
    thread.area->resize(900, 700);
    thread.area->show();
    QVERIFY(QTest::qWaitForWindowExposed(thread.area.get()));
    thread.area->goToNewest();

    thread.log = thread.area->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
    QVERIFY(thread.log);
    QTRY_VERIFY(thread.log->findPost(RootId) && thread.log->findPost(ImagePostId));
    thread.rootPost = thread.log->findPost(RootId);
    thread.secondPost = thread.log->findPost(ImagePostId);
    QTRY_VERIFY(thread.rootPost->isVisible() && thread.secondPost->isVisible());
}

AttachedImageFile* loadedAttachment(PostWidget* post)
{
    auto* attachment = post->findChild<AttachedImageFile*>();
    if (!attachment) {
        return nullptr;
    }
    auto* preview = attachment->findChild<QLabel*>(QStringLiteral("imagePreview"));
    const bool loaded = QTest::qWaitFor(
        [preview] { return hasPixmap(preview) && preview->isVisible(); }, 5000);
    return loaded ? attachment : nullptr;
}

QTextBrowser* resolvedChannelLink(PostWidget* post)
{
    QTextBrowser* result = nullptr;
    (void)QTest::qWaitFor([&] {
        for (QTextBrowser* browser : post->findChildren<QTextBrowser*>()) {
            if (browser->isVisible()
                && browser->toPlainText().contains(QStringLiteral("Linked Channel"))) {
                result = browser;
                return true;
            }
        }
        return false;
    }, 5000);
    return result;
}

QRectF firstLineRect(QTextBrowser* browser)
{
    const QTextBlock block = browser->document()->firstBlock();
    const QTextLine line = block.layout()->lineAt(0);
    return line.naturalTextRect().translated(block.layout()->position());
}

} // namespace

class PostDragSelectionTest : public QObject
{
    Q_OBJECT

private slots:
    void cleanup()
    {
        for (QWidget* topLevel : QApplication::topLevelWidgets()) {
            if (qobject_cast<MediaViewer*>(topLevel)) {
                topLevel->close();
            }
        }
    }

    void linkHintsCancelAndActivateVisibleMessageLinks()
    {
        Thread thread;
        openThread(thread, QStringLiteral("~") + ChannelSlug, false);
        if (QTest::currentTestFailed()) return;
        auto* browser = resolvedChannelLink(thread.secondPost);
        QVERIFY(browser);
        QSignalSpy activated(browser, &QTextBrowser::anchorClicked);
        const auto overlay = [&] {
            return thread.log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"));
        };
        auto* focus = QApplication::focusWidget();
        thread.area->openLinkHints();
        QVERIFY(overlay() && overlay()->isVisible());
        QCOMPARE(QApplication::focusWidget(), focus);
        QTest::keyClick(thread.area.get(), Qt::Key_Escape);
        QVERIFY(!overlay() || !overlay()->isVisible());
        QVERIFY(activated.isEmpty());
        QVERIFY(thread.area->isVisible());
        thread.area->openLinkHints();
        QTest::keyClick(thread.area.get(), Qt::Key_A);
        QCOMPARE(activated.count(), 1);
        QVERIFY(!activated.first().first().toUrl().isEmpty());
    }

    void authorMention_data()
    {
        QTest::addColumn<bool>("channel");
        QTest::newRow("channel") << true;
        QTest::newRow("thread") << false;
    }

    void authorMention()
    {
        QFETCH(bool, channel);
        Thread chat;
        openThread(chat, QStringLiteral("Reply"), false, channel);
        if (QTest::currentTestFailed()) return;
        auto* author = chat.rootPost->findChild<QLabel*>(QStringLiteral("authorName"));
        auto* editor = chat.area->composer();
        QVERIFY(author && editor);
        chat.area->activateWindow();
        QTRY_VERIFY(author->isVisible() && editor->isVisible() && !editor->isReadOnly());
        QSignalSpy opened(chat.area.get(), &ChatArea::threadToggleRequested);
        const auto click = [&] {
            QTest::mouseClick(chat.area->windowHandle(), Qt::LeftButton, {},
                              author->mapTo(chat.area.get(), author->rect().center()));
        };
        editor->setPlainText(QStringLiteral("Hello world"));
        auto cursor = editor->textCursor();
        cursor.setPosition(5);
        editor->setTextCursor(cursor);
        click();
        QCOMPARE(editor->toPlainText(), QStringLiteral("Hello @tester world"));
        QCOMPARE(editor->textCursor().position(), 14);
        QTRY_VERIFY(editor->hasFocus());
        editor->undo();
        QCOMPARE(editor->toPlainText(), QStringLiteral("Hello world"));

        editor->setPlainText(QStringLiteral("@"));
        editor->moveCursor(QTextCursor::End);
        QTest::mouseClick(author, Qt::LeftButton, Qt::ControlModifier);
        QCOMPARE(editor->toPlainText(), QStringLiteral("@"));
        QTest::mouseClick(author, Qt::LeftButton);
        QCOMPARE(editor->toPlainText(), QStringLiteral("@tester "));
        editor->setReadOnly(true);
        QTest::mouseClick(author, Qt::LeftButton);
        QCOMPARE(editor->toPlainText(), QStringLiteral("@tester "));
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QCOMPARE(opened.count(), 0);
    }

    void linkHintsIFocusesComposer()
    {
        Thread thread;
        openThread(thread, QStringLiteral("A synthetic message"), false);
        if (QTest::currentTestFailed()) return;
        auto* composer = thread.area->findChild<QTextEdit*>(QStringLiteral("outgoingPostCreator"));
        QVERIFY(composer);
        thread.area->activateWindow();
        composer->setPlainText(QStringLiteral("Draft"));
        thread.log->setFocus();
        QTRY_VERIFY(thread.log->hasFocus());
        const auto overlay = [&] {
            return thread.log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"));
        };

        thread.area->openLinkHints();
        QVERIFY(overlay() && overlay()->isVisible());
        QTest::keyPress(thread.log, Qt::Key_I);
        QVERIFY(thread.log->hasFocus());
        QTest::keyRelease(thread.log, Qt::Key_I);
        QTRY_VERIFY(composer->hasFocus());
        QCOMPARE(composer->toPlainText(), QStringLiteral("Draft"));
        QTRY_VERIFY(!overlay() || !overlay()->isVisible());

        thread.log->setFocus();
        QTRY_VERIFY(thread.log->hasFocus());
        thread.area->openLinkHints();
        QKeyEvent press(QEvent::KeyPress, 0x0428, Qt::NoModifier, QStringLiteral("ш"));
        QKeyEvent release(QEvent::KeyRelease, 0x0428, Qt::NoModifier);
        QApplication::sendEvent(thread.log, &press);
        QApplication::sendEvent(thread.log, &release);
        QTRY_VERIFY(composer->hasFocus());
        QCOMPARE(composer->toPlainText(), QStringLiteral("Draft"));
    }

    void vimHintsPrecedeAuthorOrText_data()
    {
        QTest::addColumn<bool>("grouped");
        QTest::newRow("edited header") << false;
        QTest::newRow("grouped multiline") << true;
    }

    void vimHintsPrecedeAuthorOrText()
    {
        QFETCH(bool, grouped);
        Thread chat;
        QString message = QStringLiteral("Message B");
        if (grouped) {
            message += QStringLiteral("\n\n");
            for (int i = 0; i < 10; ++i)
                message += QStringLiteral("[L%1](https://example.invalid/%1) ").arg(i);
        }
        openThread(chat, message, false, true, !grouped);
        if (QTest::currentTestFailed()) return;
        chat.area->resize(480, 600);
        chat.secondPost->setAuthorRunContinuation(grouped);
        QApplication::processEvents();
        QCOMPARE(chat.secondPost->authorRunContinuation(), grouped);
        const auto geometry = chat.secondPost->geometry();
        chat.area->openLinkHints(grouped ? ChatArea::HintMode::FollowTab : ChatArea::HintMode::Follow);
        auto* overlay = chat.log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"));
        QVERIFY(overlay && overlay->isVisible());
        QImage image(overlay->size(), QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        for (auto* post : {chat.rootPost, chat.secondPost}) {
            QPoint start;
            if (grouped && post == chat.secondPost) {
                auto* browser = post->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
                QVERIFY(browser);
                start = browser->viewport()->mapTo(overlay->parentWidget(),
                    browser->cursorRect(QTextCursor(browser->document())).center());
            } else {
                auto* author = post->findChild<QLabel*>(QStringLiteral("authorName"));
                QVERIFY(author && author->isVisible());
                start = author->mapTo(overlay->parentWidget(), QPoint(0, author->rect().center().y()));
            }
            QVERIFY(image.rect().contains(start - QPoint(8, 0)));
            QCOMPARE(image.pixelColor(start - QPoint(3, 0)).alpha(), 0);
            QCOMPARE(image.pixelColor(start - QPoint(8, 0)), QColor(255, 216, 64));
        }
        QCOMPARE(chat.secondPost->geometry(), geometry);
    }

    void vimHintsFollowInlineTargetsAndThreadButton_data()
    {
        QTest::addColumn<QString>("message");
        QTest::newRow("link") << QStringLiteral("See [sample link](https://example.invalid/) for details");
        QTest::newRow("mention") << QStringLiteral("See @usera for details");
    }

    void vimHintsFollowInlineTargetsAndThreadButton()
    {
        QFETCH(QString, message);
        Thread chat;
        openThread(chat, message, false, true);
        if (QTest::currentTestFailed()) return;
        auto* chip = chat.rootPost->threadHintAnchor();
        QVERIFY(chip && chip->objectName() == QStringLiteral("threadReactionChip"));
        auto* browser = chat.secondPost->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        const int y = browser->cursorRect(QTextCursor(browser->document())).center().y();
        int right = browser->viewport()->width() - 1;
        while (right >= 0 && browser->anchorAt(QPoint(right, y)).isEmpty()) --right;
        QVERIFY(right >= 0);
        chat.area->openLinkHints(ChatArea::HintMode::Follow);
        auto* overlay = chat.log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"));
        QVERIFY(overlay);
        QImage image(overlay->size(), QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        for (const auto edge : {chip->mapTo(chat.log->viewport(), QPoint(chip->width(), chip->rect().center().y())),
                                browser->viewport()->mapTo(chat.log->viewport(), QPoint(right + 1, y))}) {
            QCOMPARE(image.pixelColor(edge).alpha(), 0);
            int gap = 0;
            while (gap < 10 && !image.pixelColor(edge + QPoint(gap, 0)).alpha()) ++gap;
            QVERIFY2(gap >= 2 && gap <= 5, qPrintable(QString::number(gap)));
        }
    }

    void vimHintsStayOnConsecutiveLines()
    {
        Thread chat;
        openThread(chat, QStringLiteral("Line A"), false, true, false, 6);
        if (QTest::currentTestFailed()) return;
        QList<QTextBrowser*> lines;
        for (int i = 0; i < 6; ++i) {
            auto* row = chat.log->findPost(QStringLiteral("row%1").arg(i));
            QVERIFY(row);
            row->setAuthorRunContinuation(true);
            auto* browser = row->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
            QVERIFY(browser);
            lines.append(browser);
        }
        QApplication::processEvents();
        chat.area->openLinkHints(ChatArea::HintMode::Follow);
        auto* overlay = chat.log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"));
        QVERIFY(overlay);
        // The interface font can be larger than the chat font.
        auto font = overlay->font();
        font.setPixelSize(26);
        overlay->setFont(font);
        QImage image(overlay->size(), QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        overlay->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
        for (auto* browser : lines) {
            const auto caret = browser->cursorRect(QTextCursor(browser->document()));
            const auto center = browser->viewport()->mapTo(chat.log->viewport(), caret.center());
            const int x = center.x() - 8;
            QCOMPARE(image.pixelColor(x, center.y()), QColor(255, 216, 64));
            QVERIFY(image.pixelColor(x, center.y() + caret.height() / 2) != QColor(255, 216, 64));
        }
    }

    void linkHintsActivateExistingAndNewThreads()
    {
        Thread channel;
        openThread(channel, QStringLiteral("Another root message"), false, true);
        if (QTest::currentTestFailed()) return;
        auto* chip = channel.rootPost->threadHintAnchor();
        QVERIFY(chip);
        QCOMPARE(chip->objectName(), QStringLiteral("threadReactionChip"));
        auto* body = channel.secondPost->threadHintAnchor();
        QVERIFY(body);
        QCOMPARE(body->objectName(), QStringLiteral("postBody"));

        auto* messageClick = MLOptions::instance()->optionObject<bool>(
            ThreadNavigation::messageClickKey, true);
        const auto savedClick = messageClick->value();
        const auto restoreClick = qScopeGuard([&] { messageClick->setValue(savedClick); });
        messageClick->setValue(false);
        QSignalSpy explicitOpen(channel.area.get(), &ChatArea::threadToggleRequested);
        channel.secondPost->activateDefault();
        QCOMPARE(explicitOpen.count(), 0);
        QTest::mouseClick(chip, Qt::LeftButton);
        QCOMPARE(explicitOpen.count(), 1);
        QCOMPARE(explicitOpen.first().first().toString(), RootId);

        auto* middleClick = MLOptions::instance()->optionObject<bool>(
            ThreadNavigation::middleClickKey, true);
        const auto saved = middleClick->value();
        const auto restore = qScopeGuard([&] { middleClick->setValue(saved); });
        QSignalSpy tabs(&channel.account->navigation(), &AppNavigationService::tabRequested);
        middleClick->setValue(false);
        QCOMPARE(ThreadNavigation::middleClick(), false);
        QTest::mouseClick(chip, Qt::MiddleButton);
        QCOMPARE(tabs.count(), 0);
        // The explicit menu command is independent of the mouse shortcut.
        const auto openFromMenu = [](QWidget* target, PostWidget* row) {
            QTimer::singleShot(0, row, [row] {
                const auto menus = row->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
                for (auto* menu : menus) {
                    if (!menu->isVisible()) continue;
                    menu->close();
                    if (auto* action = menu->findChild<QAction*>("openThreadInTabAction"))
                        action->trigger();
                }
            });
            const auto pos = target->rect().center();
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, target->mapToGlobal(pos));
            QApplication::sendEvent(target, &event);
        };
        openFromMenu(chip, channel.rootPost);
        QCOMPARE(tabs.count(), 1);
        QCOMPARE(tabs.first().at(0).toString(), QStringLiteral("channel"));
        QCOMPARE(tabs.takeFirst().at(1).toString(), RootId);
        openFromMenu(body, channel.secondPost);
        QCOMPARE(tabs.count(), 1);
        QCOMPARE(tabs.takeFirst().at(1).toString(), ImagePostId);
        middleClick->setValue(true);
        QCOMPARE(ThreadNavigation::middleClick(), true);
        QTest::mouseClick(chip, Qt::MiddleButton);
        QCOMPARE(tabs.count(), 1);
        QCOMPARE(tabs.takeFirst().at(1).toString(), RootId);
        QTest::mouseClick(body, Qt::MiddleButton);
        QCOMPARE(tabs.count(), 1);
        QCOMPARE(tabs.takeFirst().at(1).toString(), ImagePostId);

        QSignalSpy toggled(channel.area.get(), &ChatArea::threadToggleRequested);
        channel.area->openLinkHints();
        QTest::keyClick(channel.area.get(), Qt::Key_A);
        QCOMPARE(toggled.count(), 1);
        QCOMPARE(toggled.takeFirst().first().toString(), RootId);

        channel.area->openLinkHints();
        QTest::keyClick(channel.area.get(), Qt::Key_S);
        QCOMPARE(toggled.count(), 1);
        QCOMPARE(toggled.takeFirst().first().toString(), ImagePostId);

        // The thread chip follows directly, independent of mouse shortcuts.
        middleClick->setValue(false);
        for (auto mode : {ChatArea::HintMode::Follow, ChatArea::HintMode::FollowTab}) {
            for (bool reverse : {false, true}) {
                channel.area->openLinkHints(mode);
                QTimer guard;
                guard.setSingleShot(true);
                connect(&guard, &QTimer::timeout, channel.area.get(), [] {
                    if (auto* menu = QApplication::activePopupWidget()) menu->close();
                });
                guard.start(0);
                QTest::keyClick(channel.area.get(), Qt::Key_S, reverse ? Qt::ShiftModifier : Qt::NoModifier);
                const bool newTab = (mode == ChatArea::HintMode::FollowTab) != reverse;
                QCOMPARE(tabs.count(), newTab ? 1 : 0);
                QCOMPARE(toggled.count(), newTab ? 0 : 1);
                if (newTab) {
                    QCOMPARE(tabs.first().at(0).toString(), QStringLiteral("channel"));
                    QCOMPARE(tabs.takeFirst().at(1).toString(), RootId);
                } else {
                    QCOMPARE(toggled.takeFirst().first().toString(), RootId);
                }
            }
        }
    }

    void menuHintsTargetMessagesInChannelAndThread()
    {
        for (bool channelMode : {true, false}) {
            Thread chat;
            openThread(chat, QStringLiteral("Message B"), false, channelMode);
            if (QTest::currentTestFailed()) return;
            QSignalSpy toggled(chat.area.get(), &ChatArea::threadToggleRequested);
            chat.area->openLinkHints();
            QTest::keyClick(chat.area.get(), Qt::Key_M);
            bool found = false;
            QTimer inspect;
            inspect.setSingleShot(true);
            connect(&inspect, &QTimer::timeout, chat.area.get(), [&] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if (!menu) return;
                auto* follow = menu->findChild<QAction*>("postThreadFollowAction");
                found = menu->parentWidget() == chat.secondPost && follow
                    && follow->text().endsWith(QStringLiteral("\tF"));
                auto* current = menu->findChild<QAction*>("openThreadInCurrentTabAction");
                if (current) QCOMPARE(current->property("matterleastMenuIconPath").toString(),
                                      QStringLiteral(":/icons/message-balloon"));
                found = found && (channelMode ? current && !current->isVisible() : !current);
                auto* open = menu->findChild<QAction*>("openThreadComboAction");
                found = found && (channelMode ? open && open->text().endsWith(QStringLiteral("\tt │ T"))
                                              : !open);
                menu->close();
            });
            inspect.start(0);
            QTest::keyClick(chat.area.get(), Qt::Key_S);
            QVERIFY(found);
            found = false;
            chat.area->openLinkHints(ChatArea::HintMode::Follow);
            inspect.start(0);
            QTest::keyClick(chat.area.get(), channelMode ? Qt::Key_D : Qt::Key_S);
            QVERIFY(found);
            QCOMPARE(toggled.size(), 0);
            if (channelMode) {
                const auto invoke = [&](Qt::Key key, QString suffix = QStringLiteral("\tt │ T"), bool tabOnly = false) {
                    const bool combo = !suffix.isNull();
                    chat.area->openLinkHints(ChatArea::HintMode::FollowTab);
                    bool matched = false;
                    QTimer inspectMenu;
                    inspectMenu.setSingleShot(true);
                    connect(&inspectMenu, &QTimer::timeout, chat.area.get(), [&] {
                        auto* menu = QApplication::activePopupWidget();
                        if (!menu) return;
                        auto* combined = menu->findChild<QAction*>("openThreadComboAction");
                        auto* normal = menu->findChild<QAction*>("openThreadAction");
                        auto* tab = menu->findChild<QAction*>("openThreadInTabAction");
                        matched = combined && normal && tab && combined->isVisible() == combo
                            && normal->property("contextEntry").toString() == ContextMenus::Id::OpenThread
                            && tab->property("contextEntry").toString() == ContextMenus::Id::OpenTab
                            && normal->isVisible() != combo && tab->isVisible() != combo
                            && (!combo || combined->text() == (tabOnly ? tab : normal)->text() + suffix);
                        // Exercise the row's default action independently of its configured shortcut.
                        if (key == Qt::Key_Return && combined) {
                            if (auto* popup = qobject_cast<QMenu*>(menu))
                                popup->setActiveAction(combined);
                        }
                        QTest::keyClick(menu, key);
                        menu->close();
                    });
                    inspectMenu.start(0);
                    QTest::keyClick(chat.area.get(), Qt::Key_A);
                    return matched;
                };
                QVERIFY(invoke(Qt::Key_T));
                QCOMPARE(toggled.count(), 1);
                QCOMPARE(toggled.first().first().toString(), RootId);

                auto* prefs = ContextMenus::preferences();
                const auto old = prefs->value();
                const auto restore = qScopeGuard([&] { prefs->setValue(old); });
                prefs->setValue(QVariantMap{{"message/openCurrentTab/hidden", false},
                                            {"message/openCurrentTab", "C"}});
                QSignalSpy current(chat.area.get(), &ChatArea::threadInCurrentTabRequested);
                QVERIFY(invoke(Qt::Key_C));
                QCOMPARE(current.count(), 1);
                QCOMPARE(current.first().first().toString(), RootId);
                QCOMPARE(toggled.count(), 1);

                prefs->setValue(QVariantMap{{"message/openCombo/hidden", false},
                                            {"message/openThread/hidden", true},
                                            {"message/openTab/hidden", true},
                                            {"message/openThread", "X"}, {"message/openTab", "Y"}});
                QSignalSpy tabs(&chat.account->navigation(), &AppNavigationService::tabRequested);
                QVERIFY(invoke(Qt::Key_X, QStringLiteral("\tx │ y")));
                QCOMPARE(toggled.count(), 2);
                QCOMPARE(tabs.count(), 0);
                QVERIFY(invoke(Qt::Key_Y, QStringLiteral("\tx │ y")));
                QCOMPARE(toggled.count(), 2);
                QCOMPARE(tabs.count(), 1);
                QCOMPARE(tabs.first().at(1).toString(), RootId);

                auto bindings = prefs->value().toMap();
                bindings.insert("message/openThread", QString());
                prefs->setValue(bindings);
                QVERIFY(invoke(Qt::Key_Y, QStringLiteral("\ty"), true));
                QVERIFY(invoke(Qt::Key_Return, QStringLiteral("\ty"), true));
                QCOMPARE(tabs.count(), 3);
                QCOMPARE(toggled.count(), 2);
                bindings.insert("message/openTab", QString());
                prefs->setValue(bindings);
                QVERIFY(invoke(Qt::Key_Return, QStringLiteral("")));
                QCOMPARE(toggled.count(), 3);
                bindings.insert("message/openThread", "X");
                prefs->setValue(bindings);
                QVERIFY(invoke(Qt::Key_X, QStringLiteral("\tx")));
                QCOMPARE(toggled.count(), 4);
            }
        }
    }

    void linkHintsKeepModeWhileScrolling()
    {
        Thread thread;
        openThread(thread, QStringLiteral("A synthetic line of text\n").repeated(20), false);
        if (QTest::currentTestFailed()) return;
        thread.area->resize(650, 300);
        auto* bar = thread.log->verticalScrollBar();
        QTRY_VERIFY(bar->maximum() > bar->minimum());
        thread.log->scrollToEnd();
        QTRY_COMPARE(bar->value(), bar->maximum());
        const auto before = bar->value();

        // With the title scrolled away, Vim uses the first visible text line.
        auto* browser = thread.secondPost->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        auto* view = browser->viewport();
        QTRY_VERIFY(view->visibleRegion().boundingRect().top() > 0);
        QCOMPARE(thread.secondPost->headerHintAnchor({browser}), view);

        thread.area->openLinkHints();
        const auto overlay = [&] {
            return thread.log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"));
        };
        QVERIFY(overlay() && overlay()->isVisible());
        QTest::keyClick(thread.area.get(), Qt::Key_PageUp);
        QTRY_VERIFY(bar->value() < before);
        QVERIFY(overlay() && overlay()->isVisible());
        // A viewport resize during hint mode invalidates only its targets.
        const QPointer<QWidget> originalOverlay(overlay());
        thread.area->resize(720, 360);
        QTRY_VERIFY(originalOverlay && originalOverlay->isVisible());
        QTRY_COMPARE(originalOverlay->geometry(), thread.log->viewport()->rect());
        QTest::keyClick(thread.area.get(), Qt::Key_Escape);
        QVERIFY(!overlay() || !overlay()->isVisible());
    }

    void dragOutOfPostSelectsMessages_data()
    {
        QTest::addColumn<QString>("start");
        QTest::newRow("beside image") << QStringLiteral("besideImage");
        QTest::newRow("on image") << QStringLiteral("onImage");
        QTest::newRow("beside channel link") << QStringLiteral("besideChannelLink");
        QTest::newRow("on channel link") << QStringLiteral("onChannelLink");
    }

    void dragOutOfPostSelectsMessages()
    {
        QFETCH(QString, start);
        const bool channelPost = start.contains(QStringLiteral("Channel"));

        Thread thread;
        openThread(thread,
                   channelPost ? QStringLiteral("~") + ChannelSlug : QString(),
                   !channelPost);
        if (QTest::currentTestFailed()) {
            return;
        }
        ChatArea& area = *thread.area;

        QPoint pressPoint;
        if (channelPost) {
            QTextBrowser* browser = resolvedChannelLink(thread.secondPost);
            QVERIFY(browser);
            const QRectF line = firstLineRect(browser);
            const QPoint local = start == QStringLiteral("onChannelLink")
                ? line.center().toPoint()
                : QPoint(qRound(line.right()) + 60, qRound(line.center().y()));
            QVERIFY(browser->viewport()->rect().contains(local));
            pressPoint = browser->viewport()->mapTo(&area, local);
        } else {
            AttachedImageFile* attachment = loadedAttachment(thread.secondPost);
            QVERIFY(attachment);
            pressPoint = start == QStringLiteral("onImage")
                ? attachment->mapTo(&area, attachment->rect().center())
                : attachment->mapTo(&area, QPoint(attachment->width() + 80,
                                                  attachment->height() / 2));
        }
        QTest::qWait(50);

        const QRect secondRect(thread.secondPost->mapTo(&area, QPoint()),
                               thread.secondPost->size());
        QVERIFY(secondRect.contains(pressPoint));
        const QPoint abovePost =
            thread.rootPost->mapTo(&area, thread.rootPost->rect().center());

        QWindow* window = area.windowHandle();
        QTest::mousePress(window, Qt::LeftButton, {}, pressPoint);
        // Moving inside the first post keeps ordinary text interaction.
        const QPoint insideFirst(pressPoint.x(), secondRect.top() + 2);
        QTest::mouseMove(window, pressPoint + QPoint(0, -1));
        QTest::mouseMove(window, insideFirst);
        QVERIFY(!thread.log->isMessageSelectionMode());

        // Leaving the first post starts message selection.
        QTest::mouseMove(window, QPoint(insideFirst.x(), secondRect.top() - 2));
        QVERIFY(thread.log->isMessageSelectionMode());
        QVERIFY(thread.secondPost->wholeMessageSelected());
        QVERIFY(thread.secondPost->getSelectedText().isEmpty());

        QTest::mouseMove(window, abovePost);
        QVERIFY(thread.secondPost->wholeMessageSelected());
        QVERIFY(thread.rootPost->wholeMessageSelected());

        QTest::mouseRelease(window, Qt::LeftButton, {}, abovePost);
        QVERIFY(thread.secondPost->wholeMessageSelected());
        QVERIFY(thread.rootPost->wholeMessageSelected());
        QTest::qWait(200);
        QVERIFY(!previewOpen());
    }

    void textSelectionIsExclusiveWithinChatLog()
    {
        Thread thread;
        openThread(thread, QStringLiteral("Second selectable message\n\n```\ncode sample\n```"), false);
        if (QTest::currentTestFailed())
            return;
        auto* first = thread.rootPost->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        auto* second = thread.secondPost->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        auto* code = thread.secondPost->findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(first);
        QVERIFY(second);
        QVERIFY(code);
        auto* area = thread.area.get();
        auto* window = area->windowHandle();
        const auto select = [&](QTextBrowser* browser) {
            const QRectF line = firstLineRect(browser);
            const QPoint start = browser->viewport()->mapTo(area,
                QPoint(qRound(line.left()) + 2, qRound(line.center().y())));
            const QPoint end = browser->viewport()->mapTo(area,
                QPoint(qRound(line.right()) - 2, qRound(line.center().y())));
            QTest::mousePress(window, Qt::LeftButton, {}, start);
            QTest::mouseMove(window, end);
            QTest::mouseRelease(window, Qt::LeftButton, {}, end);
        };
        select(first);
        QVERIFY(first->textCursor().hasSelection());
        select(second);
        QVERIFY(!first->textCursor().hasSelection());
        QVERIFY(second->textCursor().hasSelection());
        QVERIFY(!thread.log->isMessageSelectionMode());

        // Another editor in the same post must also clear the old selection.
        QTest::mouseClick(window, Qt::LeftButton, {},
            code->viewport()->mapTo(area, code->cursorRect().center()));
        QVERIFY(!second->textCursor().hasSelection());
        code->selectAll();
        QVERIFY(code->textCursor().hasSelection());
        select(first);
        QVERIFY(!code->textCursor().hasSelection());
        QVERIFY(first->textCursor().hasSelection());

        // A press on empty chat-log space is not associated with any post.
        auto* viewport = thread.log->viewport();
        QPoint empty;
        bool found = false;
        for (int y = 1; y < viewport->height() - 1; ++y) {
            const QPoint candidate(viewport->width() / 2, y);
            // The height index clamps to the nearest logical row even
            // outside the content. QWidget hit-testing is authoritative.
            if (!viewport->childAt(candidate)) {
                empty = candidate;
                found = true;
                break;
            }
        }
        QVERIFY(found);
        QTest::mouseClick(window, Qt::LeftButton, {}, viewport->mapTo(area, empty));
        QVERIFY(!first->textCursor().hasSelection());
        QVERIFY(!second->textCursor().hasSelection());
        QVERIFY(!code->textCursor().hasSelection());
        QVERIFY(!thread.log->isMessageSelectionMode());
    }

    void laterPostsJoinSelectionOnEnter()
    {
        Thread thread;
        openThread(thread, QStringLiteral("~") + ChannelSlug, false);
        if (QTest::currentTestFailed()) {
            return;
        }
        ChatArea& area = *thread.area;
        QTextBrowser* rootBrowser = nullptr;
        QTRY_VERIFY((rootBrowser = thread.rootPost->findChild<QTextBrowser*>(
                         QStringLiteral("messageRichText"))));
        QTest::qWait(50);

        const QPoint onRootText =
            rootBrowser->viewport()->mapTo(&area, firstLineRect(rootBrowser).center().toPoint());
        const QRect rootRect(thread.rootPost->mapTo(&area, QPoint()), thread.rootPost->size());
        const QPoint secondTop(onRootText.x(),
                               thread.secondPost->mapTo(&area, QPoint()).y() + 2);

        QWindow* window = area.windowHandle();
        QTest::mousePress(window, Qt::LeftButton, {}, onRootText);
        QTest::mouseMove(window, onRootText + QPoint(30, 0));
        QVERIFY(!thread.log->isMessageSelectionMode());
        QVERIFY(!thread.rootPost->getSelectedText().isEmpty());

        QTest::mouseMove(window, QPoint(onRootText.x(), rootRect.bottom() + 1));
        QVERIFY(thread.log->isMessageSelectionMode());
        QVERIFY(thread.rootPost->getSelectedText().isEmpty());

        QTest::mouseMove(window, secondTop);
        QVERIFY(thread.rootPost->wholeMessageSelected());
        QVERIFY(thread.secondPost->wholeMessageSelected());

        // Returning to the original text restores its selection without
        // removing the checkbox gutter until the release.
        const QPoint returnPoint = rootBrowser->viewport()->mapTo(
            &area, firstLineRect(rootBrowser).center().toPoint() + QPoint(30, 0));
        QTest::mouseMove(window, returnPoint);
        QVERIFY(thread.log->isMessageSelectionMode());
        QVERIFY(thread.rootPost->wholeMessageSelectionMode());
        QVERIFY(!thread.rootPost->wholeMessageSelected());
        QVERIFY(!thread.secondPost->wholeMessageSelected());
        QVERIFY(!thread.rootPost->getSelectedText().isEmpty());

        // Leaving again resumes whole-message selection.
        QTest::mouseMove(window, secondTop);
        QVERIFY(thread.rootPost->wholeMessageSelected());
        QVERIFY(thread.secondPost->wholeMessageSelected());
        QVERIFY(thread.rootPost->getSelectedText().isEmpty());
        QTest::mouseMove(window, returnPoint);
        const QString selected = thread.rootPost->getSelectedText();
        QVERIFY(!selected.isEmpty());
        QTest::mouseRelease(window, Qt::LeftButton, {}, returnPoint);
        QVERIFY(!thread.log->isMessageSelectionMode());
        QVERIFY(!thread.rootPost->wholeMessageSelectionMode());
        QCOMPARE(thread.rootPost->getSelectedText(), selected);
    }

    void draggingProfileCloseDoesNotSelectPosts()
    {
        Thread thread;
        openThread(thread, QStringLiteral("second message"), false);
        if (QTest::currentTestFailed()) {
            return;
        }
        BackendUser* user = thread.backend->getStorage().getUserById(QStringLiteral("user"));
        QVERIFY(user);

        // A profile is a separate window even though it is parented to a post.
        UserProfileDialog profile(*thread.account, *user, thread.rootPost);
        profile.show();
        QVERIFY(QTest::qWaitForWindowExposed(&profile));
        auto* buttons = profile.findChild<QDialogButtonBox*>();
        QVERIFY(buttons);
        QPushButton* closeButton = buttons->button(QDialogButtonBox::Close);
        QVERIFY(closeButton);

        const QPoint start = closeButton->mapTo(
            &profile, closeButton->rect().center());
        QWindow* window = profile.windowHandle();
        QVERIFY(window);
        QTest::mousePress(window, Qt::LeftButton, {}, start);
        QTest::mouseMove(window, start + QPoint(0, -8));
        QVERIFY(!thread.log->isMessageSelectionMode());
        QTest::mouseMove(window, start + QPoint(0, -18));
        QVERIFY(!thread.log->isMessageSelectionMode());
        QTest::mouseRelease(window, Qt::LeftButton, {}, start + QPoint(0, -18));
        QVERIFY(!thread.log->isMessageSelectionMode());
    }

    void draggingCodeBlockScrollbarDoesNotSelectPosts()
    {
        Thread thread;
        const QString code = QStringLiteral("```cpp\n")
            + QString(400, QLatin1Char('W')) + QStringLiteral("\n```");
        openThread(thread, code, false);
        if (QTest::currentTestFailed()) {
            return;
        }

        auto* editor = thread.secondPost->findChild<QPlainTextEdit*>(
            QStringLiteral("messageCodeBlock"));
        QVERIFY(editor);
        QScrollBar* scrollbar = editor->horizontalScrollBar();
        QVERIFY(scrollbar);
        QTRY_VERIFY(scrollbar->isVisible() && scrollbar->maximum() > 0);
        const QPoint origin = scrollbar->mapTo(
            thread.area.get(), scrollbar->rect().center());
        const QPoint otherPost = thread.rootPost->mapTo(
            thread.area.get(), thread.rootPost->rect().center());

        QWindow* window = thread.area->windowHandle();
        QTest::mousePress(window, Qt::LeftButton, {}, origin);
        QTest::mouseMove(window, origin + QPoint(12, 0));
        QVERIFY(!thread.log->isMessageSelectionMode());
        QTest::mouseMove(window, otherPost);
        QVERIFY(!thread.log->isMessageSelectionMode());
        QTest::mouseRelease(window, Qt::LeftButton, {}, otherPost);
        QVERIFY(!thread.log->isMessageSelectionMode());
    }

    void defaultClickDoesNotStealTextSelectionOrControls()
    {
        Thread thread;
        openThread(thread, QStringLiteral("second message"), false);
        if (QTest::currentTestFailed()) {
            return;
        }
        // Collection rows use the default activation signal rather than
        // opening a thread directly. Exercise the same real window dispatch.
        QWidget window;
        auto* layout = new QVBoxLayout(&window);
        auto* row = new PostWidget(*thread.account, thread.rootPost->post,
                                   &window, nullptr);
        layout->addWidget(row);
        auto* button = new QPushButton(QStringLiteral("Control"), row);
        button->setGeometry(0, 0, 70, 22);
        button->raise();
        button->show();
        window.resize(700, 200);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* browser = row->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        QSignalSpy activation(row, &PostWidget::defaultActivated);
        QSignalSpy clicked(button, &QPushButton::clicked);
        QWindow* handle = window.windowHandle();
        const QPoint textPoint = browser->viewport()->mapTo(
            &window, firstLineRect(browser).center().toPoint());
        QTest::mouseClick(handle, Qt::LeftButton, {}, textPoint);
        QTRY_COMPARE(activation.size(), 1);
        QTest::mouseClick(handle, Qt::LeftButton, {},
                          button->mapTo(&window, button->rect().center()));
        QCOMPARE(clicked.size(), 1);
        QCOMPARE(activation.size(), 1);
        QTest::mousePress(handle, Qt::LeftButton, {}, textPoint);
        QTest::mouseMove(handle, textPoint + QPoint(35, 0));
        QTest::mouseRelease(handle, Qt::LeftButton, {}, textPoint + QPoint(35, 0));
        QVERIFY(!row->getSelectedText().isEmpty());
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QCOMPARE(activation.size(), 1);
    }

    void avatarClickDoesNotOpenThread()
    {
        Thread thread;
        openThread(thread, QStringLiteral("second message"), false);
        if (QTest::currentTestFailed()) return;
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        auto* messageClick = MLOptions::instance()->optionObject<bool>(
            ThreadNavigation::messageClickKey, true);
        const auto savedTheme = theme->value();
        const auto savedClick = messageClick->value();
        const auto restore = qScopeGuard([&] {
            theme->setValue(savedTheme);
            messageClick->setValue(savedClick);
        });
        theme->setValue(QStringLiteral("modern"));
        messageClick->setValue(true);
        ChatArea channelArea(thread.account, thread.area->getChannel(), QString(), false);
        QWidget window;
        auto* layout = new QVBoxLayout(&window);
        auto* row = new PostWidget(*thread.account, thread.rootPost->post, &window, &channelArea);
        layout->addWidget(row);
        window.resize(700, 200);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* avatar = row->findChild<ClickableLabel*>(QStringLiteral("authorAvatar"));
        QVERIFY(avatar && avatar->isVisible() && !avatar->size().isEmpty());
        // Observe the profile request without a popup taking the mouse grab.
        QObject::disconnect(avatar, SIGNAL(clicked()), row, SLOT(on_authorAvatar_clicked()));
        QSignalSpy profile(avatar, &ClickableLabel::clicked);
        QSignalSpy activation(&channelArea, &ChatArea::threadToggleRequested);
        const auto center = avatar->rect().center();
        QTest::mouseClick(window.windowHandle(), Qt::LeftButton, {}, avatar->mapTo(&window, center));
        QCOMPARE(profile.size(), 1);
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QCOMPARE(activation.size(), 0);
    }

    void bubbleDefaultClickIsLimitedToTheBody()
    {
        Thread thread;
        openThread(thread, QStringLiteral("second message"), false);
        if (QTest::currentTestFailed()) return;
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = theme->value();
        const auto restore = qScopeGuard([&] { theme->setValue(saved); });
        theme->setValue(QStringLiteral("bubble"));
        // The nullptr overload constructs a thread, even with an empty root ID.
        // Use the channel constructor without starting another timeline load.
        ChatArea channelArea(thread.account, thread.area->getChannel(), QString(), false);
        QVERIFY(!channelArea.isThread);
        QWidget window;
        auto* layout = new QVBoxLayout(&window);
        auto* row = new PostWidget(*thread.account, thread.rootPost->post, &window, &channelArea);
        layout->addWidget(row);
        window.resize(1000, 200);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* body = row->findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(body);
        QSignalSpy activation(&channelArea, &ChatArea::threadToggleRequested);
        auto* messageClick = MLOptions::instance()->optionObject<bool>(
            ThreadNavigation::messageClickKey, true);
        const auto savedClick = messageClick->value();
        const auto restoreClick = qScopeGuard([&] { messageClick->setValue(savedClick); });
        auto* handle = window.windowHandle();
        // Use an empty point outside the compact body, independent of RTL.
        const int outsideX = body->geometry().center().x() < row->width() / 2
            ? row->width() - 5 : 5;
        const QPoint outside(outsideX, row->height() / 2);
        QVERIFY(!row->containsDefaultClick(outside));
        QTest::mouseClick(handle, Qt::LeftButton, {}, row->mapTo(&window, outside));
        QCOMPARE(activation.size(), 0);
        auto* browser = row->findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        messageClick->setValue(false);
        QTest::mouseClick(handle, Qt::LeftButton, {},
            browser->viewport()->mapTo(&window, firstLineRect(browser).center().toPoint()));
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QCOMPARE(activation.size(), 0);
        messageClick->setValue(true);
        QTest::mouseClick(handle, Qt::LeftButton, {},
            browser->viewport()->mapTo(&window, firstLineRect(browser).center().toPoint()));
        QTRY_COMPARE(activation.size(), 1);
        QCOMPARE(activation.at(0).at(0).toString(), RootId);
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QTest::mouseClick(handle, Qt::LeftButton, {},
            browser->viewport()->mapTo(&window, firstLineRect(browser).center().toPoint()));
        QTRY_COMPARE(activation.size(), 2);
        QCOMPARE(activation.at(1).at(0).toString(), RootId);
        QTest::qWait(QApplication::doubleClickInterval() + 30);

        // Deliver the explicit double-click/third-press sequence to the text
        // viewport. Window-level QTest clicks may synthesize different click
        // counts depending on platform timestamps.
        auto* viewport = browser->viewport();
        const auto line = firstLineRect(browser);
        const QPoint textPoint(qRound(line.left()) + 5, qRound(line.center().y()));
        const auto sendTextEvent = [&](QEvent::Type type) {
            QMouseEvent event(type, QPointF(textPoint), QPointF(viewport->mapTo(&window, textPoint)),
                              QPointF(viewport->mapToGlobal(textPoint)), Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(viewport, &event);
        };
        const auto textClick = [&] {
            sendTextEvent(QEvent::MouseButtonPress);
            sendTextEvent(QEvent::MouseButtonRelease);
        };
        const auto doubleClickWord = [&] {
            textClick();
            sendTextEvent(QEvent::MouseButtonDblClick);
            sendTextEvent(QEvent::MouseButtonRelease);
        };
        doubleClickWord();
        const auto word = browser->textCursor().selectedText();
        QVERIFY(!word.trimmed().isEmpty());
        textClick();
        QVERIFY(browser->textCursor().selectedText().trimmed().size() > word.trimmed().size());
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QCOMPARE(activation.size(), 2);

        // Reproduce a third release which the editor leaves unselected and
        // propagates to the enclosing post (for example after a selection reset).
        doubleClickWord();
        sendTextEvent(QEvent::MouseButtonPress);
        auto cursor = browser->textCursor();
        cursor.clearSelection();
        browser->setTextCursor(cursor);
        sendTextEvent(QEvent::MouseButtonRelease);
        QVERIFY(browser->textCursor().selectedText().trimmed().size() > word.trimmed().size());
        QTest::qWait(QApplication::doubleClickInterval() + 30);
        QCOMPARE(activation.size(), 2);

        // The next independent click still opens the thread after the usual delay.
        QTest::mouseClick(handle, Qt::LeftButton, {}, viewport->mapTo(&window, textPoint));
        QCOMPARE(activation.size(), 2);
        QTRY_COMPARE(activation.size(), 3);
        QCOMPARE(activation.at(2).at(0).toString(), RootId);
    }

    void clickOnImageStillOpensPreview()
    {
        Thread thread;
        openThread(thread, QString(), true);
        if (QTest::currentTestFailed()) {
            return;
        }
        AttachedImageFile* attachment = loadedAttachment(thread.secondPost);
        QVERIFY(attachment);
        QTest::qWait(50);

        QTest::mouseClick(thread.area->windowHandle(), Qt::LeftButton, {},
                          attachment->mapTo(thread.area.get(), attachment->rect().center()));
        QTRY_VERIFY(previewOpen());
        QVERIFY(!thread.log->isMessageSelectionMode());
    }
};

QTEST_MAIN(PostDragSelectionTest)
#include "PostDragSelectionTest.moc"
