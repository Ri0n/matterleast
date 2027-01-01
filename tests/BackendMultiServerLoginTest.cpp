#include <QTabBar>
#include <QtTest>

#include <QEvent>
#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include "login/LoginDialog.h"
#include <QStandardPaths>
#include <QStackedWidget>
#include <QSplitter>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUuid>

#include "AvatarTestData.h"
#include "FakeMattermostServer.h"
#include "backend/ChannelBookmarks.h"
#include "preview-window/MediaViewer.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Backend.h"
#include "backend/UserPreferencesSync.h"
#include "channel-tree/SidebarChannelSources.h"
#include "channel-tree/SidebarQueueSources.h"
#include "backend/types/BackendTeam.h"
#include "channel-tree/SidebarItem.h"
#include "backend/MentionGroupService.h"
#include "application/UserGroupsModel.h"
#include "backend/ServerUiService.h"
#include "backend/ServerDialogSubmission.h"
#include "application/InteractiveDialogModel.h"
#include "backend/AccountManager.h"
#include "backend/Account.h"
#include "backend/SessionTokenStore.h"
#include "AccountTestSession.h"
#include "navigation/ViewNavigationSession.h"
#include "navigation/NavigationUiController.h"
#include "mainwindow.h"
#include "options/MLOptions.h"
#include "Settings.h"
#include "backend/AttachmentService.h"
#include "backend/AttachmentUploadService.h"
#include "backend/ChannelReferenceService.h"
#include "backend/Storage.h"
#include "backend/PostRepository.h"
#include "backend/FollowingModel.h"
#include "backend/ConversationsManager.h"
#include "backend/PendingPostService.h"
#include "backend/PostCreateService.h"
#include "backend/ReadReceiptService.h"
#include "backend/types/BackendChannel.h"
#include "application/PostTimeChoice.h"
#include "application/ScheduledPostPresentation.h"
#include "backend/DraftService.h"
#include "backend/LocalMessageCrypto.h"
#include "chat-area/ChannelPostSource.h"
#include "chat-area/ThreadPostSource.h"
#include "chat-area/ChatArea.h"
#include "chat-area/BookmarkBar.h"
#include "choose-emoji-dialog/EmojiPickerWidget.h"
#include <QDialogButtonBox>
#include <QMenu>
#include "chat-area/ChannelHeaderTextLabel.h"
#include "chat-area/post/MessageContentWidget.h"
#include <QLayout>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QTabWidget>
#include <QToolButton>
#include "chat-area/OutboxPostSource.h"
#include "chat-area/post/PostPermalinkService.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "navigation/AppNavigationService.h"
#include "navigation/MattermostUrlRouter.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendPost.h"
#ifdef MATTERLEAST_ENABLE_AI
#include "ai/AgentThreadSession.h"
#include "ai/AiThreadMcpServer.h"
#endif

using namespace Mattermost;

using namespace Mattermost::Test;


class BackendMultiServerLoginTest final : public QObject
{
    Q_OBJECT
private slots:
    void ephemeralProtocolEventIsIndependentOfPresentation()
    {
        Backend backend;
        QSignalSpy events(&backend, &Backend::serverEphemeralPost);
        const QJsonObject post{{QStringLiteral("message"), QStringLiteral("notice")}};
        const QJsonObject payload{{QStringLiteral("post"), post}};
        backend.handleEphemeralMessage(payload);
        QCOMPARE(events.count(), 1);

        QCOMPARE(events.at(0).at(0).toJsonObject(), post);
    }

    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("backend-multi-server-login-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

    void init()
    {
        SessionTokenStore::useInMemoryBackendForTests();
    }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void bookmarkPreviewUsesMessageCodeBlocks()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        fixture.backend.networkSession().setHost(server.origin());
        const QString channel(26, 'a');
        server.pageText = "**Title** ~channel-a\n\n```cpp\nint value = 42;\n```";
        server.channelBookmarkRows = {QJsonObject{
            {"id", QString(26, 'b')}, {"channel_id", channel}, {"type", "file"},
            {"file_id", QString(26, 'c')}, {"display_name", "Page A"},
            {"file", QJsonObject{{"name", "page.md"}, {"size", int(server.pageText.size())}}}}};
        QWidget host;
        ChannelHeaderTextLabel header(&host);
        header.setLinkTeamName("team-a");
        BookmarkBar bar(fixture.account, header, &host);
        bar.resize(640, 40);
        bar.bind(&fixture.backend, channel);
        host.show();
        QTRY_VERIFY(bar.isVisible());
        QToolButton* button = nullptr;
        for (auto* item : bar.findChildren<QToolButton*>())
            if (item->accessibleName() == "Page A") button = item;
        QVERIFY(button);
        button->click();
        QTRY_VERIFY(host.findChild<MessageContentWidget*>("bookmarkPagePreview"));
        auto* preview = host.findChild<MessageContentWidget*>("bookmarkPagePreview");
        auto* code = preview->findChild<QPlainTextEdit*>("messageCodeBlock");
        QVERIFY(code);
        QCOMPARE(code->toPlainText(), QString("int value = 42;"));
        QVERIFY(code->findChild<QToolButton*>("codeBlockCopy"));
        auto* prose = preview->findChild<QTextBrowser*>("messageRichText");
        QVERIFY(prose && !prose->openLinks() && !prose->openExternalLinks());
        QTRY_VERIFY(prose->isVisible() && code->isVisible());
        QTRY_VERIFY(code->y() - prose->geometry().bottom() - 1 <= preview->layout()->spacing());
        QCOMPARE(prose->document()->blockCount(), 1);
        auto ref = prose->document()->find("~channel-a");
        QVERIFY(!ref.isNull());
        ref.setPosition(ref.selectionStart() + 2);
        QCOMPARE(ref.charFormat().anchorHref(), QString("/team-a/channels/channel-a"));
        auto* tabs = host.findChild<QTabWidget*>();
        QVERIFY(tabs);
        QCOMPARE(tabs->currentIndex(), 0);
        tabs->setCurrentIndex(1);
        auto* source = qobject_cast<QPlainTextEdit*>(tabs->currentWidget());
        QVERIFY(source);
        source->setPlainText("Local draft");
        QPointer<QDialog> first = host.findChild<QDialog*>();
        QVERIFY(first);
        first->reject();
        QTRY_VERIFY(first.isNull());
        button->click();
        QTRY_VERIFY(host.findChild<QTabWidget*>());
        tabs = host.findChild<QTabWidget*>();
        QCOMPARE(tabs->currentIndex(), 0);
        auto* draft = tabs->currentWidget()->findChild<QTextBrowser*>("messageRichText");
        QVERIFY(draft);
        QCOMPARE(draft->toPlainText(), QString("Local draft"));
        bar.bind(nullptr, {});
    }
#endif

    void markdownBookmarkPages()
    {
        QCOMPARE(BookmarkPage::merge("a\nb\nc", "A\nb\nc", "a\nb\nC"), QString("A\nb\nC"));
        QCOMPARE(BookmarkPage::merge("a\nb", "x\na\nb", "a\nb\ny"), QString("x\na\nb\ny"));
        QVERIFY(BookmarkPage::merge("a", "x", "y").contains("<<<<<<< LOCAL"));
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(server.origin());
        const QString channel(26, 'a'), id(26, 'b'), replacement(26, 'c');
        auto& storage = backend.getStorage();
        QVERIFY(storage.addTeam(QJsonObject{{"id", "team-a"}, {"name", "team-a"}}));
        QVERIFY(storage.addOwnChannel(QJsonObject{{"id", channel}, {"team_id", "team-a"},
                                                  {"type", "O"}, {"name", "channel-a"}}));
        ChannelBookmarks model;
        auto* page = model.page();
        QSignalSpy opened(page, &BookmarkPage::opened);
        model.bind(&backend, channel);
        model.setActive(true);
        QTRY_VERIFY(model.available());
        page->create();
        QTRY_COMPARE(opened.size(), 1);
        page->edit("Page A", "a\nb\nc");
        page->close();
        page->create();
        QTRY_COMPARE(opened.size(), 2);
        QCOMPARE(page->text(), QString("a\nb\nc"));
        server.pageUploadId = QString(26, 'd');
        QJsonObject row{{"channel_id", channel}, {"id", id}, {"type", "file"},
                        {"display_name", "Page A"}, {"file_id", server.pageUploadId},
                        {"file", QJsonObject{{"name", "page.MD"}, {"size", 5}}}};
        server.pageResponse = row;
        server.channelBookmarkRows = {row};
        page->save();
        QTRY_VERIFY(!page->busy());
        QVERIFY(!page->dirty());
        QCOMPARE(server.pageUploads.size(), 1);
        QVERIFY(server.pageUploads.first().contains("a\nb\nc"));
        QVERIFY(server.pageUploads.first().contains(".md"));
        QTRY_COMPARE(model.rows().size(), 1);
        page->close();
        server.pageText = "a\nb\nc";
        model.open(id);
        QTRY_COMPARE(opened.size(), 3);
        QCOMPARE(page->text(), QString("a\nb\nc"));
        page->edit({}, "A\nb\nc");
        row.insert("original_id", id);
        row.insert("id", replacement);
        row.insert("file_id", QString(26, 'e'));
        server.channelBookmarkRows = {row};
        server.pageText = "a\nb\nC";
        page->save();
        QTRY_VERIFY(!page->busy());
        QCOMPARE(page->text(), QString("A\nb\nC"));
        QCOMPARE(server.pageUploads.size(), 1);
        server.pageUploadId = QString(26, 'f');
        row.insert("file_id", server.pageUploadId);
        server.pageResponse = QJsonObject{{"updated", row}};
        page->save();
        QTRY_VERIFY(!page->busy());
        QVERIFY(!page->dirty());
        QCOMPARE(server.pageUploads.size(), 2);
        QVERIFY(!page->history().isEmpty());
        const auto patch = server.bookmarkRequests.indexOf(
            "PATCH /api/v4/channels/" + channel.toUtf8() + "/bookmarks/" + replacement.toUtf8() + " HTTP/1.1");
        QVERIFY(patch >= 0);
        const QJsonObject expected{{"file_id", server.pageUploadId}};
        QCOMPARE(QJsonDocument::fromJson(server.bookmarkBodies.at(patch)).object(), expected);
        page->edit({}, "X");
        server.pageText = "Y";
        row.insert("file_id", QString(26, 'g'));
        server.channelBookmarkRows = {row};
        page->save();
        QTRY_VERIFY(!page->busy());
        QVERIFY(page->text().contains("<<<<<<< LOCAL"));
        page->save();
        QVERIFY(!page->busy());
        QCOMPARE(server.pageUploads.size(), 2);
        page->discard();
        QCOMPARE(page->text(), QString("Y"));
        // The server no longer has our edit. Local history must still have it.
        page->restore(1);
        QCOMPARE(page->text(), QString("A\nb\nC"));
        page->close();
        model.bind(nullptr, {});
        QVERIFY(page->text().isEmpty());
    }

    void bookmarkFilesUseAttachmentViewers()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        fixture.backend.networkSession().setHost(server.origin());
        const QString channel(26, 'a');
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto textPath = directory.filePath("sample.txt");
        QFile text(textPath);
        QVERIFY(text.open(QIODevice::WriteOnly));
        QCOMPARE(text.write("sample"), qint64(6));
        text.close();
        const auto imagePath = directory.filePath("sample.png");
        QImage image(1600, 1000, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(imagePath));
        const auto add = [&](const QString& path, QChar key, QSize size = {}) {
            const QString fileId(26, key);
            const QFileInfo info(path);
            fixture.account.attachments().rememberLocalFile(fileId, path);
            QJsonObject file{{"name", info.fileName()}, {"size", int(info.size())}};
            if (!size.isEmpty()) {
                file.insert("width", size.width());
                file.insert("height", size.height());
            }
            server.channelBookmarkRows.append(QJsonObject{
                {"id", QString(26, QChar(key.unicode() + 1))}, {"channel_id", channel},
                {"type", "file"}, {"file_id", fileId}, {"display_name", info.fileName()},
                {"file", file}});
        };
        add(textPath, 'b');
        add(imagePath, 'd', image.size());
        QWidget host;
        ChannelHeaderTextLabel header(&host);
        BookmarkBar bar(fixture.account, header, &host);
        bar.resize(600, 40);
        bar.bind(&fixture.backend, channel);
        host.show();
        QTRY_VERIFY(bar.isVisible());
        const auto button = [&bar](const QString& name) -> QToolButton* {
            for (auto* item : bar.findChildren<QToolButton*>())
                if (item->accessibleName() == name) return item;
            return nullptr;
        };
        QVERIFY(button("sample.txt"));
        button("sample.txt")->click();
        auto* viewer = host.findChild<QDialog*>("plainTextAttachmentViewer");
        QVERIFY(viewer);
        auto* code = viewer->findChild<QPlainTextEdit*>("messageCodeBlock");
        QVERIFY(code && code->isReadOnly());
        QCOMPARE(code->toPlainText(), QStringLiteral("sample"));
        viewer->close();
        QVERIFY(button("sample.png"));
        button("sample.png")->click();
        QWidget* media = nullptr;
        for (auto* window : QApplication::topLevelWidgets())
            if (window->objectName() == "imageViewer") media = window;
        QVERIFY(media && media->isVisible());
        auto* source = media->findChild<MediaNavigationSource*>();
        QVERIFY(source);
        QSize openingSize;
        QObject context;
        connect(source, &MediaNavigationSource::changed, &context, [&](const MediaNavigationSource::View& view) {
            if (view.state == MediaNavigationSource::State::Loading) openingSize = view.imageSize;
        });
        // Replay the synchronous loading state before the queued decode finishes.
        source->retry();
        QCOMPARE(openingSize, image.size());
        media->close();
    }

    void bookmarkEditorPicksEmojiAndShowsUpload()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        fixture.backend.networkSession().setHost(server.origin());
        const QString channel(26, 'a');
        auto& storage = fixture.backend.getStorage();
        QVERIFY(storage.addTeam({{"id", "team-a"}, {"name", "team-a"}}));
        QVERIFY(storage.addOwnChannel({{"id", channel}, {"team_id", "team-a"},
                                      {"type", "O"}, {"name", "channel-a"}}));
        server.pageUploadId = QString(26, 'b');
        QWidget host;
        ChannelHeaderTextLabel header(&host);
        BookmarkBar bar(fixture.account, header, &host);
        QMenu menu;
        bar.installMenu(&menu);
        bar.bind(&fixture.backend, channel);
        host.show();
        auto* add = menu.findChild<QAction*>("addChannelBookmark");
        QVERIFY(add);
        QTRY_VERIFY(add->isEnabled());
        add->trigger();
        auto* choose = host.findChild<QToolButton*>("bookmarkEmojiButton");
        QVERIFY(choose);
        QVERIFY(choose->defaultAction());
        choose->click();
        EmojiPickerWidget* picker = nullptr;
        for (auto* window : QApplication::topLevelWidgets())
            if (window->objectName() == "accountEmojiChooser" && window->isVisible())
                picker = window->findChild<EmojiPickerWidget*>();
        QVERIFY(picker);
        emit picker->emojiChosen({QStringLiteral("eyes"), QStringLiteral("👀")});
        QTemporaryDir directory;
        QFile text(directory.filePath("sample.txt"));
        QVERIFY(text.open(QIODevice::WriteOnly));
        text.write("sample");
        text.close();
        auto* title = host.findChild<QLineEdit*>("bookmarkTitle");
        auto* file = host.findChild<QPushButton*>("bookmarkFile");
        auto* box = host.findChild<QDialogButtonBox*>();
        auto* spinner = host.findChild<QWidget*>("bookmarkSaveSpinner");
        QVERIFY(title && file && box && spinner);
        QCOMPARE(title->findChild<QToolButton*>("bookmarkEmojiButton"), choose);
        QVERIFY(!choose->icon().isNull());
        title->setText("Sample");
        file->setProperty("selectedFile", QUrl::fromLocalFile(text.fileName()));
        QVERIFY(!spinner->isVisible());
        box->button(QDialogButtonBox::Save)->click();
        QVERIFY(spinner->isVisible());
        QVERIFY(!box->button(QDialogButtonBox::Save)->isEnabled());
        QTRY_COMPARE(server.pageUploads.size(), 1);
        QTRY_VERIFY(server.bookmarkBodies.size() >= 2);
        const auto payload = QJsonDocument::fromJson(server.bookmarkBodies.at(1)).object();
        QCOMPARE(payload.value("display_name").toString(), QStringLiteral("Sample"));
        QCOMPARE(payload.value("emoji").toString(), QStringLiteral("eyes"));
        QCOMPARE(payload.value("file_id").toString(), server.pageUploadId);
        QTRY_VERIFY(!host.findChild<QWidget*>("bookmarkSaveSpinner"));
    }

    void sharedChannelBookmarks()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(server.origin());
        const QString channel(26, 'a'), id(26, 'b'), file(26, 'c');
        ChannelBookmarks model;
        QSignalSpy saved(&model, &ChannelBookmarks::saved);
        QSignalSpy links(&model, &ChannelBookmarks::linkRequested);
        QSignalSpy files(&model, &ChannelBookmarks::fileRequested);
        QSignalSpy errors(&model, &ChannelBookmarks::failed);
        model.bind(&backend, channel);
        QVERIFY(server.bookmarkRequests.isEmpty());
        model.setActive(true);
        QTRY_VERIFY(model.available());
        QVERIFY(model.rows().isEmpty());
        model.save({}, "Invalid", "file:///example", {}, {});
        QCOMPARE(errors.size(), 1);
        QCOMPARE(server.bookmarkRequests.size(), 1);
        const QJsonObject link{{"channel_id", channel}, {"id", id}, {"display_name", "Link A"}, {"emoji", "eyes"},
                               {"type", "link"}, {"sort_order", 1}, {"link_url", "https://a.invalid/"}};
        server.channelBookmarkRows = QJsonArray{
            link, link,
            QJsonObject{{"channel_id", channel}, {"id", file}, {"type", "file"},
                        {"sort_order", 0}, {"file_id", QString(26, 'd')}, {"display_name", "File A"}},
            QJsonObject{{"channel_id", channel}, {"id", QString(26, 'e')}, {"type", "link"}, {"delete_at", 1}},
            QJsonObject{{"channel_id", QString(26, 'f')}, {"id", QString(26, 'g')}, {"type", "link"}}};
        model.save({}, "Link A", "https://a.invalid/", ":eyes:", {});
        QTRY_COMPARE(model.rows().size(), 2);
        QCOMPARE(model.rows().first().toMap().value("id").toString(), file);
        QVERIFY(server.bookmarkRequests.at(1).startsWith("POST /api/v4/channels/" + channel.toUtf8() + "/bookmarks "));
        QCOMPARE(QJsonDocument::fromJson(server.bookmarkBodies.at(1)).object().value("emoji").toString(), QString("eyes"));
        model.open(id);
        model.open(file);
        QCOMPARE(links.size(), 1);
        QCOMPARE(files.size(), 1);
        auto renamed = link;
        renamed.insert("display_name", "Link B");
        server.channelBookmarkRows = {renamed};
        model.save(id, "Link B", "https://a.invalid/", ":eyes:", {});
        QTRY_COMPARE(saved.size(), 2);
        QVERIFY(server.bookmarkRequests.at(3).startsWith("PATCH /api/v4/channels/" + channel.toUtf8()
                                                          + "/bookmarks/" + id.toUtf8() + " "));
        const QJsonObject rename{{"display_name", "Link B"}};
        QCOMPARE(QJsonDocument::fromJson(server.bookmarkBodies.at(3)).object(), rename);
        QTRY_COMPARE(server.bookmarkRequests.size(), 5);
        QTRY_COMPARE(model.rows().size(), 1);
        QCOMPARE(model.rows().first().toMap().value("display_name").toString(), QString("Link B"));
        model.save(id, "Link B", "https://a.invalid/", ":eyes:", {});
        QCOMPARE(server.bookmarkRequests.size(), 5);
        QCOMPARE(saved.size(), 3);
        model.move(id, 0);
        QTRY_COMPARE(saved.size(), 4);
        QVERIFY(server.bookmarkRequests.at(5).contains("/sort_order "));
        QCOMPARE(server.bookmarkBodies.at(5), QByteArray("0"));
        QTRY_COMPARE(server.bookmarkRequests.size(), 7);
        server.bookmarkStatus = "403 Forbidden";
        model.save(id, "Link B", "https://b.invalid/", {}, {});
        QTRY_COMPARE(errors.size(), 2);
        QVERIFY(errors.last().first().toString().contains("HTTP 403"));
        const QJsonObject edit{{"link_url", "https://b.invalid/"}, {"emoji", ""}};
        QCOMPARE(QJsonDocument::fromJson(server.bookmarkBodies.last()).object(), edit);
        QVERIFY(!model.busy());
        server.bookmarkStatus = "200 OK";
        model.remove(id);
        QTRY_COMPARE(saved.size(), 5);
        QVERIFY(server.bookmarkRequests.at(8).startsWith("DELETE "));
        QTRY_COMPARE(server.bookmarkRequests.size(), 10);
        model.setActive(false);
        server.channelBookmarkRows = QJsonArray{};
        emit backend.channelBookmarksChanged(channel);
        model.setActive(true);
        QTRY_VERIFY(model.rows().isEmpty());
        server.bookmarkStatus = "403 Forbidden";
        emit backend.channelBookmarksChanged(channel);
        QTRY_VERIFY(!model.available());
        QVERIFY(!backend.bookmarksUnsupported());
        server.bookmarkStatus = "501 Not Implemented";
        model.bind(&backend, QString(26, 'z'));
        QTRY_VERIFY(backend.bookmarksUnsupported());
        const auto count = server.bookmarkRequests.size();
        model.bind(&backend, channel);
        QVERIFY(!model.available());
        QCOMPARE(server.bookmarkRequests.size(), count);
        model.bind(nullptr, {});
        QVERIFY(!model.available());
    }

    void personalAccessTokenCreation_data()
    {
        QTest::addColumn<QString>("roles");
        QTest::addColumn<bool>("enabled");
        QTest::addColumn<bool>("allowed");
        QTest::newRow("disabled") << QStringLiteral("system_admin") << false << false;
        QTest::newRow("ordinary") << QStringLiteral("system_user") << true << false;
        QTest::newRow("admin") << QStringLiteral("system_user system_admin") << true << true;
        QTest::newRow("delegated") << QStringLiteral("system_user system_user_access_token") << true << true;
    }

    void personalAccessTokenCreation()
    {
        QFETCH(QString, roles);
        QFETCH(bool, enabled);
        QFETCH(bool, allowed);
        FakeMattermostServer server("user-a");
        server.tokensEnabled = enabled;
        server.tokenRoles = roles;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        auto& backend = fixture.backend;
        bool ready = false;
        backend.login(credentials(server, QStringLiteral("session-a")),
                      [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        QTRY_VERIFY(server.clientConfigRequests > 0);
        QTRY_COMPARE(backend.canCreatePersonalAccessToken(), allowed);
        LoginDialog editor(nullptr, QString(), QString(), &fixture.account);
        editor.configureExistingAccount(QStringLiteral("Server A"), QStringLiteral("user-a"));
        auto* open = editor.findChild<QPushButton*>(QStringLiteral("personalAccessTokens"));
        QVERIFY(open);
        QCOMPARE(!open->isHidden(), allowed);
        if (!allowed) {
            bool denied = false;
            backend.createPersonalAccessToken(QStringLiteral("Client A"),
                [&](Backend::TokenResult result, const QString& secret) {
                    denied = result == Backend::TokenResult::Denied && secret.isEmpty();
                });
            QVERIFY(denied);
            QVERIFY(server.tokenCreates.isEmpty());
            return;
        }

        server.tokenStatus = "403 Forbidden";
        server.tokenResponse = QJsonObject{{"user_id", "user-a"}, {"token", "synthetic-value"}};
        editor.show();
        auto* password = editor.findChild<QLineEdit*>(QStringLiteral("password_lineEdit"));
        QVERIFY(password && !password->isEnabled());
        QVERIFY(open->isVisible() && open->isEnabled() && open->text().isEmpty());
        QVERIFY(!open->accessibleName().isEmpty());
        QVERIFY(open->geometry().left() > password->geometry().right());
        open->click();
        auto* dialog = editor.findChild<QDialog*>(QStringLiteral("createPersonalAccessToken"));
        QVERIFY(dialog);
        auto* field = dialog->findChild<QLineEdit*>();
        auto* create = dialog->findChild<QPushButton*>(QStringLiteral("createToken"));
        QVERIFY(field && create);
        field->setText(QStringLiteral("   "));
        QVERIFY(!create->isEnabled());
        field->setText(QStringLiteral(" Client A "));
        create->click();
        create->click();
        QTRY_COMPARE(server.tokenCreates.size(), 1);
        QTRY_VERIFY(field->isEnabled());
        QCOMPARE(field->text(), QStringLiteral(" Client A "));
        const QJsonObject expected{{"description", "Client A"}};
        QCOMPARE(server.tokenCreates.first(), expected);
        server.tokenStatus = "201 Created";
        server.tokenResponse.insert("user_id", "user-b");
        create->click();
        QTRY_COMPARE(server.tokenCreates.size(), 2);
        QTRY_VERIFY(field->isEnabled());
        QVERIFY(!field->isReadOnly());
        server.tokenResponse.insert("user_id", "user-a");
        create->click();
        QTRY_VERIFY(field->isReadOnly());
        QCOMPARE(field->echoMode(), QLineEdit::Password);
        QCOMPARE(field->text(), QStringLiteral("synthetic-value"));
        QCOMPARE(server.tokenCreates.size(), 3);
        backend.suspendSession();
        QVERIFY(!dialog->isVisible());
        QVERIFY(!backend.canCreatePersonalAccessToken());
    }

    void activityFavoritesRespectConversionAndBulkReadScope()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-account"));
        auto& backend = fixture.backend;
        backend.login(credentials(server, QStringLiteral("activity-token")), [](const QString&) {});
        QTRY_VERIFY(backend.loggedIn());
        auto& storage = backend.getStorage();
        auto* first = storage.addTeam({{"id", "team-a"}, {"name", "team-a"}});
        auto* second = storage.addTeam({{"id", "team-b"}, {"name", "team-b"}});
        QVERIFY(first && second);
        auto* group = storage.addGroupChannel({{"id", "group-a"}, {"type", "G"},
            {"total_msg_count", 1}, {"last_post_at", 2000}});
        QVERIFY(group);
        QVERIFY(storage.addGroupChannel({{"id", "group-b"}, {"type", "G"}}));
        auto* channel = storage.addTeamChannel(*second, {{"id", "channel-b"}, {"type", "O"},
            {"team_id", second->id}, {"total_msg_count", 1}, {"last_post_at", 2000}});
        QVERIFY(channel);

        auto& sidebar = fixture.account.conversations();
        const auto favorites = [&](const QString& team, const QStringList& ids, bool muted) {
            SidebarCategory category;
            category.teamId = team;
            category.id = team + "-favorites";
            category.type = "favorites";
            category.channelIds = ids;
            category.muted = muted;
            SidebarTeamState state;
            state.order << category.id;
            state.categories.insert(category.id, category);
            sidebar.applyLocalTeamState(team, state);
        };
        favorites(first->id, {"group-a", "group-b"}, false);
        favorites(second->id, {"group-b", "channel-b"}, false);
        server.ownMemberships = QJsonArray{
            QJsonObject{{"channel_id", "group-a"}, {"last_viewed_at", 1000}, {"msg_count", 0}},
            QJsonObject{{"channel_id", "channel-b"}, {"last_viewed_at", 1000}, {"msg_count", 0}}};
        backend.serverChannelActivitySnapshot(server.ownMemberships);
        SidebarTreeModel model;
        SidebarQueueSources queue(nullptr, model, [] {}, [](const QString&, const BackendUser&) {});
        queue.setAccounts({{fixture.account.id(), &fixture.account}});
        UnreadViewFilters filters{false, false, false, false, true};
        const auto project = [&] { return queue.projectUnread(filters, {}, nullptr); };
        QCOMPARE(project().rows.size(), 3);
        QCOMPARE(project().count, 2u);
        QCOMPARE(backend.applyConvertedGroupChannel({{"id", "group-a"}, {"team_id", second->id},
            {"type", "P"}, {"name", "converted"}, {"display_name", "Converted"}}), group);
        QVERIFY(!sidebar.isChannelFavorite(*group));
        QVERIFY(!fixture.account.following().findEntry(group->id));
        QCOMPARE(project().rows.size(), 2);
        QCOMPARE(project().count, 1u);
        QCOMPARE(queue.projectUnread(filters, {}, nullptr, false).count, 1u);

        favorites(second->id, {"channel-b"}, true);
        QCOMPARE(project().rows.size(), 1);
        QCOMPARE(project().count, 0u);
        filters.muted = true;
        QCOMPARE(project().count, 1u);
        QCOMPARE(project().rows.size(), 2);
        filters.muted = false;
        bool done = false;
        queue.markAllRead(filters, [&](bool ok) { done = ok; });
        QTRY_VERIFY(done);
        QVERIFY(server.channelReadBatches.isEmpty());

        favorites(second->id, {"channel-b"}, false);
        done = false;
        queue.markAllRead(filters, [&](bool ok) { done = ok; });
        QTRY_VERIFY(done);
        QCOMPARE(server.channelReadBatches.size(), 1);
        QCOMPARE(server.channelReadBatches.first(), QJsonArray{channel->id});
        QVERIFY(sidebar.isChannelUnread(*group));
        QVERIFY(!sidebar.isChannelUnread(*channel));
        favorites(second->id, {"group-a", "channel-b"}, false);
        QVERIFY(sidebar.isChannelFavorite(*group));
        QCOMPARE(project().count, 1u);
    }

    void typingResolvesUnknownProfilesWithoutRevivingActivity()
    {
        FakeMattermostServer server("typing-user");
        server.typingProfileFixture = true;
        const QString first = QStringLiteral("typing-stranger");
        const QString late = QStringLiteral("typing-late");
        server.typingProfiles.insert(first, QJsonObject{{"id", first}, {"username", "alice"}});
        server.typingProfiles.insert(late, QJsonObject{{"id", late}, {"username", "bob"}});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("typing-local"));
        bool ready = false;
        fixture.backend.login(credentials(server, QStringLiteral("typing-token")),
            [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);

        auto& storage = fixture.backend.getStorage();
        auto* channel = storage.addGroupChannel(QJsonObject{{"id", "typing-channel"}, {"type", "G"}, {"name", "group"}});
        QVERIFY(channel);
        ChannelPostSource source(fixture.account.posts(), *channel);
        ThreadPostSource thread(fixture.account.posts(), *channel, QStringLiteral("unrelated-thread"));
        source.setTypingRequested(true);
        thread.setTypingRequested(true);
        QSignalSpy updates(&source, &AbstractPostSource::typingChanged);
        QSignalSpy threadUpdates(&thread, &AbstractPostSource::typingChanged);
        QVERIFY(!storage.getUserById(first));

        fixture.backend.noteUserTyping(channel->id, {}, first);
        fixture.backend.noteUserTyping(channel->id, {}, first);
        QCOMPARE(source.typingUsers(), QStringList{first});
        QCOMPARE(updates.count(), 1);
        QTRY_VERIFY(storage.getUserById(first));
        QTRY_COMPARE(updates.count(), 2);
        QCOMPARE(storage.getUserById(first)->username, QStringLiteral("alice"));
        QCOMPARE(threadUpdates.count(), 0);
        int requests = 0;
        for (const auto& batch : server.typingProfileBatches)
            if (batch.contains(QJsonValue(first))) ++requests;
        QCOMPARE(requests, 1);

        fixture.backend.noteUserPosted(channel->id, {}, first);
        QVERIFY(source.typingUsers().isEmpty());
        fixture.backend.noteUserTyping(channel->id, {}, late);
        QCOMPARE(source.typingUsers(), QStringList{late});
        fixture.backend.noteUserPosted(channel->id, {}, late);
        const int before = updates.count();
        QTRY_VERIFY(storage.getUserById(late));
        QCOMPARE(updates.count(), before);
        QVERIFY(source.typingUsers().isEmpty());
        QVERIFY(thread.typingUsers().isEmpty());
    }

    void nativeReadReceipts()
    {
        const QString me(26, QLatin1Char('a')), peer(26, QLatin1Char('b'));
        const QString channelId(26, QLatin1Char('c'));
        const QString ownId(26, QLatin1Char('d')), incomingId(26, QLatin1Char('e'));
        const QString mentionedId(26, QLatin1Char('f')), threadId(26, QLatin1Char('g'));
        FakeMattermostServer server(me.toUtf8());
        server.receiptFixture = true;
        server.receiptPeer = peer;
        server.receiptViewedAt = 1000;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("receipt-token")),
                             [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& storage = backend.getStorage();
        QVERIFY(storage.addUser(QJsonObject{{"id", peer}, {"username", "peer"}}));
        auto* channel = storage.addDirectChannel(QJsonObject{
            {"id", channelId}, {"type", "D"}, {"name", me + "__" + peer}});
        QVERIFY(channel);
        QCOMPARE(channel->name, peer);
        auto makePost = [&](const QString& id, const QString& user, const QString& message,
                            const QString& root = {}) {
            return QJsonObject{{"id", id}, {"user_id", user}, {"channel_id", channelId},
                {"message", message}, {"create_at", 2000}, {"update_at", 2000}, {"root_id", root}};
        };
        BackendPost own(makePost(ownId, me, "hello"), storage);
        BackendPost incoming(makePost(incomingId, peer, "@fixture hello"), storage);
        BackendPost mentioned(makePost(mentionedId, me, "@peer hello"), storage);
        BackendPost reply(makePost(threadId, me, "reply", ownId), storage);
        auto& receipts = backend.readReceipts();
        QCOMPARE(receipts.status(own), 1);
        QCOMPARE(receipts.status(incoming), 0);
        receipts.refreshDirect(channelId);
        receipts.refreshDirect(channelId);
        QTRY_COMPARE(server.dmReceiptLookups, 1);
        receipts.notifyDirect(channelId);
        QTRY_COMPARE(server.dmReceiptNotifications, 1);
        QCOMPARE(receipts.status(own), 1);
        emit backend.serverCustomEvent("custom_io.github.686f6c61.read-receipts_read",
            QJsonObject{{"channel_id", channelId}, {"reader_id", me}, {"last_viewed_at", 3000}},
            QJsonObject{{"user_id", me}});
        QCOMPARE(receipts.status(own), 1);
        emit backend.serverCustomEvent("custom_io.github.686f6c61.read-receipts_read",
            QJsonObject{{"channel_id", channelId}, {"reader_id", peer}, {"last_viewed_at", 3000}},
            QJsonObject{{"user_id", me}});
        QCOMPARE(receipts.status(own), 2);
        QCOMPARE(receipts.status(reply), 1);

        server.mentionReceipts.insert(mentionedId, QJsonObject{{peer, 4000}});
        receipts.watchOwn(mentioned);
        receipts.watchOwn(mentioned);
        receipts.observeRead(incoming);
        receipts.observeRead(incoming);
        receipts.observeRead(own);
        QTRY_COMPARE(receipts.readers(mentioned), QStringList{peer});
        QTRY_COMPARE(server.mentionMarks.size(), 1);
        QCOMPARE(server.mentionMarks.first(), QJsonArray{incomingId});
        QCOMPARE(server.mentionLookups, 1);
        QCOMPARE(receipts.status(mentioned), 2);
        emit backend.serverCustomEvent("custom_mention-read-receipts_read_receipt_updated",
            QJsonObject{{"post_id", incomingId}, {"reader_id", peer}, {"read_at", "4000"}},
            QJsonObject{{"channel_id", channelId}});
        QCOMPARE(receipts.readers(incoming), QStringList{});
        checkCookies(server.receiptCookies, "receipt-token", "other-token");
    }

    void resumeAttachment_data()
    {
        QTest::addColumn<bool>("restage");
        QTest::addColumn<bool>("modify");
        QTest::addColumn<bool>("replay");
        QTest::addColumn<QString>("limitCase");
        QTest::newRow("lost-response") << false << false << false << QString();
        QTest::newRow("recovered-path") << true << false << false << QString();
        QTest::newRow("replayed-inspection") << true << false << true << QString();
        QTest::newRow("changed-file") << false << true << false << QString();
        QTest::newRow("proxy-limit") << false << false << false << QStringLiteral("proxy");
        QTest::newRow("proxy-limit-too-small") << false << false << false << QStringLiteral("blocked");
        QTest::newRow("file-limit") << false << false << false << QStringLiteral("file");
        QTest::newRow("413-after-prefix") << false << false << false << QStringLiteral("partial");
    }

    void resumeAttachment()
    {
        QFETCH(bool, restage);
        QFETCH(bool, modify);
        QFETCH(bool, replay);
        QFETCH(QString, limitCase);
        const QString me(26, QLatin1Char('a')), peer(26, QLatin1Char('b'));
        FakeMattermostServer server(me.toUtf8());
        constexpr int mb = 1024 * 1024;
        if (limitCase == "file")
            server.maxFileSize = 10 * mb;
        if (limitCase == "proxy" || limitCase == "blocked")
            server.uploadRequestLimit = (limitCase == "proxy" ? 5 : 4) * mb;
        server.rejectAfterPrefix = limitCase == "partial";
        server.holdFirstInspection = replay;
        server.holdFirstUploadResponse = restage;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("token")),
                             [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& storage = backend.getStorage();
        QTRY_COMPARE(storage.attachmentLimits().maxBytes, server.maxFileSize);
        QVERIFY(storage.addUser(QJsonObject{{"id", peer}, {"username", "peer"}}));
        auto* channel = storage.addDirectChannel(QJsonObject{
            {"id", QString(26, QLatin1Char('c'))}, {"type", "D"}, {"name", me + "__" + peer}});
        QVERIFY(channel);
        QTemporaryDir dir;
        QFile file(dir.filePath(QStringLiteral("attachment.bin")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        auto content = QByteArray(5 * mb, 'a') + QByteArray(8 * mb, 'b') + QByteArray(mb, 'c');
        if (server.rejectAfterPrefix) {
            // Two complete parts, then a rejected third part with a committed prefix.
            content += QByteArray(7 * mb, 'd') + QByteArray(4 * mb, 'e') + QByteArray(7 * mb, 'f');
        }
        QCOMPARE(file.write(content), qint64(content.size()));
        file.close();
        auto& uploads = backend.attachmentUploads();
        auto id = uploads.stage(*channel, file.fileName());
        QVERIFY(!id.isEmpty());
        if (!limitCase.isEmpty()) {
            const auto expected = (limitCase == "proxy" || server.rejectAfterPrefix) ? AttachmentUploadState::Ready : AttachmentUploadState::Failed;
            QTRY_VERIFY_WITH_TIMEOUT(uploads.upload(id)->state == expected, 20000);
            QCOMPARE(server.uploadRequests, 0);
            if (limitCase == "file") {
                QCOMPARE(server.uploadCreates, 0);
                QCOMPARE(uploads.upload(id)->error, storage.attachmentLimits().error(content.size()));
                return;
            }
            QCOMPARE(server.uploadCreates, 1);
            if (server.rejectAfterPrefix) {
                QCOMPARE(server.uploadInspectionOffsets, QList<int>({21 * mb + 17}));
                QCOMPARE(server.uploadParts, QList<int>({8 * mb, 8 * mb, 8 * mb, 5 * mb, 5 * mb, mb - 17}));
                QVERIFY(server.uploadedBytes == content);
                return;
            }
            QCOMPARE(server.uploadInspectionOffsets, QList<int>({0}));
            if (limitCase == "proxy") {
                QCOMPARE(server.uploadParts, QList<int>({8 * mb, 5 * mb, 5 * mb, 4 * mb}));
                QVERIFY(server.uploadedBytes == content);
            } else {
                QCOMPARE(server.uploadParts, QList<int>({8 * mb, 5 * mb}));
                QVERIFY(server.uploadedBytes.isEmpty());
                QCOMPARE(uploads.upload(id)->error, QObject::tr("Attachment rejected: server or proxy upload size limit exceeded."));
            }
            return;
        }
        QTRY_COMPARE_WITH_TIMEOUT(server.uploadParts.size(), 1, 15000);
        if (modify) {
            QVERIFY(file.open(QIODevice::Append));
            QCOMPARE(file.write("x"), qint64(1));
            file.close();
            QTRY_VERIFY(uploads.upload(id)->state == AttachmentUploadState::Failed);
            QCOMPARE(server.uploadParts.size(), 1);
            QVERIFY(server.postCreates.isEmpty());
            return;
        }
        if (restage) {
            // Simulate recovery on a fresh transport. Releasing the staged record
            // alone leaves its multipart reply alive in the old connection pool.
            QVERIFY(server.heldUploadSocket);
            uploads.release(id);
            backend.httpTransport().reset();
            QTRY_VERIFY(!server.heldUploadSocket);
            QVERIFY(server.uploadInspectionOffsets.isEmpty());
            id = uploads.stage(*channel, file.fileName());
            QVERIFY(!id.isEmpty());
        }
        if (replay) {
            QTRY_COMPARE(server.uploadInspectionOffsets.size(), 1);
            // Replay the in-flight GET on a fresh transport. The abandoned
            // append must never be replayed or advance the checkpoint.
            backend.httpTransport().restartTransport();
        }
        DraftService drafts(storage);
        drafts.setBackend(&backend);
        PendingPostService outbox(storage, drafts);
        outbox.setBackend(&backend);
        const QString pending = outbox.newPendingPostId();
        QVERIFY(!pending.isEmpty());
        QCOMPARE(outbox.enqueue(*channel, QStringLiteral("attachment"), {{id, file.fileName(), {}}},
                                {}, {}, pending), pending);
        QVERIFY(outbox.pendingPost(pending));
        QCOMPARE(outbox.pendingPost(pending)->retryWindowStartedAt, qint64(0));
        QVERIFY(server.postCreates.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(uploads.upload(id)->state == AttachmentUploadState::Ready, 20000);
        QCOMPARE(uploads.upload(id)->fileId, QString(26, QLatin1Char('f')));
        QCOMPARE(uploads.upload(id)->progressPercent, 100);
        QCOMPARE(server.uploadCreates, 1);
        QCOMPARE(server.uploadParts, QList<int>({8 * mb, 8 * mb, mb - 17}));
        QVERIFY(server.uploadedBytes == content);
        QList<int> expectedOffsets{5 * mb + 17};
        if (replay)
            expectedOffsets.append(5 * mb + 17);
        QCOMPARE(server.uploadInspectionOffsets, expectedOffsets);
        QCOMPARE(server.uploadRequests, 0);
        QTRY_COMPARE(server.postCreates.size(), 1);
        QCOMPARE(server.postCreates.first().value("file_ids").toArray(), QJsonArray{QString(26, QLatin1Char('f'))});
        QVERIFY(outbox.pendingPost(pending)->retryWindowStartedAt > 0);
        QTRY_VERIFY(outbox.pendingPost(pending)->state == PendingPostState::Failed);
        QVERIFY(outbox.cancel(pending));
    }

    void attachmentLimitsAreAccountScopedAndCheckedBeforeUpload()
    {
        FakeMattermostServer server("upload-user");
        server.maxFileSize = 64;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("upload-token")),
                             [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        QTRY_COMPARE(backend.getStorage().attachmentLimits().maxBytes, qint64(64));
        Storage other;
        other.applyClientLimits(QJsonObject{{"MaxFileSize", QStringLiteral("4294967296")},
                                            {"EnableFileAttachments", false}});
        QCOMPARE(other.attachmentLimits().maxBytes, qint64(4294967296LL));
        QVERIFY(!other.attachmentLimits().enabled);
        other.applyClientLimits(QJsonObject{{"MaxFileSize", "invalid"}});
        QCOMPARE(other.attachmentLimits().maxBytes, qint64(4294967296LL));
        QVERIFY(!other.attachmentLimits().enabled);
        QVERIFY(backend.getStorage().attachmentLimits().enabled);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile file(dir.filePath(QStringLiteral("attachment.bin")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(QByteArray(64, 'x')), qint64(64));
        file.close();
        BackendChannel channel(backend.getStorage(), QJsonObject{{"id", "upload-channel"}, {"type", "O"}});
        bool done = false;
        QString fileId, error;
        const auto upload = [&] {
            done = false;
            backend.uploadFile(channel, file.fileName(), [&](QString id, QString reason) {
                fileId = id;
                error = reason;
                done = true;
            });
        };
        upload();
        QTRY_VERIFY(done);
        QCOMPARE(fileId, QStringLiteral("uploaded-file"));
        QCOMPARE(server.uploadRequests, 1);

        const auto limits = backend.getStorage().attachmentLimits();
        QString importError;
        auto imported = AttachmentUploadService::importLocalFile(file.fileName(), importError, {}, limits);
        QVERIFY2(!imported.isEmpty(), qPrintable(importError));
        AttachmentUploadService::removeManagedLocalFile(imported);
        QVERIFY(file.open(QIODevice::Append));
        QCOMPARE(file.write("x", 1), qint64(1));
        file.close();
        upload();
        QVERIFY(done);
        QVERIFY(fileId.isEmpty());
        QVERIFY(!error.isEmpty());
        QCOMPARE(server.uploadRequests, 1);
        QVERIFY(AttachmentUploadService::importLocalFile(file.fileName(), importError, {}, limits).isEmpty());
        QCOMPARE(importError, limits.error(65));
        QVERIFY(AttachmentUploadService::storePastedText(QString(33, QChar(0x00e9)), importError, limits).isEmpty());
        QCOMPARE(importError, limits.error(66));

        backend.getStorage().applyClientLimits(QJsonObject{{"MaxFileSize", "128"}, {"EnableFileAttachments", false}});
        upload();
        QVERIFY(done);
        QVERIFY(fileId.isEmpty());
        QCOMPARE(server.uploadRequests, 1);
        backend.getStorage().applyClientLimits(QJsonObject{{"EnableFileAttachments", true}});
        server.rejectUploadSize = true;
        upload();
        QTRY_VERIFY(done);
        QVERIFY(fileId.isEmpty());
        QVERIFY(!error.isEmpty());
        QCOMPARE(server.uploadRequests, 2);
    }

    void draftSyncRecoversMissingLocalTextAfterMissedFlush()
    {
        FakeMattermostServer server("draft-user");
        server.draftFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("draft-token")),
                             [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& storage = backend.getStorage();
        QVERIFY(storage.addTeam(QJsonObject{{"id", "draft-team"}, {"name", "drafts"}}));
        DraftService drafts(storage, nullptr, [](QObject*, LocalContentKeyStore::Callback callback) {
            callback(QByteArray(LocalMessageCrypto::KeyBytes, 'd'));
        });
        drafts.setBackend(&backend);
        const auto missing = QStringLiteral("missing-draft");
        const auto existing = QStringLiteral("existing-draft");
        const auto attachment = QStringLiteral("attachment-draft");
        drafts.updateDraft(missing, {}, QStringLiteral("Local only"), {});
        drafts.updateDraft(existing, {}, QStringLiteral("Unflushed local edit"), {});
        drafts.updateDraft(attachment, {}, QStringLiteral("Local attachment"), {}, {QStringLiteral("/tmp/file")});
        DraftEntry entry;
        QVERIFY(drafts.findDraft(missing, {}, entry));
        QVERIFY(entry.dirty);
        QVERIFY(!entry.syncRequested);
        server.remoteDraftRows = QJsonArray{QJsonObject{{"channel_id", existing},
            {"message", "Server copy"}, {"update_at", double(QDateTime::currentMSecsSinceEpoch())}}};

        server.rejectDraftList = true;
        drafts.syncAllTeams();
        QTRY_COMPARE(server.draftReads, 1);
        QTest::qWait(30);
        QVERIFY(server.draftWrites.isEmpty());
        server.rejectDraftList = false;
        drafts.syncAllTeams();
        QTRY_COMPARE(server.draftWrites.size(), 1);
        QCOMPARE(server.draftWrites.first().value("channel_id").toString(), missing);
        QCOMPARE(server.draftWrites.first().value("message").toString(), QStringLiteral("Local only"));
        QTRY_VERIFY(drafts.findDraft(missing, {}, entry) && !entry.dirty && entry.remotePresent);
        QVERIFY(drafts.findDraft(existing, {}, entry));
        QVERIFY(entry.dirty);
        QCOMPARE(entry.message, QStringLiteral("Unflushed local edit"));
        QVERIFY(drafts.findDraft(attachment, {}, entry));
        QVERIFY(!entry.attachmentPaths.isEmpty());
        drafts.removeDraft(missing, {});
        QTRY_COMPARE(server.draftWrites.size(), 2);
        drafts.removeDraft(existing, {});
        drafts.removeDraft(attachment, {});
    }

    void editingPostPreservesOldFilesAndResolvesOnlyNewInlineFiles()
    {
        FakeMattermostServer server("edit-user");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("edit-token")),
                             [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& storage = backend.getStorage();
        QVERIFY(storage.addTeam(QJsonObject{{"id", "edit-team"}, {"name", "edit"}}));
        auto* channel = storage.addOwnChannel(QJsonObject{{"id", "edit-channel"},
            {"team_id", "edit-team"}, {"type", "O"}, {"name", "edit"}});
        QVERIFY(channel);
        const QString prefix = QuotedReplyFormat::buildFallback(
            QStringLiteral("quoted-post"), QStringLiteral("Author"), QStringLiteral("Quoted text"), false);
        const QJsonObject originalFile{{"id", "old-file"}, {"name", "old.txt"}, {"mime_type", "text/plain"}};
        QJsonObject raw{{"id", "edit-post"}, {"channel_id", channel->id},
            {"user_id", "edit-user"}, {"create_at", 1000}, {"update_at", 1000},
            {"message", prefix + QStringLiteral("Original")},
            {"file_ids", QJsonArray{QStringLiteral("old-file")}},
            {"metadata", QJsonObject{{"files", QJsonArray{originalFile}}}}};
        auto* original = channel->addPost(raw);
        QVERIFY(original);
        QVERIFY(original->isOwnPost());

        const auto localImage = LocalAttachmentMarkdown::image(QStringLiteral("New"), QStringLiteral("abcd"), 0);
        const QString newText = QStringLiteral("Edited ") + localImage;
        auto request = PostCreateService::captureEdit(*original, newText);
        QCOMPARE(request.fileIds, (QList<QString>{QStringLiteral("old-file")}));
        QString error;
        QVERIFY(request.appendFiles({QStringLiteral("new-file")}, error));
        QCOMPARE(request.fileIds, (QList<QString>{QStringLiteral("old-file"), QStringLiteral("new-file")}));
        const QString expected = prefix + QStringLiteral("Edited ![New](/api/v4/files/new-file)");
        QCOMPARE(request.wireMessage, expected);

        bool done = false;
        BackendPost* edited = nullptr;
        backend.postCreator().editPost(request, [&](BackendPost* result) { edited = result; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(!edited);
        QCOMPARE(server.postEdits.size(), 1);
        QCOMPARE(original->message, raw.value("message").toString());
        QCOMPARE(server.postEdits.last().value("message").toString(), expected);
        const QJsonArray fileIds{QStringLiteral("old-file"), QStringLiteral("new-file")};
        QCOMPARE(server.postEdits.last().value("file_ids").toArray(), fileIds);

        raw.insert("message", expected);
        raw.insert("file_ids", fileIds);
        raw.insert("update_at", 2000);
        raw.insert("edit_at", 2000);
        raw.insert("metadata", QJsonObject{{"files", QJsonArray{originalFile,
            QJsonObject{{"id", "new-file"}, {"name", "new.png"}, {"mime_type", "image/png"}}}}});
        server.editedPostResponse = raw;
        done = false;
        backend.postCreator().editPost(request, [&](BackendPost* result) { edited = result; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(edited, original);
        QCOMPARE(edited->message, expected);
        QCOMPARE(int(edited->files.size()), 2);
        QCOMPARE(server.postEdits.size(), 2);
        QCOMPARE(server.postEdits.first(), server.postEdits.last());
        QVERIFY(server.postCreates.isEmpty());
    }

    void nativeRemindersAndScheduledPosts()
    {
        FakeMattermostServer server("schedule-user");
        server.scheduledFixture = true;
        server.maxPostSize = 64;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("schedule-token")),
                             [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& service = backend.postCreator();
        QTRY_VERIFY(service.scheduledPostsAvailable());
        QVERIFY(server.licenseRequests > 0);

        const qint64 seconds = QDateTime::currentSecsSinceEpoch() + 3600;
        bool done = false, ok = false;
        service.remindPost(QStringLiteral("post-id"), seconds,
                           [&](bool success, const QString&) { ok = success; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(ok);
        QCOMPARE(server.reminderRequests.size(), 1);
        QVERIFY(server.reminderRequests.first().startsWith("POST /api/v4/users/schedule-user/posts/post-id/reminder "));
        QCOMPARE(server.reminderPayloads.first().value("target_time").toVariant().toLongLong(), seconds);
        checkCookies(server.reminderCookies, "schedule-token", "other-token");

        BackendChannel channel(backend.getStorage(), QJsonObject{{"id", "channel-id"}, {"type", "O"}});
        DraftEntry draft;
        draft.channelId = channel.id;
        draft.message = QStringLiteral("Scheduled content");
        const qint64 millis = seconds * 1000;
        QCOMPARE(backend.getStorage().maxPostSize(), 64);
        const auto oversized = QStringLiteral("🙂").repeated(65);
        bool locallyRejected = false;
        service.createPostDetailed(channel, oversized, {}, {}, {}, {},
            [&](PostCreateService::CreatePostResult result) {
                locallyRejected = result.localRejection && !result.retryable() && !result.errorText.isEmpty();
            });
        QVERIFY(locallyRejected);
        QVERIFY(server.postCreates.isEmpty());
        locallyRejected = false;
        service.editPost(QStringLiteral("post-id"), oversized, {},
            [&](BackendPost* result) { locallyRejected = result == nullptr; });
        QVERIFY(locallyRejected); // synchronous: no HTTP mutation
        auto longDraft = draft;
        longDraft.message = oversized;
        done = false;
        service.schedulePost(channel, longDraft, {}, millis, {},
            [&](bool success, const QString& error) { ok = success; done = !error.isEmpty(); });
        QTRY_VERIFY(done);
        QVERIFY(!ok);
        QVERIFY(!service.isSchedulingDraft(longDraft.key()));
        QVERIFY(server.scheduledCreates.isEmpty());
        const QJsonObject metadata{{"priority", QJsonObject{{"priority", "important"},
                                                           {"requested_ack", true}}}};
        server.rejectScheduled = true;
        done = false;
        service.schedulePost(channel, draft, {}, millis, metadata,
                             [&](bool success, const QString&) { ok = success; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(!ok);
        server.rejectScheduled = false;
        done = false;
        service.schedulePost(channel, draft, {}, millis, metadata,
                             [&](bool success, const QString&) { ok = success; done = true; });
        QVERIFY(service.isSchedulingDraft(draft.key()));
        bool duplicateRejected = false;
        service.schedulePost(channel, draft, {}, millis, metadata,
                             [&](bool success, const QString&) { duplicateRejected = !success; });
        QVERIFY(duplicateRejected);
        QTRY_VERIFY(done);
        QVERIFY(!service.isSchedulingDraft(draft.key()));
        QVERIFY(ok);
        QCOMPARE(server.scheduledCreates.size(), 2);
        const auto payload = server.scheduledCreates.last();
        QCOMPARE(payload.value("scheduled_at").toVariant().toLongLong(), millis);
        QCOMPARE(payload.value("channel_id").toString(), channel.id);
        QCOMPARE(payload.value("message").toString(), draft.message);
        QCOMPARE(payload.value("priority").toObject().value("requested_ack").toBool(), true);
        QVERIFY(payload.value("priority").toObject().value("persistent_notifications").isBool());
        QVERIFY(server.postCreates.isEmpty());
        checkCookies(server.scheduledCookies, "schedule-token", "other-token");

        // The summary is server state, not the number of locally accepted
        // sends. Channel scope includes its threads; thread scope is exact.
        QVERIFY(backend.getStorage().addTeam(QJsonObject{{"id", "schedule-team"}, {"display_name", "Team"}}));
        server.scheduledListRows = QJsonArray{
            QJsonObject{{"id", "scheduled-root"}, {"channel_id", channel.id}, {"scheduled_at", double(millis)}},
            QJsonObject{{"id", "scheduled-reply"}, {"channel_id", channel.id}, {"root_id", "root-a"}, {"scheduled_at", double(millis)}},
            QJsonObject{{"id", "other-channel"}, {"channel_id", "other"}, {"scheduled_at", double(millis)}}
        };
        service.ensureScheduledSummary();
        service.ensureScheduledSummary();
        QTRY_COMPARE(service.scheduledCount(channel.id), 2);
        QCOMPARE(service.scheduledCount(channel.id, "root-a"), 1);
        QCOMPARE(service.scheduledCount(channel.id, "root-b"), 0);
        QCOMPARE(service.scheduledCount("other"), 1);
        QCOMPARE(server.scheduledListRequests, 1);
        service.ensureScheduledSummary();
        QCOMPARE(server.scheduledListRequests, 1);
        server.scheduledListRows = QJsonArray{};
        emit backend.scheduledPostsChanged();
        QTRY_COMPARE(service.scheduledCount(channel.id), 0);
        QCOMPARE(service.scheduledCount("other"), 0);
        QCOMPARE(server.scheduledListRequests, 2);

        QJsonObject raw{{"id", "priority-post"}, {"channel_id", channel.id},
                        {"create_at", 1}, {"update_at", 1}, {"metadata", metadata}};
        BackendPost incoming(raw, backend.getStorage());
        QCOMPARE(incoming.priority, QStringLiteral("important"));
        raw.insert("metadata", QJsonObject{{"priority", QJsonObject{{"priority", "urgent"}}}});
        QVERIFY(incoming.refreshFromJson(raw, backend.getStorage()));
        QCOMPARE(incoming.priority, QStringLiteral("urgent"));
        raw.insert("metadata", QJsonObject{});
        QVERIFY(incoming.refreshFromJson(raw, backend.getStorage()));
        QVERIFY(incoming.priority.isEmpty());

        auto scheduled = payload;
        scheduled.insert("id", "scheduled-id");
        scheduled.insert("create_at", 1);
        scheduled.insert("root_id", "root-a");
        scheduled.insert("file_ids", QJsonArray{"file-a"});
        const auto projected = scheduledPostPresentation(scheduled);
        QCOMPARE(scheduled.value("create_at").toInt(), 1);
        QCOMPARE(projected.value("create_at").toVariant().toLongLong(), millis);
        QCOMPARE(projected.value("metadata").toObject().value("priority"), scheduled.value("priority"));
        QCOMPARE(projected.value("metadata").toObject().value("files").toArray().first().toObject().value("id").toString(), QStringLiteral("file-a"));

        done = false;
        service.updateScheduledPost(scheduled, oversized, millis + 60000,
                                    [&](bool success, const QString& error) { ok = success; done = !error.isEmpty(); });
        QVERIFY(done);
        QVERIFY(!ok);
        QVERIFY(server.scheduledUpdates.isEmpty());

        done = false;
        service.updateScheduledPost(scheduled, QStringLiteral("Edited text"), millis + 60000,
                                    [&](bool success, const QString&) { ok = success; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(ok);
        QCOMPARE(server.scheduledUpdates.size(), 1);
        const auto edited = server.scheduledUpdates.first();
        QCOMPARE(edited.value("message").toString(), QStringLiteral("Edited text"));
        QCOMPARE(edited.value("scheduled_at").toVariant().toLongLong(), millis + 60000);
        QCOMPARE(edited.value("root_id"), scheduled.value("root_id"));
        QCOMPARE(edited.value("file_ids"), scheduled.value("file_ids"));
        QCOMPARE(edited.value("priority"), scheduled.value("priority"));

        done = false;
        service.deleteScheduledPost(QStringLiteral("scheduled-id"),
                                    [&](bool success, const QString&) { ok = success; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(ok);
        QCOMPARE(server.scheduledDeletes, 1);

        // The final remote URL can be longer or shorter than its local marker.
        const auto fileId = QString(26, QLatin1Char('f'));
        const auto expanding = QString(25, QLatin1Char('x'))
            + QStringLiteral("![a](matterleast-attachment:a@0)");
        QVERIFY(expanding.size() <= 64);
        locallyRejected = false;
        service.createPostDetailed(channel, expanding, {fileId}, {}, {}, {},
            [&](PostCreateService::CreatePostResult result) { locallyRejected = result.localRejection; });
        QVERIFY(locallyRejected);
        QVERIFY(server.postCreates.isEmpty());

        const auto shrinking = QString(12, QLatin1Char('x'))
            + QStringLiteral("![a](matterleast-attachment:01234567-89ab-cdef-0123-456789abcdef@0)");
        QVERIFY(shrinking.size() > 64);
        done = false;
        service.createPostDetailed(channel, shrinking, {fileId}, {}, {}, {},
            [&](PostCreateService::CreatePostResult result) {
                ok = !result.localRejection && result.httpStatus == 400;
                done = true;
            });
        QTRY_VERIFY(done);
        QVERIFY(ok); // The fixture rejects the actual POST; local validation admitted it.
        QCOMPARE(server.postCreates.size(), 1);
        QCOMPARE(server.postCreates.last().value("message").toString(),
            QString(12, QLatin1Char('x')) + QStringLiteral("![a](/api/v4/files/") + fileId + QLatin1Char(')'));

        // A local Send Now rejection cannot consume the attempt or delete the schedule.
        QVERIFY(backend.getStorage().addOwnChannel(QJsonObject{{"id", channel.id},
            {"team_id", "schedule-team"}, {"type", "O"}, {"name", "channel"}}));
        scheduled.insert("user_id", backend.getStorage().loginUser->id);
        done = false;
        service.sendScheduledPostNow(scheduled, oversized,
            [&](bool success, const QString& error) { ok = success; done = !error.isEmpty(); });
        QVERIFY(done);
        QVERIFY(!ok);
        QCOMPARE(server.postCreates.size(), 1);
        QCOMPARE(server.scheduledDeletes, 1);
        done = false;
        service.sendScheduledPostNow(scheduled, QStringLiteral("Short message"),
            [&](bool success, const QString& error) { ok = success; done = !error.isEmpty(); });
        QTRY_VERIFY(done);
        QVERIFY(!ok); // The fake server returns 400, not an uncertain result.
        QCOMPARE(server.postCreates.size(), 2);
        QCOMPARE(server.scheduledDeletes, 1);
    }

    void postTimePresets()
    {
        const QDateTime now(QDate(2026, 12, 11), QTime(22, 30), QTimeZone::utc());
        QCOMPARE(PostTimeChoice::resolve(QStringLiteral("30m"), now), now.addSecs(1800));
        QCOMPARE(PostTimeChoice::resolve(QStringLiteral("tomorrow"), now),
                 QDateTime(QDate(2026, 12, 12), QTime(9, 0), QTimeZone::utc()));
        QCOMPARE(PostTimeChoice::resolve(QStringLiteral("monday"), now),
                 QDateTime(QDate(2026, 12, 14), QTime(9, 0), QTimeZone::utc()));
        QVERIFY(!PostTimeChoice::resolve(QStringLiteral("2026-02-30T09:00"), now).isValid());
    }

    void serverDialogsRetainActionContextAndRequireBothEvents()
    {
        Backend backend;
        auto& dialogs = backend.getServerDialogsMap();
        QSignalSpy requests(&ServerUiService::instance(backend),
                            &ServerUiService::interactiveDialogRequested);
        QVERIFY(requests.isValid());
        for (bool httpFirst : {false, true}) {
            const QString trigger = httpFirst ? QStringLiteral("http-first")
                                              : QStringLiteral("ws-first");
            OpenDialogEvent event(trigger);
            event.url = QStringLiteral("https://example.test/dialog");
            event.dialog = QJsonObject{{QStringLiteral("title"), trigger}};
            const int before = requests.size();
            if (httpFirst)
                dialogs.addEvent(trigger, QStringLiteral("origin-channel"), QStringLiteral("origin-team"));
            else
                dialogs.addEvent(event);
            QCOMPARE(requests.size(), before);
            if (httpFirst)
                dialogs.addEvent(event);
            else
                dialogs.addEvent(trigger, QStringLiteral("origin-channel"), QStringLiteral("origin-team"));
            QCOMPARE(requests.size(), before + 1);
            QCOMPARE(requests.last().at(0).toJsonObject(), event.dialog);
            QCOMPARE(requests.last().at(1).toString(), event.url);
            QCOMPARE(requests.last().at(2).toString(), QStringLiteral("origin-channel"));
            QCOMPARE(requests.last().at(3).toString(), QStringLiteral("origin-team"));
            dialogs.addEvent(event);
            dialogs.addEvent(trigger, QStringLiteral("other-channel"), QStringLiteral("other-team"));
            QCOMPARE(requests.size(), before + 1);
        }

        OpenDialogEvent stale(QStringLiteral("stale"));
        dialogs.addEvent(stale);
        dialogs.clear();
        dialogs.addEvent(stale.triggerID, QStringLiteral("channel"), QStringLiteral("team"));
        QCOMPARE(requests.size(), 2);
        dialogs.addEvent(OpenDialogEvent(QString()));
        dialogs.addEvent(QString(), QStringLiteral("channel"), QStringLiteral("team"));
        QCOMPARE(requests.size(), 2);
    }

    void scopedDialogsPreserveOpaqueOriginInBothArrivalOrders()
    {
        Backend backend;
        auto& dialogs = backend.getServerDialogsMap();
        auto& ui = ServerUiService::instance(backend);
        QSignalSpy legacy(&ui, &ServerUiService::interactiveDialogRequested);
        QSignalSpy scoped(&ui, &ServerUiService::scopedInteractiveDialogRequested);
        QVERIFY(scoped.isValid());
        for (bool httpFirst : {true, false}) {
            const auto trigger = httpFirst ? QStringLiteral("scoped-http") : QStringLiteral("scoped-ws");
            const auto context = httpFirst ? QStringLiteral("42:1") : QStringLiteral("43:2");
            OpenDialogEvent event(trigger);
            event.url = QStringLiteral("https://example.test/dialog");
            event.dialog = QJsonObject{{"title", trigger}};
            const auto before = scoped.size();
            if (httpFirst)
                dialogs.addEvent(trigger, "same-channel", "team", context);
            else
                dialogs.addEvent(event);
            QCOMPARE(scoped.size(), before);
            if (httpFirst)
                dialogs.addEvent(event);
            else
                dialogs.addEvent(trigger, "same-channel", "team", context);
            QCOMPARE(scoped.size(), before + 1);
            QCOMPARE(scoped.last().at(2).toString(), QStringLiteral("same-channel"));
            QCOMPARE(scoped.last().at(4).toString(), context);
            dialogs.addEvent(trigger, "same-channel", "team", "unrelated");
            dialogs.addEvent(event);
            QCOMPARE(scoped.size(), before + 1);
        }
        QCOMPARE(legacy.size(), 0);
        OpenDialogEvent stale("stale-scoped");
        dialogs.addEvent("stale-scoped", "same-channel", "team", "44:3");
        dialogs.clear();
        dialogs.addEvent(stale);
        QCOMPARE(scoped.size(), 2);
    }

    void lateRejectedCategoryMoveDoesNotRollBackNewerAcceptedOrder()
    {
        FakeMattermostServer server("category-user");
        server.categoryFixture = true;
        server.holdFirstCategoryOrder = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString teamId = QStringLiteral("category-team");
        const QStringList initial{"a", "b", "c"};
        SidebarTeamState state;
        QJsonArray categories;
        for (const auto& id : initial) {
            SidebarCategory category;
            category.id = id;
            category.teamId = teamId;
            category.userId = QStringLiteral("category-user");
            category.type = QStringLiteral("custom");
            category.displayName = id;
            categories.append(category.toJson());
            state.categories.insert(id, category);
        }
        state.order = initial;
        server.categoryState = QJsonObject{{"categories", categories}, {"order", QJsonArray::fromStringList(initial)}};

        SingleAccountTestSession fixture(QStringLiteral("category-local"));
        bool loggedIn = false;
        fixture.backend.login(credentials(server, QStringLiteral("category-token")),
            [&loggedIn](const QString& token) { loggedIn = !token.isEmpty(); });
        QTRY_VERIFY(loggedIn);
        if (!fixture.account.storage()->getTeamById(teamId))
            QVERIFY(fixture.account.storage()->addTeam(QJsonObject{{"id", teamId}, {"display_name", "Team"}}));
        auto& conversations = fixture.account.conversations();
        conversations.applyLocalTeamState(teamId, state);
        int firstCompletions = 0, secondCompletions = 0;
        bool firstSuccess = true, secondSuccess = false;
        QStringList orderAtFirstCompletion;
        QVERIFY(conversations.moveCategoryRelative(teamId, "a", "b", true,
            [&](bool success) {
                firstSuccess = success;
                orderAtFirstCompletion = conversations.teamState(teamId)->order;
                ++firstCompletions;
            }));
        QTRY_COMPARE(server.categoryOrderRequests, 1);
        QVERIFY(server.heldCategoryOrder);
        QCOMPARE(conversations.teamState(teamId)->order, (QStringList{"b", "a", "c"}));

        const QStringList accepted{"c", "b", "a"};
        QVERIFY(conversations.moveCategoryRelative(teamId, "c", "b", false,
            [&](bool success) { secondSuccess = success; ++secondCompletions; }));
        QCOMPARE(conversations.teamState(teamId)->order, accepted);
        // Qt 5 may serialize PUTs to the same endpoint. The newer semantic
        // mutation is already installed locally, regardless of wire order.
        // Release the obsolete rejection before waiting for either reply.
        server.releaseRejectedCategoryOrder();
        QTRY_COMPARE(firstCompletions, 1);
        QVERIFY(!firstSuccess);
        QCOMPARE(orderAtFirstCompletion, accepted);
        QTRY_COMPARE(secondCompletions, 1);
        QVERIFY(secondSuccess);
        QCOMPARE(conversations.teamState(teamId)->order, accepted);
        QTRY_VERIFY(server.categoryReads > 0);

        // A current (not superseded) rejection must roll back instead.
        server.rejectCategoryOrder = true;
        int rejected = 0;
        bool rejectedSuccess = true;
        QVERIFY(conversations.moveCategoryRelative(teamId, "a", "c", false,
            [&](bool success) { rejectedSuccess = success; ++rejected; }));
        QTRY_COMPARE(rejected, 1);
        QVERIFY(!rejectedSuccess);
        QCOMPARE(conversations.teamState(teamId)->order, accepted);
    }

    void channelRelativeMoveConfirmsAndRollsBack()
    {
        FakeMattermostServer server("channel-order-user");
        server.categoryFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString teamId = QStringLiteral("channel-order-team");
        const QString categoryId = QStringLiteral("manual-category");
        SidebarCategory category;
        category.id = categoryId;
        category.teamId = teamId;
        category.userId = QStringLiteral("channel-order-user");
        category.type = QStringLiteral("custom");
        category.sorting = QStringLiteral("manual");
        category.channelIds = QStringList{"first", "unresolved", "second"};
        SidebarTeamState state;
        state.categories.insert(categoryId, category);
        state.order = QStringList{categoryId};
        server.categoryState = QJsonObject{{"categories", QJsonArray{category.toJson()}},
            {"order", QJsonArray::fromStringList(state.order)}};

        SingleAccountTestSession fixture(QStringLiteral("channel-order-local"));
        bool loggedIn = false;
        fixture.backend.login(credentials(server, QStringLiteral("channel-order-token")),
            [&loggedIn](const QString& token) { loggedIn = !token.isEmpty(); });
        QTRY_VERIFY(loggedIn);
        auto* storage = fixture.account.storage();
        auto* team = storage->getTeamById(teamId);
        if (!team) team = storage->addTeam(QJsonObject{{"id", teamId}, {"display_name", "Team"}});
        QVERIFY(team);
        for (const auto& id : {QStringLiteral("first"), QStringLiteral("second")})
            QVERIFY(storage->addTeamChannel(*team, QJsonObject{{"id", id}, {"team_id", teamId},
                {"type", "O"}, {"name", id}, {"display_name", id}}));
        auto& conversations = fixture.account.conversations();
        conversations.applyLocalTeamState(teamId, state);
        int completions = 0;
        bool accepted = false;
        auto done = [&](bool ok) { accepted = ok; ++completions; };
        const QStringList moved{"second", "first", "unresolved"};
        QVERIFY(conversations.moveChannelRelative(teamId, categoryId, categoryId,
            "second", "first", false, true, {}, done));
        QTRY_COMPARE(completions, 1);
        QVERIFY(accepted);
        QCOMPARE(conversations.teamState(teamId)->category(categoryId)->channelIds, moved);
        QTRY_VERIFY(server.categoryReads > 0);
        server.rejectCategoryWrite = true;
        QVERIFY(conversations.moveChannelRelative(teamId, categoryId, categoryId,
            "second", "first", true, true, {}, done));
        QTRY_COMPARE(completions, 2);
        QVERIFY(!accepted);
        QCOMPARE(conversations.teamState(teamId)->category(categoryId)->channelIds, moved);
        QCOMPARE(server.categoryWriteRequests, 2);

        server.rejectCategoryWrite = false;
        conversations.setCategorySorting(teamId, categoryId, "alpha", done);
        QTRY_COMPARE(completions, 3);
        QVERIFY(accepted);
        conversations.setCategorySorting(teamId, categoryId, "manual", done);
        QTRY_COMPARE(completions, 4);
        QVERIFY(accepted);
        QCOMPARE(conversations.teamState(teamId)->category(categoryId)->channelIds,
                 (QStringList{"first", "second", "unresolved"}));
        conversations.setCategorySorting(teamId, categoryId, "manual", done);
        QCOMPARE(completions, 5);
        QCOMPARE(server.categoryWriteRequests, 4);

        // Menu projection is not an admission gate: reject invalid moves in
        // the account service even when called without either frontend.
        auto invalidState = *conversations.teamState(teamId);
        auto wrongType = category;
        wrongType.id = QStringLiteral("dm-only");
        wrongType.type = QStringLiteral("direct_messages");
        invalidState.categories.insert(wrongType.id, wrongType);
        invalidState.order.append(wrongType.id);
        conversations.applyLocalTeamState(teamId, invalidState);
        conversations.moveChannelToCategory(teamId, "first", wrongType.id, done);
        QCOMPARE(completions, 6);
        QVERIFY(!accepted);
        QCOMPARE(server.categoryWriteRequests, 4);
    }

    void preferencesCoalesceReadsAndDiscardStaleSnapshots()
    {
        FakeMattermostServer server("preference-user");
        const auto pref = [](const QString& value) {
            return QJsonObject{{"user_id", "preference-user"}, {"category", "example"},
                               {"name", "setting"}, {"value", value}};
        };
        server.ownPreferences = QJsonArray{pref("old")};
        server.holdPreferenceSnapshot = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        QSignalSpy snapshots(&backend.preferences(), &UserPreferencesSync::snapshotReceived);
        QSignalSpy changes(&backend.preferences(), &UserPreferencesSync::changed);
        bool ready = false;
        backend.login(credentials(server, QStringLiteral("preference-token")),
            [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        QTRY_COMPARE(server.heldPreferenceSnapshots.size(), 1);
        backend.retrieveUserPreferences();
        backend.preferences().ensureLoaded();
        QCOMPARE(server.preferencesRequests, 1);

        server.ownPreferences = QJsonArray{pref("new")};
        WebSocketEventHandler events(backend);
        const auto eventData = QString::fromUtf8(QJsonDocument(server.ownPreferences).toJson(QJsonDocument::Compact));
        events.handleEvent(PreferencesChangedEvent(QJsonObject{{"preferences", eventData}}, {}));
        QCOMPARE(changes.count(), 1);
        QCOMPARE(snapshots.count(), 0);
        server.releasePreferenceSnapshots();
        QTRY_VERIFY(backend.preferences().loaded());
        QCOMPARE(server.preferencesRequests, 2);
        QCOMPARE(snapshots.count(), 1);
        QCOMPARE(backend.preferences().snapshot().first().toObject().value("value").toString(), QStringLiteral("new"));
    }

    void bookmarksUseServerPreferencesAndRecoverFailedWrites()
    {
        FakeMattermostServer server("bookmark-user");
        server.bookmarkPreferenceFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager desktop;
        auto* first = desktop.createAccount();
        bool firstReady = false;
        first->login(credentials(server, QStringLiteral("desktop-token")), {},
            [&](bool ok, const QString&) { firstReady = ok; }, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(firstReady);
        QVERIFY(first->saveSearch({}, "from:user-a", "First"));
        // No event-loop turn between these edits: the first asynchronous
        // acknowledgment must own its JSON value after flush returns, and
        // must not clear the newer pending edit of the same key.
        QVERIFY(first->saveSearch({}, "from:user-a", "Intermediate"));
        QVERIFY(first->saveSearch({}, "from:user-a", "First"));
        QVERIFY(first->saveSearch({}, "from:user-a", "Updated before acknowledgment"));
        QTRY_COMPARE(server.directPreferenceWrites.size(), 2);
        QTRY_COMPARE(server.ownPreferences.size(), 1);
        QTRY_VERIFY(first->record()->pendingSavedSearches.isEmpty());
        QCOMPARE(first->savedSearches().first().name, QStringLiteral("Updated before acknowledgment"));
        const auto key = first->savedSearches().first().id;
        QCOMPARE(key.size(), 32);
        const auto preference = server.ownPreferences.first().toObject();
        QCOMPARE(preference.value("user_id").toString(), QStringLiteral("bookmark-user"));
        QCOMPARE(preference.value("category").toString(), WorkspaceLayout::savedSearchCategory());
        QCOMPARE(preference.value("name").toString(), key);
        QCOMPARE(QJsonDocument::fromJson(preference.value("value").toString().toUtf8())
                     .object().value("name").toString(), QStringLiteral("Updated before acknowledgment"));

        // A separate catalog (another device) reads the same server state.
        AccountManager mobile;
        auto* second = mobile.createAccount();
        bool secondReady = false;
        second->login(credentials(server, QStringLiteral("mobile-token")), {},
            [&](bool ok, const QString&) { secondReady = ok; }, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(secondReady);
        QTRY_COMPARE(second->savedSearches().size(), 1);
        QCOMPARE(second->savedSearches().first().id, key);
        QCOMPARE(second->savedSearches().first().name, QStringLiteral("Updated before acknowledgment"));

        QVERIFY(second->saveSearch({}, "from:user-a", "Renamed"));
        QTRY_VERIFY(second->record()->pendingSavedSearches.isEmpty());
        QCOMPARE(server.ownPreferences.size(), 1);
        WebSocketEventHandler desktopEvents(*first->backend());
        const auto update = QString::fromUtf8(QJsonDocument(server.ownPreferences).toJson(QJsonDocument::Compact));
        desktopEvents.handleEvent(PreferencesChangedEvent(QJsonObject{{"preferences", update}}, {}));
        QTRY_COMPARE(first->savedSearches().first().name, QStringLiteral("Renamed"));

        // Reject deletion once; retain the tombstone even across serialization
        // and a stale server snapshot. Retry on successful refresh.
        int rejectedWrites = 0;
        connect(second->backend(), &Backend::onNetworkError, this,
                [&](uint32_t, const QString&) { ++rejectedWrites; });
        server.rejectBookmarkWrites = true;
        QVERIFY(second->removeSavedSearch(key));
        QTRY_COMPARE(server.preferenceDeleteWrites.size(), 1);
        QTRY_VERIFY(rejectedWrites > 0);
        QVERIFY(second->savedSearches().isEmpty());
        QVERIFY(second->record()->pendingSavedSearches.value(key).isNull());
        const auto persisted = WorkspaceLayout::fromJson(mobile.layout().toJson());
        QVERIFY(persisted);
        QVERIFY(persisted->account(second->id())->pendingSavedSearches.contains(key));
        server.rejectBookmarkWrites = false;
        second->backend()->retrieveUserPreferences();
        QTRY_VERIFY(server.ownPreferences.isEmpty());
        QTRY_VERIFY(second->record()->pendingSavedSearches.isEmpty());
        const auto deletion = QString::fromUtf8(QJsonDocument(QJsonArray{preference}).toJson(QJsonDocument::Compact));
        desktopEvents.handleEvent(PreferencesDeletedEvent(QJsonObject{{"preferences", deletion}}, {}));
        QTRY_VERIFY(first->savedSearches().isEmpty());

        // A fresh authoritative read also removes a stale local cache.
        first->backend()->retrieveUserPreferences();
        QTRY_VERIFY(first->savedSearches().isEmpty());
    }

    void directVisibilityUsesNormalizedPeerAndConfirmedPreference()
    {
        FakeMattermostServer server("visibility-user");
        server.directVisibilityFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("visibility-local"));
        bool loggedIn = false;
        fixture.backend.login(credentials(server, QStringLiteral("visibility-token")),
            [&loggedIn](const QString& token) { loggedIn = !token.isEmpty(); });
        QTRY_VERIFY(loggedIn);
        auto& conversations = fixture.account.conversations();
        bool preferencesReady = false;
        conversations.retrieveChannelPreferences([&] { preferencesReady = true; });
        QTRY_VERIFY(preferencesReady);
        auto* storage = fixture.account.storage();
        auto* direct = storage->addDirectChannel(QJsonObject{{"id", "visibility-dm"}, {"type", "D"},
            {"name", "visibility-user__visibility-peer"}});
        auto* group = storage->addGroupChannel(QJsonObject{{"id", "visibility-gm"}, {"type", "G"}, {"name", "group"}});
        QVERIFY(direct && group);
        QCOMPARE(direct->name, QStringLiteral("visibility-peer"));

        // A complete snapshot and subsequent single-key deltas use the
        // same projection. Removing one visibility preference must not
        // reset another conversation's explicit hide.
        const QJsonObject hiddenDirect{{"user_id", "visibility-user"},
            {"category", "direct_channel_show"}, {"name", direct->name}, {"value", "false"}};
        const QJsonObject hiddenGroup{{"user_id", "visibility-user"},
            {"category", "group_channel_show"}, {"name", group->id}, {"value", "false"}};
        server.ownPreferences = QJsonArray{hiddenDirect, hiddenGroup};
        fixture.backend.retrieveUserPreferences();
        QTRY_VERIFY(!conversations.visibleDirectConversationIds().contains(direct->id)
                    && !conversations.visibleDirectConversationIds().contains(group->id));
        WebSocketEventHandler events(fixture.backend);
        const auto removePreference = [&events](const QJsonObject& preference) {
            const auto data = QString::fromUtf8(QJsonDocument(QJsonArray{preference}).toJson(QJsonDocument::Compact));
            events.handleEvent(PreferencesDeletedEvent(QJsonObject{{"preferences", data}}, {}));
        };
        server.ownPreferences = QJsonArray{hiddenGroup};
        removePreference(hiddenDirect);
        QVERIFY(conversations.visibleDirectConversationIds().contains(direct->id));
        QVERIFY(!conversations.visibleDirectConversationIds().contains(group->id));
        server.ownPreferences = {};
        removePreference(hiddenGroup);
        QVERIFY(conversations.visibleDirectConversationIds().contains(group->id));

        for (auto* channel : {direct, group}) {
            QVERIFY(conversations.canHideDirectConversation(*channel));
            QVERIFY(conversations.visibleDirectConversationIds().contains(channel->id));
            int completions = 0;
            bool accepted = false;
            server.rejectDirectVisibility = true;
            conversations.hideDirectConversation(*channel, [&](bool ok) { accepted = ok; ++completions; });
            QTRY_COMPARE(completions, 1);
            QVERIFY(!accepted);
            QVERIFY(conversations.visibleDirectConversationIds().contains(channel->id));
            server.rejectDirectVisibility = false;
            conversations.hideDirectConversation(*channel, [&](bool ok) { accepted = ok; ++completions; });
            QTRY_COMPARE(completions, 2);
            QVERIFY(accepted);
            QVERIFY(!conversations.visibleDirectConversationIds().contains(channel->id));
            QCOMPARE(storage->getChannelById(channel->id), channel);
            const auto hide = server.directPreferenceWrites.last().first().toObject();
            const bool isDirect = channel == direct;
            QCOMPARE(hide.value("name").toString(), isDirect ? direct->name : group->id);
            QCOMPARE(hide.value("category").toString(), isDirect
                ? QStringLiteral("direct_channel_show") : QStringLiteral("group_channel_show"));
            QCOMPARE(hide.value("value").toString(), QStringLiteral("false"));
            const auto writes = server.directPreferenceWrites.size();
            conversations.resurfaceDirectConversation(*channel, 1000);
            QVERIFY(conversations.visibleDirectConversationIds().contains(channel->id));
            QTRY_VERIFY(server.directPreferenceWrites.size() > writes);
            QCOMPARE(server.directPreferenceWrites.last().first().toObject().value("value").toString(), QStringLiteral("true"));
        }
        // A post arriving after the hide was admitted must win over its reply.
        int completions = 0;
        const auto writes = server.directPreferenceWrites.size();
        conversations.hideDirectConversation(*direct, [&](bool ok) { if (ok) ++completions; });
        conversations.resurfaceDirectConversation(*direct, 2000);
        QTRY_COMPARE(completions, 1);
        QTRY_VERIFY(server.directPreferenceWrites.size() >= writes + 2);
        QVERIFY(conversations.visibleDirectConversationIds().contains(direct->id));
        QCOMPARE(server.directPreferenceWrites.last().first().toObject().value("value").toString(), QStringLiteral("true"));
    }

    void sharedUserGroupModelOwnsStagedEditing()
    {
        FakeMattermostServer server("shared-group-user");
        server.groupMemberFixture = true;
        server.groupMutationFixture = true;
        server.groupDirectoryRows = QJsonArray{
            QJsonObject{{"id", "group"}, {"name", "group"}, {"display_name", "Custom"}, {"source", "custom"}},
            QJsonObject{{"id", "ldap"}, {"name", "ldap"}, {"display_name", "Directory"}, {"source", "ldap"}}};
        server.groupMemberRows = {QJsonArray{QJsonObject{{"id", "keep"}, {"username", "keep"}},
                                           QJsonObject{{"id", "remove"}, {"username", "remove"}}}};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("shared-group-local"));
        bool loggedIn = false;
        fixture.backend.login(credentials(server, QStringLiteral("shared-group-token")),
            [&loggedIn](const QString& token) { loggedIn = !token.isEmpty(); });
        QTRY_VERIFY(loggedIn);
        UserGroupsModel model;
        QSignalSpy saved(&model, &UserGroupsModel::saved);
        QSignalSpy changed(&model, &UserGroupsModel::changed);
        model.open(fixture.account);
        QCOMPARE(changed.size(), 1);
        QVERIFY(model.active());
        QTRY_VERIFY(!model.busy());
        QCOMPARE(model.groups().size(), 2);

        server.rejectedGroupMemberPage = 0;
        QVERIFY(model.openGroup(QStringLiteral("group")));
        QTRY_VERIFY(!model.busy());
        QVERIFY(!model.membersReady());
        QVERIFY(!model.canEdit());
        QVERIFY(!model.error().isEmpty());
        model.save(QStringLiteral("Custom"), QStringLiteral("group"));
        QVERIFY(server.groupMutationRequests.isEmpty());

        server.rejectedGroupMemberPage = -1;
        model.loadMembers();
        QTRY_VERIFY(model.membersReady());
        QVERIFY(model.canEdit());
        QCOMPARE(model.members().size(), 2);
        model.toggleMember(QStringLiteral("unknown"));
        QCOMPARE(model.members().size(), 2);
        model.toggleMember(QStringLiteral("remove"));
        QCOMPARE(model.members().size(), 1);
        // Local staging alone must never mutate server membership.
        QVERIFY(server.groupMutationRequests.isEmpty());

        server.rejectGroupRemoval = true;
        model.save(QStringLiteral("Custom"), QStringLiteral("group"));
        QTRY_VERIFY(!model.busy());
        QVERIFY(model.editing());
        QCOMPARE(saved.size(), 0);
        QCOMPARE(model.members().size(), 1);
        QCOMPARE(server.groupMutationRequests, (QList<QByteArray>{"PUT", "DELETE"}));

        server.rejectGroupRemoval = false;
        server.groupMutationRequests.clear();
        model.save(QStringLiteral("Custom"), QStringLiteral("group"));
        QTRY_COMPARE(saved.size(), 1);
        QTRY_VERIFY(!model.busy());
        QVERIFY(!model.editing());
        QCOMPARE(server.groupMutationRequests, (QList<QByteArray>{"PUT", "DELETE"}));

        QVERIFY(model.openGroup(QStringLiteral("ldap")));
        QTRY_VERIFY(model.membersReady());
        QVERIFY(!model.canEdit());
        const auto count = model.members().size();
        model.toggleMember(QStringLiteral("keep"));
        QCOMPARE(model.members().size(), count);
        model.back();
        model.clear();
        QVERIFY(!model.active());
        QVERIFY(!model.editing());
        QVERIFY(model.groups().isEmpty());
        QVERIFY(!model.createGroup());

        // Closing the popup from its opening notification must not rebind
        // the model or issue a search after the close.
        const auto closeObserver = connect(&model, &UserGroupsModel::changed, &model, [&] {
            if (model.active())
                model.clear();
        });
        model.open(fixture.account);
        disconnect(closeObserver);
        QVERIFY(!model.active());
        QVERIFY(!model.busy());
    }

    void groupEditRetriesOnlyUnconfirmedMembershipChanges()
    {
        FakeMattermostServer server("group-editor-user");
        server.groupMutationFixture = true;
        server.rejectGroupRemoval = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("group-editor-token")),
            [&ready](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& service = MentionGroupService::instance(backend);
        QSet<QString> confirmed{QStringLiteral("keep"), QStringLiteral("remove")};
        const QSet<QString> desired{QStringLiteral("keep"), QStringLiteral("add")};
        bool accepted = false;
        int completed = 0;
        const auto done = [&](MentionGroupMutationResult result, QSet<QString> members) {
            accepted = result.ok;
            confirmed = std::move(members);
            ++completed;
        };
        service.updateCustomGroupAndMembers(QStringLiteral("group"), QStringLiteral("Group"),
            QStringLiteral("group"), confirmed, desired, done);
        QTRY_COMPARE(completed, 1);
        QVERIFY(!accepted);
        QCOMPARE(confirmed, (QSet<QString>{QStringLiteral("keep"), QStringLiteral("remove"), QStringLiteral("add")}));
        QCOMPARE(server.groupMutationRequests, (QList<QByteArray>{"PUT", "POST", "DELETE"}));
        QCOMPARE(server.groupMutationPayloads.at(1).value("user_ids").toArray(), (QJsonArray{"add"}));
        QCOMPARE(server.groupMutationPayloads.at(2).value("user_ids").toArray(), (QJsonArray{"remove"}));

        server.rejectGroupRemoval = false;
        server.groupMutationRequests.clear();
        server.groupMutationPayloads.clear();
        service.updateCustomGroupAndMembers(QStringLiteral("group"), QStringLiteral("Group"),
            QStringLiteral("group"), confirmed, desired, done);
        QTRY_COMPARE(completed, 2);
        QVERIFY(accepted);
        QCOMPARE(confirmed, desired);
        QCOMPARE(server.groupMutationRequests, (QList<QByteArray>{"PUT", "DELETE"}));
        QCOMPARE(server.groupMutationPayloads.at(1).value("user_ids").toArray(), (QJsonArray{"remove"}));
    }

    void groupMemberDirectoryRejectsIncompleteMembership()
    {
        FakeMattermostServer server("mention-group-user");
        server.groupMemberFixture = true;
        QJsonArray first;
        for (int i = 0; i < 100; ++i)
            first.append(QJsonObject{{"id", QStringLiteral("member-%1").arg(i)}});
        server.groupMemberRows = {first, QJsonArray{QJsonObject{{"id", "member-99"}},
                                                   QJsonObject{{"id", "member-100"}}}};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("mention-group-token")),
            [&ready](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        int completed = 0, failed = 0;
        QVector<MentionGroupMember> members;
        const auto done = [&](QVector<MentionGroupMember> rows) { members = std::move(rows); ++completed; };
        const auto error = [&](const QString&) { ++failed; };
        auto& service = MentionGroupService::instance(backend);
        service.retrieveMembers(QStringLiteral("group"), done, error);
        QTRY_VERIFY(completed || failed);
        QCOMPARE(server.groupMemberPages, (QList<int>{0, 1}));
        QCOMPARE(completed, 1);
        QCOMPARE(failed, 0);
        QCOMPARE(members.size(), 101);

        server.groupMemberPages.clear();
        server.rejectedGroupMemberPage = 1;
        service.retrieveMembers(QStringLiteral("group"), done, error);
        QTRY_VERIFY(failed || completed > 1);
        QCOMPARE(failed, 1);
        QCOMPARE(completed, 1);
        QCOMPARE(server.groupMemberPages, (QList<int>{0, 1}));

        server.groupMemberPages.clear();
        server.rejectedGroupMemberPage = -1;
        server.repeatGroupMemberPage = true;
        service.retrieveMembers(QStringLiteral("group"), done, error);
        QTRY_VERIFY(failed > 1 || completed > 1);
        QCOMPARE(failed, 2);
        QCOMPARE(completed, 1);
        QCOMPARE(server.groupMemberPages, (QList<int>{0, 1}));
    }

    void joinableTeamsPaginateAndReportIncompleteDirectory()
    {
        FakeMattermostServer server("team-directory-user");
        server.teamDirectoryFixture = true;
        QJsonArray first;
        for (int i = 0; i < 200; ++i)
            first.append(QJsonObject{{"id", QStringLiteral("team-%1").arg(i)}});
        server.teamDirectoryRows = {first, QJsonArray{QJsonObject{{"id", "team-199"}},
                                                      QJsonObject{{"id", "team-200"}}}};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("team-directory-token")),
            [&ready](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        int completed = 0, failed = 0;
        QJsonArray result;
        const auto done = [&](QJsonArray rows) { result = std::move(rows); ++completed; };
        const auto error = [&] { ++failed; };
        backend.retrieveJoinableTeams(done, error);
        QTRY_VERIFY(completed || failed);
        QCOMPARE(server.teamDirectoryPages, (QList<int>{0, 1}));
        QCOMPARE(completed, 1);
        QCOMPARE(failed, 0);
        QCOMPARE(result.size(), 201);
        QCOMPARE(result.last().toObject().value("id").toString(), QStringLiteral("team-200"));

        server.teamDirectoryPages.clear();
        server.rejectedTeamDirectoryPage = 1;
        backend.retrieveJoinableTeams(done, error);
        QTRY_COMPARE(failed, 1);
        QCOMPARE(completed, 1);
        QCOMPARE(server.teamDirectoryPages, (QList<int>{0, 1}));

        server.teamDirectoryPages.clear();
        server.rejectedTeamDirectoryPage = -1;
        server.repeatTeamDirectoryPage = true;
        backend.retrieveJoinableTeams(done, error);
        QTRY_COMPARE(failed, 2);
        QCOMPARE(completed, 1);
        QCOMPARE(server.teamDirectoryPages, (QList<int>{0, 1}));
    }

    void teamRemovalReportsServerResultWithoutErasingCatalog()
    {
        FakeMattermostServer server("leave-user");
        server.teamLeaveFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("leave-token")),
            [&ready](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& storage = backend.getStorage();
        auto* team = storage.addTeam(QJsonObject{{"id", "leave-team"}, {"display_name", "Team"}});
        QVERIFY(team);
        int completions = 0;
        bool accepted = false;
        QString error;
        auto done = [&](bool ok, const QString& message) { accepted = ok; error = message; ++completions; };
        server.rejectTeamLeave = true;
        backend.removeUserFromTeam(*team, "leave-user", done);
        QTRY_COMPARE(completions, 1);
        QVERIFY(!accepted);
        QCOMPARE(error, QStringLiteral("team leave rejected"));
        QCOMPARE(storage.getTeamById("leave-team"), team);
        server.rejectTeamLeave = false;
        backend.removeUserFromTeam(*team, "leave-user", done);
        QTRY_COMPARE(completions, 2);
        QVERIFY(accepted);
        QVERIFY(error.isEmpty());
        QCOMPARE(server.teamLeaveRequests.size(), 2);
        QVERIFY(server.teamLeaveRequests.last().startsWith("DELETE /api/v4/teams/leave-team/members/leave-user "));
        QCOMPARE(storage.getTeamById("leave-team"), team);
    }

    void postActionFailureDoesNotAdmitServerDialog()
    {
        FakeMattermostServer server("action-user");
        server.postActionFixture = true;
        server.postActionResponse = QJsonObject{{"status", "OK"}, {"trigger_id", "action-trigger"}};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("action-token")),
            [&ready](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        BackendPost post(QJsonObject{{"id", "action-post"}, {"channel_id", "action-channel"},
            {"user_id", "action-user"}, {"message", "Action"}}, backend.getStorage());
        QSignalSpy scoped(&ServerUiService::instance(backend), &ServerUiService::scopedInteractiveDialogRequested);
        OpenDialogEvent event("action-trigger");
        event.dialog = QJsonObject{{"title", "Confirm"}};
        event.url = QStringLiteral("https://example.test/dialog");
        backend.getServerDialogsMap().addEvent(event);
        server.postActionStatus = QByteArrayLiteral("400 Bad Request");
        int completions = 0;
        bool accepted = true;
        backend.sendPostAction(post, "button", "action-team",
            [&](bool success, const QString&) { accepted = success; ++completions; }, "old-context");
        QTRY_COMPARE(completions, 1);
        QVERIFY(!accepted);
        QCOMPARE(scoped.size(), 0);
        server.postActionStatus = QByteArrayLiteral("200 OK");
        server.postActionResponse = QJsonObject{{"status", "OK"}, {"trigger_id", "second-trigger"}};
        OpenDialogEvent second("second-trigger");
        second.dialog = event.dialog;
        second.url = event.url;
        backend.getServerDialogsMap().addEvent(second);
        backend.sendPostAction(post, "button", "action-team",
            [&](bool success, const QString&) { accepted = success; ++completions; }, "new-context");
        QTRY_COMPARE(completions, 2);
        QVERIFY(accepted);
        QCOMPARE(scoped.size(), 1);
        QCOMPARE(scoped.first().at(4).toString(), QStringLiteral("new-context"));
        QCOMPARE(server.postActionRequests, 2);
    }

    void sharedDialogValidationRejectsInvalidAndDuplicateFields()
    {
        const QJsonObject count{{"name", "count"}, {"type", "text"}, {"subtype", "number"}};
        const QJsonObject flag{{"name", "flag"}, {"type", "bool"}};
        const QJsonObject choice{{"name", "choice"}, {"type", "select"}, {"multiselect", true},
            {"options", QJsonArray{QJsonObject{{"value", "one"}}, QJsonObject{{"value", "two"}}}}};
        const QJsonObject date{{"name", "date"}, {"type", "date"}};
        const QJsonObject optional{{"name", "optional"}, {"type", "text"}, {"optional", true}};
        QJsonObject definition{{"elements", QJsonArray{count, flag, choice, date, optional}}};
        QJsonObject submission;
        const QVariantList values{QStringLiteral("0"), false, QVariantList{QStringLiteral("two")},
            QStringLiteral("2030-01-02"), QString()};
        QVERIFY(InteractiveDialogModel::collectSubmission(definition, values, submission).isEmpty());
        QCOMPARE(submission.value("count").toInt(-1), 0);
        QVERIFY(submission.contains("flag"));
        QVERIFY(!submission.value("flag").toBool());
        QCOMPARE(submission.value("choice").toArray(), (QJsonArray{"two"}));
        QVERIFY(!submission.contains("optional"));

        auto bad = values;
        bad[0] = QString();
        QVERIFY(!InteractiveDialogModel::collectSubmission(definition, bad, submission).isEmpty());
        bad = values;
        bad[2] = QVariantList{QStringLiteral("unknown")};
        QVERIFY(!InteractiveDialogModel::collectSubmission(definition, bad, submission).isEmpty());
        bad = values;
        bad[3] = QStringLiteral("2030-02-31");
        QVERIFY(!InteractiveDialogModel::collectSubmission(definition, bad, submission).isEmpty());
        definition.insert("elements", QJsonArray{optional, optional});
        QVERIFY(!InteractiveDialogModel::collectSubmission(definition, {QString(), QString()}, submission).isEmpty());
        definition.insert("elements", QJsonArray{QJsonObject{{"name", "text"}, {"type", "text"}, {"min_length", 2}}});
        QVERIFY(!InteractiveDialogModel::collectSubmission(definition, {QStringLiteral("a")}, submission).isEmpty());
        auto dynamic = choice;
        dynamic.insert("data_source", "users");
        definition.insert("elements", QJsonArray{dynamic});
        QVERIFY(!InteractiveDialogModel::collectSubmission(definition, {QVariantList{}}, submission).isEmpty());
    }

    void sharedDialogRetainsFormUntilConfirmedAndFencesStaleTokens()
    {
        FakeMattermostServer server("dialog-user");
        server.dialogSubmitFixture = true;
        server.rejectDialogSubmit = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        bool ready = false;
        backend.restoreLogin(credentials(server, QStringLiteral("dialog-token")),
            [&ready](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        InteractiveDialogModel model;
        QSignalSpy failed(&model, &InteractiveDialogModel::failed);
        QSignalSpy closed(&model, &InteractiveDialogModel::closed);
        const QJsonObject definition{{"callback_id", "callback"}, {"notify_on_cancel", true},
            {"elements", QJsonArray{QJsonObject{{"name", "message"}, {"type", "text"}}}}};
        QVERIFY(model.open(backend, definition, "https://example.test/dialog", "channel", "team"));
        const auto token = model.token();
        QVERIFY(model.supported());
        model.submit(token, {QString()});
        QCOMPARE(failed.size(), 1);
        QVERIFY(server.dialogSubmissions.isEmpty());
        model.submit(token, {QStringLiteral("first")});
        QVERIFY(model.busy());
        model.submit(token, {QStringLiteral("duplicate")});
        QTRY_COMPARE(failed.size(), 2);
        QVERIFY(model.active());
        QVERIFY(!model.busy());
        QCOMPARE(closed.size(), 0);
        QCOMPARE(server.dialogSubmissions.size(), 1);
        QCOMPARE(server.dialogSubmissions.first().value("channel_id").toString(), QStringLiteral("channel"));
        QCOMPARE(server.dialogSubmissions.first().value("submission").toObject().value("message").toString(),
            QStringLiteral("first"));

        server.rejectDialogSubmit = false;
        model.submit(token, {QStringLiteral("corrected")});
        QTRY_COMPARE(closed.size(), 1);
        QVERIFY(closed.last().at(1).toBool());
        QVERIFY(!model.active());
        QCOMPARE(server.dialogSubmissions.size(), 2);
        QVERIFY(model.open(backend, definition, "https://example.test/dialog", "other", "team"));
        const auto next = model.token();
        QVERIFY(next != token);
        model.submit(token, {QStringLiteral("stale")});
        model.cancel(token);
        QVERIFY(model.active());
        QCOMPARE(server.dialogSubmissions.size(), 2);
        model.cancel(next);
        QTRY_COMPARE(server.dialogSubmissions.size(), 3);
        QVERIFY(server.dialogSubmissions.last().value("cancelled").toBool());
        QCOMPARE(closed.size(), 2);
        QVERIFY(!closed.last().at(1).toBool());
        QVERIFY(model.open(backend, definition, "https://example.test/dialog", "channel", "team"));
        model.clear();
        QCOMPARE(closed.size(), 3);
        QCOMPARE(server.dialogSubmissions.size(), 3);
    }

    void dialogDefaultsRetainZeroAndUnsetRadio()
    {
        QCOMPARE(serverDialogDefaultText(QJsonValue(0)), QStringLiteral("0"));
        QVERIFY(!serverDialogDefaultBool(QJsonValue(false)));
        QVERIFY(serverDialogDefaultBool(QJsonValue(QStringLiteral(" YES "))));
        QCOMPARE(serverDialogTextValue(QStringLiteral("0"), QStringLiteral("number")).toInt(-1), 0);
        QJsonObject field{{"type", "radio"}, {"options", QJsonArray{
            QJsonObject{{"value", "first"}}, QJsonObject{{"value", 0}}}}};
        QCOMPARE(serverDialogInitialChoice(field), -1);
        field.insert("default", 0);
        QCOMPARE(serverDialogInitialChoice(field), 1);
        field.remove("default");
        field.insert("type", "select");
        QCOMPARE(serverDialogInitialChoice(field), 0);
        field.insert("optional", true);
        QCOMPARE(serverDialogInitialChoice(field), -1);
        field.insert("default", "0,unknown,0");
        QCOMPARE(serverDialogMultiDefaults(field), QStringList{QStringLiteral("0")});
    }

    void networkHintsDoNotBypassWebSocketBackoffRepeatedly()
    {
        FakeMattermostServer server(QByteArrayLiteral("retry-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        using State = WebSocketConnector::ConnectionState;
        int attempts = 0;
        connect(&backend, &Backend::onWebSocketConnectionStateChanged, this,
                [&](State state) {
            if (state == State::Connecting)
                ++attempts;
        });
        bool ready = false;
        backend.login(credentials(server, QStringLiteral("retry-token")),
                      [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        // The HTTP fixture deliberately cannot upgrade to a WebSocket.
        QTRY_COMPARE(backend.webSocketConnectionState(), State::WaitingForReconnect);
        const int initialAttempts = attempts;
        backend.onNetworkChanged();
        QTRY_COMPARE(attempts, initialAttempts + 1);
        QTRY_COMPARE(backend.webSocketConnectionState(), State::WaitingForReconnect);

        for (int i = 0; i < 10; ++i) {
            backend.onNetworkChanged();
            QTest::qWait(20);
        }
        QCOMPARE(attempts, initialAttempts + 1);
        QCOMPARE(backend.webSocketConnectionState(), State::WaitingForReconnect);

        // Suppressing hints must not suppress the ordinary retry timer.
        QTRY_VERIFY_WITH_TIMEOUT(attempts > initialAttempts + 1, 8000);
    }

    void savedTokenVerificationClassifiesGatewayAndServerOutages()
    {
        // The protocol client retries transient gateway failures itself,
        // retaining the saved token and completing only once.
        for (const QByteArray& status : {QByteArrayLiteral("503 Service Unavailable"),
                                        QByteArrayLiteral("403 Forbidden"),
                                        QByteArrayLiteral("404 Not Found")}) {
            FakeMattermostServer server(QByteArrayLiteral("vpn-user"));
            server.transientIdentityStatus = status;
            server.transientIdentityResponses = 1;
            QVERIFY(server.listen(QHostAddress::LocalHost));

            Backend backend;
            const BackendLoginData saved = credentials(
                server, QStringLiteral("saved-work-vpn-token"));
            bool completed = false;
            bool restored = false;
            int completions = 0;
            backend.restoreLogin(saved, [&](const QString& token) {
                ++completions;
                restored = !token.isEmpty();
                completed = true;
            });
            QTRY_VERIFY_WITH_TIMEOUT(completed, 7500);
            QVERIFY(restored);
            QCOMPARE(completions, 1);
            QCOMPARE(server.identityRequests, 2);
            QVERIFY(backend.loggedIn());
            QCOMPARE(backend.getLoginUser().id, QStringLiteral("vpn-user"));
        }
    }

#ifdef MATTERLEAST_ENABLE_AI
    void agentSessionOwnsAndRevokesThreadCapability()
    {
        auto* options = MLOptions::instance();
        const auto enabled = options->value<bool>(AI_AGENT_ENABLED, AI_AGENT_ENABLED_DEFAULT);
        const auto command = options->value<QString>(AI_AGENT_COMMAND, QStringLiteral("hermes"));
        struct Restore {
            MLOptions* options;
            bool enabled;
            QString command;
            ~Restore() {
                options->setValue(AI_AGENT_ENABLED, enabled);
                options->setValue(AI_AGENT_COMMAND, command);
            }
        } restore{options, enabled, command};
        options->setValue(AI_AGENT_ENABLED, false);
        options->setValue(AI_AGENT_COMMAND, QString());

        FakeMattermostServer fake(QByteArrayLiteral("agent-user"));
        QVERIFY(fake.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* account = manager.createAccount();
        bool loggedIn = false;
        account->login(credentials(fake, QStringLiteral("agent-token")), QStringLiteral("Agent"),
            [&](bool ok, const QString&) { loggedIn = ok; },
            Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(loggedIn);
        auto* backend = account->backend();
        QVERIFY(backend && backend->loggedIn());
        auto* channel = backend->getStorage().addGroupChannel(
            QJsonObject{{"id", "agent-channel"}, {"type", "G"}, {"display_name", "Agent"}});
        QVERIFY(channel);
        auto& mcp = AiThreadMcpServer::instance(*backend, account->posts());

        {
            AgentThreadSession disabled(mcp, channel->id, QStringLiteral("root"));
            disabled.initialize();
            QVERIFY(!disabled.available());
            QVERIFY(!mcp.listening());
        }
        options->setValue(AI_AGENT_ENABLED, true);
        {
            AgentThreadSession session(mcp, channel->id, QStringLiteral("root"));
            session.initialize();
            QVERIFY(session.available());
            QVERIFY(mcp.listening());
            QVERIFY(!session.canSend()); // Explicitly no configured executable.
            QVERIFY(!session.submit(QStringLiteral("not ready")));
        }
        QVERIFY(!mcp.listening());

        AgentThreadSession session(mcp, channel->id, QStringLiteral("root"));
        session.initialize();
        QVERIFY(mcp.listening());
        options->setValue(AI_AGENT_ENABLED, false);
        QVERIFY(!session.available());
        QVERIFY(!mcp.listening());

        options->setValue(AI_AGENT_ENABLED, true);
        AgentThreadSession retiring(mcp, channel->id, QStringLiteral("root"));
        retiring.initialize();
        QVERIFY(retiring.available());
        emit backend->sessionEnding();
        QVERIFY(!retiring.available());
        QVERIFY(!mcp.listening());
    }
#endif

    void sidebarSnapshotSurvivesRestartAndReconcilesCanonicalRows()
    {
        FakeMattermostServer server("snapshot-self");
        server.categoryFixture = true;
        server.typingProfileFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString teamId = QStringLiteral("team");
        const QString channelId = QStringLiteral("channel");
        const QString peerId = QStringLiteral("peer");
        const QString dmId = QStringLiteral("dm");
        const QString groupId = QStringLiteral("group");
        const QJsonObject channel{{"id", channelId}, {"team_id", teamId}, {"type", "O"},
            {"name", "channel"}, {"display_name", "Channel"}, {"last_post_at", 2000},
            {"total_msg_count", 2}, {"total_msg_count_root", 2}, {"last_root_post_at", 2000}};
        const QJsonObject dm{{"id", dmId}, {"type", "D"}, {"name", "snapshot-self__peer"}};
        const QJsonObject group{{"id", groupId}, {"type", "G"}, {"name", "group"},
            {"display_name", "fixture, peer, other"}};
        server.ownTeams = QJsonArray{QJsonObject{{"id", teamId}, {"name", "team"}, {"display_name", "Team"}}};
        server.ownChannels = QJsonArray{channel, dm, group};
        server.ownMemberships = QJsonArray{QJsonObject{{"channel_id", channelId}, {"last_viewed_at", 2000},
            {"msg_count", 2}, {"msg_count_root", 2}, {"mention_count", 0}},
            QJsonObject{{"channel_id", dmId}}, QJsonObject{{"channel_id", groupId}}};
        server.typingProfiles.insert(peerId, QJsonObject{{"id", peerId}, {"username", "peer"},
            {"first_name", "Resolved"}, {"last_name", "Peer"}});
        server.presenceRows = QJsonArray{QJsonObject{{"user_id", peerId}, {"status", "online"}}};
        SidebarCategory regular;
        regular.teamId = teamId;
        regular.id = QStringLiteral("regular");
        regular.type = QStringLiteral("channels");
        regular.displayName = QStringLiteral("Channels");
        regular.channelIds = QStringList{channelId};
        SidebarCategory directs;
        directs.teamId = teamId;
        directs.id = QStringLiteral("directs");
        directs.type = QStringLiteral("direct_messages");
        directs.displayName = QStringLiteral("Direct Messages");
        directs.channelIds = QStringList{dmId, groupId};
        server.categoryState = QJsonObject{{"categories", QJsonArray{regular.toJson(), directs.toJson()}},
            {"order", QJsonArray{regular.id, directs.id}}};
        const auto login = credentials(server, QStringLiteral("snapshot-token"));
        QString accountId;
        QByteArray layout;
        {
            AccountManager manager;
            auto* account = manager.createAccount();
            accountId = account->id();
            bool ready = false;
            account->login(login, {}, [&](bool ok, const QString&) { ready = ok; },
                           Account::TokenPersistence::AlreadyStored);
            QTRY_VERIFY(ready);
            QTRY_VERIFY(account->backend()->accountCatalogReady());
            QTRY_VERIFY(!account->conversations().sidebarSnapshot().isEmpty());
            auto* peer = account->storage()->getUserById(peerId);
            QVERIFY(peer);
            QCOMPARE(peer->status, QStringLiteral("online"));
            auto* direct = account->storage()->getChannelById(dmId);
            auto* gm = account->storage()->getChannelById(groupId);
            QVERIFY(direct && gm);
            QCOMPARE(direct->display_name, QStringLiteral("Resolved Peer"));
            // A normalized GM title need not be the server's username list.
            gm->display_name = QStringLiteral("Resolved Peer, Other Person");
            layout = manager.layout().toJson();
        } // The durable account flushes its sidebar snapshot.
        const auto key = QCryptographicHash::hash(accountId.toUtf8(), QCryptographicHash::Sha256).toHex();
        const auto cachePath = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
            .filePath(QStringLiteral("sidebar-accounts/") + QString::fromLatin1(key) + QStringLiteral(".json"));
        QTRY_VERIFY(QFile::exists(cachePath));
        QFile cache(cachePath);
        QVERIFY(cache.open(QIODevice::ReadOnly));
        const auto bytes = cache.readAll();
        cache.close();
        QVERIFY(!bytes.contains("snapshot-token"));
        auto snapshot = QJsonDocument::fromJson(bytes).object();
        QVERIFY(!snapshot.value("identity").toString().isEmpty());

        // Another client marked the last message unread while this one was closed.
        server.ownMemberships.replace(0, QJsonObject{{"channel_id", channelId}, {"last_viewed_at", 1000},
            {"msg_count", 1}, {"msg_count_root", 1}, {"mention_count", 0}});
        AccountManager restored;
        QVERIFY(restored.load(layout));
        auto* account = restored.account(accountId);
        QVERIFY(account);
        QVERIFY(account->storage()->channels.isEmpty());
        // A legacy exception can recover its label without starting a session
        // or consuming the sidebar seed needed by the subsequent login.
        auto& rules = account->conversations();
        rules.setNotificationRule(dmId, false, {0, ConversationsManager::NotificationRule::Mode::AlwaysPopup});
        QVERIFY(rules.notificationChannelName(dmId).isEmpty());
        account->recoverNotificationLabels();
        QTRY_COMPARE(rules.notificationChannelName(dmId), QStringLiteral("Resolved Peer"));
        QVERIFY(!account->backend());
        QVERIFY(account->storage()->channels.isEmpty());
        rules.setNotificationRule(dmId, false, {});
        QPointer<BackendChannel> cachedChannel;
        QPointer<BackendChannel> cachedDm;
        QPointer<BackendUser> cachedPeer;
        SidebarTreeModel model;
        SidebarChannelSources sources;
        sources.bindActivity(model);
        const auto reconcile = [&] {
            const auto* team = account->storage()->getTeamById(teamId);
            const auto* state = account->conversations().teamState(teamId);
            QVERIFY(team && state);
            auto* teamRow = ensureSidebarTeam(model, accountId, teamId, team->display_name).first;
            QVERIFY(teamRow);
            sources.reconcileTeam(accountId, *teamRow, *state, false, nullptr, {});
        };
        QPersistentModelIndex retained, directIndex;
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy moved(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        bool ready = false;
        account->login(login, {}, [&](bool ok, const QString&) {
            // Capture the first projection in the login callback, before the
            // event loop can deliver any fresh catalog/membership responses.
            QVERIFY(ok);
            auto* storage = account->storage();
            cachedChannel = storage->getChannelById(channelId);
            cachedDm = storage->getChannelById(dmId);
            cachedPeer = storage->getUserById(peerId);
            const auto* gm = storage->getChannelById(groupId);
            QVERIFY(cachedChannel && cachedDm && cachedPeer && gm);
            QVERIFY(storage->sidebarMembershipPending(channelId));
            QVERIFY(storage->channelMembershipUnconfirmed(channelId));
            QCOMPARE(gm->display_name, QStringLiteral("Resolved Peer, Other Person"));
            QCOMPARE(account->conversations().channelLastViewedTime(channelId), uint64_t(2000));
            QVERIFY(sources.attach(*account, *account->backend()));
            reconcile();
            const auto rows = model.channelRows().value({accountId, channelId});
            const auto dmRows = model.channelRows().value({accountId, dmId});
            QCOMPARE(rows.size(), 1);
            QCOMPARE(dmRows.size(), 1);
            retained = model.indexForNode(rows.first());
            directIndex = model.indexForNode(dmRows.first());
            QVERIFY(!retained.data(SidebarItem::UnreadRole).toBool());
            QCOMPARE(directIndex.data(Qt::DisplayRole).toString(), QStringLiteral("Resolved Peer"));
            QCOMPARE(directIndex.data(SidebarItem::PresenceRole).toString(), QStringLiteral("online"));
            inserted.clear();
            ready = true;
        }, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        QTRY_VERIFY(account->backend()->accountCatalogReady());
        QVERIFY(!account->storage()->sidebarMembershipPending(channelId));
        QVERIFY(!account->storage()->channelMembershipUnconfirmed(channelId));
        QTRY_VERIFY(!account->conversations().sidebarSnapshot().isEmpty());
        QCOMPARE(account->conversations().channelLastViewedTime(channelId), uint64_t(1000));
        QVERIFY(retained.data(SidebarItem::UnreadRole).toBool());
        bool refreshed = false;
        account->conversations().retrieveCategories(*account->storage()->getTeamById(teamId),
            [&](const SidebarTeamState&) { refreshed = true; });
        QTRY_VERIFY(refreshed);
        QSignalSpy roleChanges(&model, &QAbstractItemModel::dataChanged);
        reconcile();
        QCOMPARE(roleChanges.count(), 0);
        QCOMPARE(account->storage()->getChannelById(channelId), cachedChannel.data());
        QCOMPARE(account->storage()->getChannelById(dmId), cachedDm.data());
        QCOMPARE(account->storage()->getUserById(peerId), cachedPeer.data());
        QVERIFY(retained.isValid() && directIndex.isValid());
        QCOMPARE(inserted.count() + removed.count() + moved.count() + reset.count(), 0);

        // No profile update: presence changed independently while disconnected.
        server.presenceRows = QJsonArray{QJsonObject{{"user_id", peerId}, {"status", "offline"}}};
        const int previousStatusRequests = server.statusRequests;
        const int previousProfileRequests = server.changedProfileRequests;
        emit account->backend()->onWebSocketDisconnect();
        emit account->backend()->onWebSocketConnect();
        QTRY_VERIFY(server.statusRequests > previousStatusRequests);
        QTRY_VERIFY(server.changedProfileRequests > previousProfileRequests);
        QTRY_COMPARE(cachedPeer->status, QStringLiteral("offline"));
        QCOMPARE(directIndex.data(SidebarItem::PresenceRole).toString(), QStringLiteral("offline"));
        QCOMPARE(reset.count(), 0);

        // Reconcile a changed catalog by ID, including revoked membership.
        auto changed = channel;
        changed.insert("display_name", QStringLiteral("Renamed"));
        account->storage()->reconcileOwnChannels(QJsonArray{changed, dm});
        reconcile();
        QCOMPARE(retained.data(Qt::DisplayRole).toString(), QStringLiteral("Renamed"));
        QCOMPARE(account->storage()->getChannelById(channelId), cachedChannel.data());
        QVERIFY(!account->storage()->getChannelById(groupId));
        QCOMPARE(reset.count(), 0);

        // Explicit logout must remove the persisted sidebar, not retain it as
        // though this were an ordinary connection suspension.
        QVERIFY(restored.requestLogout(*account->backend()));
        QTRY_VERIFY(!account->backend());
        QVERIFY(account->storage()->channels.isEmpty());
        QVERIFY(!QFile::exists(cachePath));

        // A valid catalog copied from a different identity must be ignored,
        // even if the local account ID and file name happen to match.
        snapshot.insert("identity", QStringLiteral("different-scope"));
        QVERIFY(cache.open(QIODevice::WriteOnly));
        const auto foreign = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
        QCOMPARE(cache.write(foreign), qint64(foreign.size()));
        cache.close();
        AccountManager cold;
        QVERIFY(cold.load(layout));
        auto* fresh = cold.account(accountId);
        QVERIFY(fresh);
        bool accepted = false;
        fresh->login(login, {}, [&](bool ok, const QString&) {
            QVERIFY(ok);
            QVERIFY(fresh->storage()->teams.empty());
            QVERIFY(fresh->storage()->channels.isEmpty());
            QVERIFY(!fresh->storage()->getUserById(peerId));
            accepted = true;
        }, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(accepted);
        QTRY_VERIFY(fresh->backend()->accountCatalogReady());
        QVERIFY(fresh->storage()->getChannelById(channelId));
        QVERIFY(cold.requestLogout(*fresh->backend()));
        QTRY_VERIFY(!fresh->backend());
        QVERIFY(!QFile::exists(cachePath));
    }

    void reconnectReusesCanonicalStorageAndRefreshesCatalog()
    {
        FakeMattermostServer server(QByteArrayLiteral("persistent-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString teamId = QStringLiteral("persistent-team");
        const QString channelId = QStringLiteral("persistent-channel");
        QJsonObject team{{QStringLiteral("id"), teamId},
                         {QStringLiteral("display_name"), QStringLiteral("Before")}};
        QJsonObject channel{{QStringLiteral("id"), channelId},
                            {QStringLiteral("team_id"), teamId},
                            {QStringLiteral("type"), QStringLiteral("O")},
                            {QStringLiteral("display_name"), QStringLiteral("Before")},
                            {QStringLiteral("total_msg_count_root"), 1},
                            {QStringLiteral("total_msg_count"), 1},
                            {QStringLiteral("last_root_post_at"), 1000},
                            {QStringLiteral("last_post_at"), 1000}};
        server.ownTeams = QJsonArray{team};
        server.ownChannels = QJsonArray{channel};
        AccountManager manager;
        auto* account = manager.createAccount();
        auto* storage = account->storage();
        QPointer<AvatarService> avatars(AvatarService::forAccount(*account));
        QVERIFY(avatars);
        const auto login = credentials(server, QStringLiteral("persistent-token"));
        bool ready = false;
        const auto done = [&](bool ok, const QString&) { ready = ok; };
        account->login(login, QStringLiteral("Persistent"), done, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        auto* oldBackend = account->backend();
        QVERIFY(oldBackend);
        QPointer<DraftService> drafts(&account->drafts());
        QPointer<PendingPostService> outbox(&account->outbox());
        QPointer<ConversationsManager> sidebar(&account->conversations());
        QPointer<FollowingModel> following(&account->following());
        QPointer<PostRepository> repository(&account->posts());
        QTRY_VERIFY(oldBackend->accountCatalogReady());
        QPointer<BackendTeam> cachedTeam(storage->getTeamById(teamId));
        QPointer<BackendChannel> cachedChannel(storage->getChannelById(channelId));
        QPointer<BackendUser> cachedUser(storage->loginUser);
        QVERIFY(cachedTeam && cachedChannel && cachedUser);
        server.cachedPost = QJsonObject{
            {QStringLiteral("id"), QStringLiteral("cached-post")},
            {QStringLiteral("channel_id"), channelId},
            {QStringLiteral("user_id"), cachedUser->id},
            {QStringLiteral("message"), QStringLiteral("Cached")},
            {QStringLiteral("create_at"), 1000},
            {QStringLiteral("update_at"), 1000}
        };
        auto* post = cachedChannel->addPost(server.cachedPost);
        QVERIFY(post);
        auto* view = manager.viewSession(manager.activeViewId());
        QVERIFY(view);
        ViewNavigationSession::Location destination;
        destination.accountId = account->id();
        destination.channelId = channelId;
        QVERIFY(view->openTab(destination) >= 0);
        auto page = std::make_unique<ChatArea>(account, *cachedChannel, teamId, true);
        QPointer<OutboxPostSource> presentationSource(page->findChild<OutboxPostSource*>());
        QVERIFY(presentationSource);
        QPointer<ChannelPostSource> persistentSource(page->findChild<ChannelPostSource*>());
        QVERIFY(persistentSource);
        QCOMPARE(persistentSource->postAt(0), post);
        following->markPostUnread(channelId, QStringLiteral("cached-post"), post->id, 1000);
        QVERIFY(following->findEntry(channelId, QStringLiteral("cached-post")));
        SidebarTeamState localSidebar;
        SidebarCategory category;
        category.id = QStringLiteral("cached-category");
        category.teamId = teamId;
        category.channelIds = QStringList{channelId};
        localSidebar.categories.insert(category.id, category);
        localSidebar.order.append(category.id);
        sidebar->applyLocalTeamState(teamId, localSidebar);
        // Retire before the queued send starts. A replacement session must
        // not recover the same record as a draft or auto-resend it.
        const QString pendingId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QJsonObject priorityMetadata{
            {QStringLiteral("priority"), QJsonObject{
                {QStringLiteral("priority"), QStringLiteral("urgent")}}}};
        QCOMPARE(outbox->enqueueMessage(*cachedChannel, QStringLiteral("Unsent"), {}, {},
                                       post->id, pendingId, priorityMetadata), pendingId);
        QCOMPARE(outbox->pendingPost(pendingId)->metadata, priorityMetadata);
        QVERIFY(outbox->pendingPost(pendingId)->wireMessage.endsWith(QStringLiteral("Unsent")));
        QVERIFY(outbox->pendingPost(pendingId)->wireMessage != QStringLiteral("Unsent"));
        const auto* pendingSnapshot = outbox->snapshot(pendingId);
        QVERIFY(pendingSnapshot);
        QCOMPARE(pendingSnapshot->priority, QStringLiteral("urgent"));
        QVERIFY(manager.disconnectAccount(account->id()));
        manager.finishSessionRetirement(account, oldBackend);
        QVERIFY(persistentSource);
        QVERIFY(presentationSource);
        QVERIFY(!page->session());
        QCOMPARE(presentationSource->parent(), static_cast<QObject*>(page.get()));
        QCOMPARE(presentationSource->authoritativeSource(), static_cast<AbstractPostSource*>(persistentSource.data()));
        QCOMPARE(&account->conversations(), sidebar.data());
        QCOMPARE(&account->outbox(), outbox.data());
        QCOMPARE(outbox->snapshot(pendingId), pendingSnapshot);
        QCOMPARE(outbox->pendingPost(pendingId)->state, PendingPostState::Failed);
        QCOMPARE(outbox->pendingPost(pendingId)->metadata, priorityMetadata);
        DraftEntry offlineDraft;
        const QStringList offlineAttachments{QStringLiteral("/tmp/offline-attachment.png")};
        drafts->updateDraft(channelId, {}, QStringLiteral("Edited while offline"), {}, offlineAttachments);
        QVERIFY(drafts->findDraft(channelId, {}, offlineDraft));
        QCOMPARE(offlineDraft.message, QStringLiteral("Edited while offline"));
        QCOMPARE(offlineDraft.attachmentPaths, offlineAttachments);
        const QJsonObject remoteDraft{{"channel_id", channelId},
            {"message", "Remote text"}, {"update_at", QDateTime::currentMSecsSinceEpoch() + 10000}};
        drafts->applyRemoteDraftEvent(QJsonObject{{"draft", remoteDraft}}, false);
        drafts->applyRemoteDraftEvent(QJsonObject{{"draft", remoteDraft}}, true);
        QVERIFY(drafts->findDraft(channelId, {}, offlineDraft));
        QCOMPARE(offlineDraft.message, QStringLiteral("Edited while offline"));
        QCOMPARE(offlineDraft.attachmentPaths, offlineAttachments);
        QVERIFY(sidebar->teamState(teamId));
        QCOMPARE(sidebar->teamState(teamId)->order, localSidebar.order);
        QVERIFY(!account->backend());
        QCOMPARE(persistentSource->postAt(0), post);
        QCOMPARE(&account->following(), following.data());
        QVERIFY(following->findEntry(channelId, QStringLiteral("cached-post")));

        // The old object may await DeferredDelete but is already inert and
        // detached from the account. A replacement can start immediately.
        const QPointer<Backend> retiring(oldBackend);
        QVERIFY(retiring);
        QVERIFY(retiring->networkSession().retired());
        QVERIFY(!retiring->parent());
        QVERIFY(account->findChildren<Backend*>(QString(), Qt::FindDirectChildrenOnly).isEmpty());
        // A successful HTTP login for a different user must not touch the cache.
        server.id = QByteArrayLiteral("wrong-user");
        bool rejected = false;
        account->login(login, {}, [&](bool ok, const QString&) { rejected = !ok; },
                       Account::TokenPersistence::AlreadyStored);
        QVERIFY(!account->backend());
        QCOMPARE(account->findChildren<Backend*>(QString(), Qt::FindDirectChildrenOnly).size(), 1);
        // Destroy the retired object while the replacement still owns its
        // pending request. No destructor may reset shared account state.
        storage->localPostDeleteTracker.noteRequest(QUrl(QStringLiteral("https://example.test/api/v4/posts/new-delete")));
        retiring->reset();
        QCOMPARE(storage->loginUser, cachedUser.data());
        QCoreApplication::sendPostedEvents(retiring.data(), QEvent::DeferredDelete);
        QVERIFY(retiring.isNull());
        QVERIFY(storage->localPostDeleteTracker.take(QStringLiteral("new-delete")));
        QVERIFY(account->loginInProgress());
        QTRY_VERIFY(rejected);
        QCOMPARE(storage->loginUser, cachedUser.data());
        QVERIFY(!storage->getUserById(QStringLiteral("wrong-user")));
        QCOMPARE(account->storage(), storage);
        QVERIFY(cachedChannel && cachedTeam);

        server.id = QByteArrayLiteral("persistent-user");
        team.insert(QStringLiteral("display_name"), QStringLiteral("After"));
        channel.insert(QStringLiteral("display_name"), QStringLiteral("After"));
        server.ownTeams = QJsonArray{team};
        server.ownChannels = QJsonArray{channel};
        QSignalSpy channelUpdated(cachedChannel.data(), &BackendChannel::onUpdated);
        ready = false;
        account->login(login, QStringLiteral("Persistent"), done, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        QTRY_VERIFY(account->backend()->accountCatalogReady());
        QCOMPARE(account->storage(), storage);
        QCOMPARE(AvatarService::forAccount(*account), avatars.data());
        QCOMPARE(&account->posts(), repository.data());
        QCOMPARE(&account->following(), following.data());
        QCOMPARE(&account->outbox(), outbox.data());
        QCOMPARE(&account->drafts(), drafts.data());
        QVERIFY(drafts->findDraft(channelId, {}, offlineDraft));
        QCOMPARE(offlineDraft.message, QStringLiteral("Edited while offline"));
        QCOMPARE(offlineDraft.attachmentPaths, offlineAttachments);
        drafts->removeDraft(channelId, {});
        QCOMPARE(outbox->snapshot(pendingId), pendingSnapshot);
        QCOMPARE(outbox->pendingPost(pendingId)->attemptCount, 0);
        QVERIFY(server.postCreates.isEmpty());
        QVERIFY(outbox->retry(pendingId));
        QTRY_COMPARE(server.postCreates.size(), 1);
        QTRY_COMPARE(outbox->pendingPost(pendingId)->state, PendingPostState::Failed);
        const auto firstCreate = server.postCreates.first();
        QCOMPARE(firstCreate.value(QStringLiteral("metadata")).toObject(), priorityMetadata);
        QCOMPARE(firstCreate.value(QStringLiteral("pending_post_id")).toString(), pendingId);
        QVERIFY(outbox->retry(pendingId));
        QTRY_COMPARE(server.postCreates.size(), 2);
        QTRY_COMPARE(outbox->pendingPost(pendingId)->state, PendingPostState::Failed);
        QCOMPARE(server.postCreates.last(), firstCreate);
        QVERIFY(outbox->cancel(pendingId));
        QCOMPARE(&account->posts(), repository.data());
        QCOMPARE(persistentSource->postAt(0), post);
        QCOMPARE(page->session(), account->backend());
        QCOMPARE(page->findChild<ChannelPostSource*>(), persistentSource.data());
        QCOMPARE(page->findChild<OutboxPostSource*>(), presentationSource.data());
        QCOMPARE(&account->backend()->getStorage(), storage);
        QCOMPARE(storage->loginUser, cachedUser.data());
        QCOMPARE(storage->getTeamById(teamId), cachedTeam.data());
        QCOMPARE(storage->getChannelById(channelId), cachedChannel.data());
        QVERIFY(cachedTeam && cachedChannel);
        QCOMPARE(cachedTeam->display_name, QStringLiteral("After"));
        QCOMPARE(cachedChannel->display_name, QStringLiteral("After"));
        QCOMPARE(cachedChannel->postIdToPost.value(QStringLiteral("cached-post")), post);
        QCOMPARE(post->author.data(), static_cast<const BackendUser*>(cachedUser.data()));
        QVERIFY(channelUpdated.count() > 0);
        QCOMPARE(storage->serverEndpoint(), server.origin());

        // The surviving timeline still exposes its cached body; a fresh
        // server tail updates that exact object.
        server.cachedPost.insert(QStringLiteral("message"), QStringLiteral("Edited offline"));
        server.cachedPost.insert(QStringLiteral("update_at"), 2000);
        server.cachedPost.insert(QStringLiteral("edit_at"), 2000);
        QSignalSpy edited(cachedChannel.data(), &BackendChannel::onPostEdited);
        QCOMPARE(persistentSource->postAt(0), post);
        QCOMPARE(post->message, QStringLiteral("Cached"));
        persistentSource->resyncAfterReconnect();
        QTRY_COMPARE(post->message, QStringLiteral("Edited offline"));
        QCOMPARE(persistentSource->postAt(0), post);
        QCOMPARE(edited.size(), 1);

        // The quiet single-post lookup path also has to notify every live
        // consumer of an existing body, without announcing a new row.
        server.cachedPost.insert(QStringLiteral("message"), QStringLiteral("Edited again"));
        server.cachedPost.insert(QStringLiteral("update_at"), 3000);
        server.cachedPost.insert(QStringLiteral("edit_at"), 3000);
        QSignalSpy newPosts(cachedChannel.data(), &BackendChannel::onNewPosts);
        account->posts().loadPost(post->id, {});
        QTRY_COMPARE(post->message, QStringLiteral("Edited again"));
        QCOMPARE(edited.size(), 2);
        QCOMPARE(newPosts.size(), 0);
        QCOMPARE(persistentSource->postAt(0), post);

        // Suspension keeps the real view and its source; destroying the
        // frontend releases both without touching canonical cached bodies.
        auto* replacement = account->backend();
        QVERIFY(manager.disconnectAccount(account->id()));
        manager.finishSessionRetirement(account, replacement);
        QVERIFY(persistentSource);
        QVERIFY(!page->session());
        page.reset();
        QVERIFY(persistentSource.isNull());
        QVERIFY(presentationSource.isNull());
        QCOMPARE(storage->getChannelById(channelId), cachedChannel.data());
        QCOMPARE(cachedChannel->postIdToPost.value(post->id), post);
    }

    void userPageCompletionIsIndependentAcrossTwoServers()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("paged-one"));
        FakeMattermostServer secondServer(QByteArrayLiteral("paged-two"));
        firstServer.holdSecondUserPage = true;
        secondServer.holdSecondUserPage = true;
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));

        Backend first;
        Backend second;
        bool firstReady = false;
        bool secondReady = false;
        first.login(credentials(firstServer, QStringLiteral("first-token")),
                    [&](const QString& token) { firstReady = !token.isEmpty(); });
        second.login(credentials(secondServer, QStringLiteral("second-token")),
                     [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        first.getStorage().totalUsersCount = 200;
        second.getStorage().totalUsersCount = 200;
        QSignalSpy firstDone(&first, &Backend::onAllUsers);
        QSignalSpy secondDone(&second, &Backend::onAllUsers);
        QVERIFY(firstDone.isValid());
        QVERIFY(secondDone.isValid());

        first.retrieveAllUsers();
        second.retrieveAllUsers();
        // Wait for both first-page callbacks to execute before allowing
        // either server's second page. The old static counter would report
        // completion after the two first pages, regardless of account.
        QTRY_VERIFY(first.getStorage().getUserById(
            QStringLiteral("paged-one-page-zero")) != nullptr);
        QTRY_VERIFY(second.getStorage().getUserById(
            QStringLiteral("paged-two-page-zero")) != nullptr);
        QTRY_COMPARE(firstServer.heldSecondPages.size(), 1);
        QTRY_COMPARE(secondServer.heldSecondPages.size(), 1);
        QCOMPARE(firstDone.count(), 0);
        QCOMPARE(secondDone.count(), 0);

        firstServer.releaseSecondUserPages();
        secondServer.releaseSecondUserPages();
        QTRY_COMPARE(firstDone.count(), 1);
        QTRY_COMPARE(secondDone.count(), 1);
        QVERIFY(first.getStorage().getUserById(
            QStringLiteral("paged-one-page-one")) != nullptr);
        QVERIFY(second.getStorage().getUserById(
            QStringLiteral("paged-two-page-one")) != nullptr);
        QVERIFY(!first.getStorage().getUserById(
            QStringLiteral("paged-two-page-one")));
        QVERIFY(!second.getStorage().getUserById(
            QStringLiteral("paged-one-page-one")));
    }

    void avatarsUseAccountDiskCacheWithoutCrossSessionReuse()
    {
        FakeMattermostServer server(QByteArrayLiteral("avatar-cache"));
        server.separateIdentitiesByToken = true;
        // Avoid a stale disk entry if a previous test run reused this port.
        server.avatarCacheUserId = QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8();
        server.redAvatar = makeAvatarTestData(Qt::red, 24).bytes();
        server.blueAvatar = makeAvatarTestData(Qt::blue, 24).bytes();
        QVERIFY(server.listen(QHostAddress::LocalHost));

        AccountManager sessions;
        auto* firstAccount = sessions.createAccount();
        auto* secondAccount = sessions.createAccount();
        bool firstReady = false, secondReady = false;
        firstAccount->login(credentials(server, QStringLiteral("token-one")), QStringLiteral("First"),
                            [&](bool ok, const QString&) { firstReady = ok; },
                            Account::TokenPersistence::AlreadyStored);
        secondAccount->login(credentials(server, QStringLiteral("token-two")), QStringLiteral("Second"),
                             [&](bool ok, const QString&) { secondReady = ok; },
                             Account::TokenPersistence::AlreadyStored);
        QVERIFY(AvatarService::forAccount(*firstAccount) && AvatarService::forAccount(*secondAccount));
        QPointer<AvatarService> firstInitialService(AvatarService::forAccount(*firstAccount));
        QPointer<AvatarService> secondInitialService(AvatarService::forAccount(*secondAccount));
        QVERIFY(!firstAccount->backend() && !secondAccount->backend());
        QTRY_VERIFY(firstReady && secondReady);
        auto* first = firstAccount->backend();
        auto* second = secondAccount->backend();
        QVERIFY(first && second);
        QVERIFY(activateSimultaneousProfile(
            sessions, QStringList({firstAccount->id(), secondAccount->id()})));
        QCOMPARE(first->parent(), static_cast<QObject*>(firstAccount));
        QCOMPARE(second->parent(), static_cast<QObject*>(secondAccount));
        QVERIFY(AvatarService::forAccount(*firstAccount) && AvatarService::forAccount(*secondAccount));
        QVERIFY(AvatarService::forAccount(*firstAccount) != AvatarService::forAccount(*secondAccount));
        QCOMPARE(AvatarService::forAccount(*firstAccount), firstInitialService.data());
        QCOMPARE(AvatarService::forAccount(*secondAccount), secondInitialService.data());
        QVERIFY(!AvatarService::forAccount(*firstAccount)->parent());
        QVERIFY(!AvatarService::forAccount(*secondAccount)->parent());
        const QJsonObject profile {
            {QStringLiteral("id"), QString::fromUtf8(server.avatarCacheUserId)},
            {QStringLiteral("username"), QStringLiteral("avatar-cache-user")},
            {QStringLiteral("last_picture_update"), 1},
        };
        auto* firstUser = first->getStorage().addUser(profile);
        auto* secondUser = second->getStorage().addUser(profile);
        QVERIFY(firstUser && secondUser);
        auto& firstAvatars = *AvatarService::forAccount(*firstAccount);
        auto& secondAvatars = *AvatarService::forAccount(*secondAccount);
        QSignalSpy firstChanged(firstUser, &BackendUser::onAvatarChanged);
        QSignalSpy secondChanged(secondUser, &BackendUser::onAvatarChanged);
        // Same remote ID, but this user belongs to the other Storage.
        firstAvatars.ensureAvatar(*secondUser);
        firstAvatars.ensureAvatar(*firstUser);
        secondAvatars.ensureAvatar(*secondUser);
        QTRY_COMPARE(firstChanged.count(), 1);
        QTRY_COMPARE(secondChanged.count(), 1);
        QCOMPARE(server.avatarCacheRequests, 2);
        QCOMPARE(server.avatarCacheCookies.size(), 2);
        QVERIFY(server.avatarCacheCookies.at(0) != server.avatarCacheCookies.at(1));
        const auto firstDigest = firstUser->avatar.contentDigest();
        const auto secondDigest = secondUser->avatar.contentDigest();
        QVERIFY(firstDigest != secondDigest);
        QCOMPARE(avatarPixmap(firstUser->avatar).toImage().pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(avatarPixmap(secondUser->avatar).toImage().pixelColor(0, 0), QColor(Qt::blue));

        // Real cache eviction must leave the content identity and decoded
        // image usable. An explicit demand after both caches miss reads the
        // account disk cache, never another account's response or the network.
        QCOMPARE(firstAvatars.residentEncodedBytes(), qint64(server.redAvatar.size()));
        QCOMPARE(secondAvatars.residentEncodedBytes(), qint64(server.blueAvatar.size()));
        firstAvatars.setEncodedByteBudget(0);
        QCOMPARE(firstAvatars.residentEncodedBytes(), qint64(0));
        QVERIFY(!firstUser->avatar.hasEncodedBytes());
        QVERIFY(secondUser->avatar.hasEncodedBytes());
        QCOMPARE(firstUser->avatar.contentDigest(), firstDigest);
        firstAvatars.ensureAvatar(*firstUser);
        QCOMPARE(firstChanged.count(), 1);
        secondAvatars.setEncodedByteBudget(0);
        QVERIFY(!secondUser->avatar.hasEncodedBytes());
        QPixmapCache::clear();
        firstAvatars.setEncodedByteBudget(AvatarService::DefaultEncodedByteBudget);
        secondAvatars.setEncodedByteBudget(AvatarService::DefaultEncodedByteBudget);
        firstAvatars.ensureAvatar(*firstUser);
        secondAvatars.ensureAvatar(*secondUser);
        QTRY_COMPARE(firstChanged.count(), 2);
        QTRY_COMPARE(secondChanged.count(), 2);
        QCOMPARE(firstUser->avatar.contentDigest(), firstDigest);
        QCOMPARE(secondUser->avatar.contentDigest(), secondDigest);
        QCOMPARE(firstUser->avatar_picture_update, uint64_t(1));
        QCOMPARE(secondUser->avatar_picture_update, uint64_t(1));
        QCOMPARE(server.avatarCacheRequests, 2);

        QPointer<AvatarService> firstService(AvatarService::forAccount(*firstAccount));
        QPointer<AvatarService> secondService(AvatarService::forAccount(*secondAccount));
        firstAccount->storage()->knownUsers.append(QStringLiteral("known-user"));
        firstAccount->storage()->knownActiveUsers.insert(QStringLiteral("known-user"));
        firstAccount->storage()->knownDeletedUsers.insert(QStringLiteral("deleted-user"));
        firstAccount->storage()->knownActiveUsersCount = 1;
        QVERIFY(sessions.requestLogout(*first, true));
        QVERIFY(firstService); // Still alive until the presentation acknowledges.
        sessions.finishSessionRetirement(firstAccount, first);
        QVERIFY(firstService);
        QCOMPARE(AvatarService::forAccount(*firstAccount), firstService.data());
        QCOMPARE(AvatarService::forAccount(*secondAccount), secondService.data());
        QVERIFY(secondService);
        QTRY_VERIFY(!firstAccount->backend());
        QVERIFY(firstAccount->storage());
        QVERIFY(!firstAccount->storage()->loginUser);
        QVERIFY(firstAccount->storage()->users.empty());
        QVERIFY(firstAccount->storage()->knownUsers.isEmpty());
        QVERIFY(firstAccount->storage()->knownActiveUsers.isEmpty());
        QVERIFY(firstAccount->storage()->knownDeletedUsers.isEmpty());
        QCOMPARE(firstAccount->storage()->knownActiveUsersCount, uint32_t(0));
    }

    void twoUsersOnSameServerHaveSeparateBackendIdentities()
    {
        FakeMattermostServer server(QByteArrayLiteral("shared-server"));
        server.separateIdentitiesByToken = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        AccountManager sessions;
        auto* firstAccount = sessions.createAccount();
        auto* secondAccount = sessions.createAccount();
        bool firstReady = false, secondReady = false;
        firstAccount->login(credentials(server, QStringLiteral("token-one")), QStringLiteral("First"),
                            [&](bool ok, const QString&) { firstReady = ok; },
                            Account::TokenPersistence::AlreadyStored);
        secondAccount->login(credentials(server, QStringLiteral("token-two")), QStringLiteral("Second"),
                             [&](bool ok, const QString&) { secondReady = ok; },
                             Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(firstReady && secondReady);
        auto* first = firstAccount->backend();
        auto* second = secondAccount->backend();
        QVERIFY(first && second);
        QVERIFY(activateSimultaneousProfile(
            sessions, QStringList({firstAccount->id(), secondAccount->id()})));
        QCOMPARE(sessions.registeredBackends().size(), 2);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("shared-server-one")),
                 first);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("shared-server-two")),
                 second);

        QVERIFY(sessions.selectAccount(secondAccount->id()));
        QCOMPARE(sessions.activeBackend(), second);
        QVERIFY(sessions.selectAccount(firstAccount->id()));
        QCOMPARE(sessions.activeBackend(), first);

        // The first account's logout must not drop the second account's
        // authentication, HTTP connection state or registration.
        QPointer<Backend> firstGuard = first;
        QVERIFY(sessions.requestLogout(*first, true));
        sessions.finishSessionRetirement(firstAccount, first);
        QTRY_VERIFY(!firstAccount->backend());
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QVERIFY(sessions.activeBackend() == nullptr);
        QVERIFY(second->loggedIn());
        QVERIFY(!sessions.findAccount(server.origin(),
                                     QStringLiteral("shared-server-one")));
        const auto secondPreferenceRequests = [&server] {
            int count = 0;
            for (const QByteArray& cookie : server.preferenceCookies) {
                if (cookie.contains("MMAUTHTOKEN=token-two"))
                    ++count;
            }
            return count;
        };
        QTRY_COMPARE(secondPreferenceRequests(), 1);
        QTRY_VERIFY(second->preferences().loaded());
        second->retrieveUserPreferences();
        QTRY_COMPARE(secondPreferenceRequests(), 2);
        // The per-request cookie lists must include both independent tokens,
        // not a single shared last-login token.
        bool sawOne = false;
        bool sawTwo = false;
        for (const QByteArray& cookie : server.preferenceCookies) {
            const bool one = cookie.contains("MMAUTHTOKEN=token-one");
            const bool two = cookie.contains("MMAUTHTOKEN=token-two");
            QVERIFY(one != two);
            sawOne = sawOne || one;
            sawTwo = sawTwo || two;
        }
        // QObject parentage releases only the ended connection.
        QTRY_VERIFY(firstGuard.isNull());
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QVERIFY(sessions.activeBackend() == nullptr);
        QCOMPARE(sessions.registeredBackends().first(), second);
        QVERIFY(second->loggedIn());
        QVERIFY(sawOne && sawTwo);
    }

    void accountFacadeClassifiesTemporaryLoginFailure()
    {
        FakeMattermostServer server(QByteArrayLiteral("migration-user"));
        server.transientIdentityResponses = 1;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* item = manager.createAccount();
        const QPointer<Account> guard(item);
        const QString id = item->id();
        bool completed = false;
        bool accepted = true;
        item->login(credentials(server, QStringLiteral("legacy-token")), {},
                    [&](bool ok, const QString&) { accepted = ok; completed = true; },
                    Account::TokenPersistence::Required);
        QTRY_VERIFY(completed);
        QVERIFY(!accepted);
        QCOMPARE(item->state(), AccountConnectionState::Unavailable);
        QVERIFY(!item->record());
        QVERIFY(manager.empty());
        manager.discardUnconfiguredAccount(item);
        QVERIFY(!manager.account(id));
        QTRY_VERIFY(guard.isNull());
    }

    void configuredAccountSurvivesFailureAndRestartsWithoutSecrets()
    {
        FakeMattermostServer server("user-a");
        server.transientIdentityStatus = "400 Bad Request";
        server.transientIdentityResponses = 1;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const auto key = QStringLiteral("workspaces/layout");
        auto* options = MLOptions::instance();
        const BackendLoginData input{server.origin(), QStringLiteral("login-a"),
                                     QStringLiteral("password-a"), {}};
        QString id, view;
        {
            AccountManager manager;
            manager.beginNewServerLogin(input, QStringLiteral("Server A"));
            QCOMPARE(manager.allAccounts().size(), 1);
            auto* owner = manager.allAccounts().first();
            id = owner->id();
            view = manager.activeViewId();
            QCOMPARE(server.identityRequests, 0);
            QVERIFY(owner->loginInProgress());
            QVERIFY(!owner->backend());
            QVERIFY(!manager.removeAccount(id));
            const auto json = options->value<QByteArray>(key);
            QVERIFY(!json.contains(input.password.toUtf8()));
            const auto saved = WorkspaceLayout::fromJson(json);
            QVERIFY(saved && saved->account(id));
            QVERIFY(!saved->account(id)->hasConnectionIdentity());
            QCOMPARE(saved->account(id)->serverBaseUrl, input.domain);
            QTRY_COMPARE(owner->state(), AccountConnectionState::Unavailable);
            QCOMPARE(server.identityRequests, 1);
            QVERIFY(!owner->storage()->loginUser);
            QVERIFY(manager.registeredBackends().isEmpty());
            auto index = manager.workspaceTreeModel()->index(0, 0);
            QCOMPARE(index.data(WorkspaceTreeModel::AccountIdRole).toString(), id);
            QCOMPARE(index.data(WorkspaceTreeModel::StatusRole).toString(), owner->lastLoginFailure().summary);
            QVERIFY(index.data(Qt::ToolTipRole).toString().contains(QStringLiteral("HTTP 400")));
            QCOMPARE(options->value<QByteArray>(key), json);
        }

        AccountManager restored;
        QVERIFY(restored.loadFromOptions());
        restored.restoreActiveProfile();
        auto* item = restored.beginAccountEdit(id);
        QVERIFY(item);
        QCOMPARE(item->state(), AccountConnectionState::AuthenticationRequired);
        QCOMPARE(restored.activeViewId(), view);
        QCOMPARE(item->record()->loginName, input.username);
        const BackendLoginData retry{input.domain, input.username, {}, QStringLiteral("token-a")};
        item->login(retry, {});
        QTRY_VERIFY(item->backend());
        QCOMPARE(server.identityRequests, 2);
        QCOMPARE(restored.allAccounts().size(), 1);
        QCOMPARE(restored.account(id), item);
        QCOMPARE(restored.activeViewId(), view);
        QCOMPARE(item->record()->name, QStringLiteral("Server A"));
        QCOMPARE(item->record()->serverUserId, QStringLiteral("user-a"));
        QVERIFY(!restored.removeAccount(id));
        QVERIFY(!options->value<QByteArray>(key).contains(retry.token.toUtf8()));
    }

    void oldTokenIsPromotedOnlyAfterMatchingTheVerifiedUser()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString login = QStringLiteral("login");
        const QString token = QStringLiteral("test-session");
        const auto legacy = SessionTokenStore::legacyKeys(server.origin(), login);
        SessionTokenStore::write(this, legacy.first(), token);
        WorkspaceLayout layout;
        const auto id = layout.upsertAuthenticatedAccount(server.origin(), "user-b", login, "Server");
        layout.accounts.first().tokenGeneration = 0;
        {
            AccountManager mismatch;
            QVERIFY(mismatch.load(layout.toJson()));
            mismatch.restoreAccount(id);
            QTRY_COMPARE(server.identityRequests, 1);
            QTRY_VERIFY(!mismatch.account(id)->loginInProgress());
            QVERIFY(!mismatch.account(id)->backend());
            QCOMPARE(mismatch.account(id)->record()->tokenGeneration, 0u);
        }
        layout.accounts.first().serverUserId = QStringLiteral("user-a");
        {
            AccountManager manager;
            QVERIFY(manager.load(layout.toJson()));
            manager.restoreAccount(id);
            auto* item = manager.account(id);
            QTRY_VERIFY(item->backend());
            QTRY_VERIFY(item->record()->tokenGeneration == 1);
            QCOMPARE(item->backend()->networkSession().token(), token);
            QCOMPARE(server.identityRequests, 2);
            bool removed = false;
            SessionTokenStore::read(this, legacy, [&](SessionTokenStore::ReadStatus status, const QString&) {
                removed = status == SessionTokenStore::ReadStatus::NotFound;
            });
            QTRY_VERIFY(removed);
        }
        AccountManager restarted;
        QVERIFY(restarted.loadFromOptions());
        QVERIFY(restarted.account(id));
        QVERIFY(restarted.account(id)->record()->tokenGeneration == 1);
        restarted.restoreAccount(id);
        QTRY_VERIFY(restarted.account(id)->backend());
        QCOMPARE(server.identityRequests, 3);

        // A failed same-login attempt revokes the previous token even if
        // the wallet was locked during deletion or an old write finished late.
        auto* item = restarted.account(id);
        const auto key = SessionTokenStore::keysFor(*item->record()).first();
        QVERIFY(restarted.disconnectAccount(id));
        QTRY_VERIFY(!item->backend());
        server.transientIdentityStatus = "400 Bad Request";
        server.transientIdentityResponses = 1;
        item->login({server.origin(), login, {}, "invalid"}, {});
        QTRY_VERIFY(!item->loginInProgress());
        QVERIFY(!item->backend());
        QCOMPARE(server.identityRequests, 4);
        SessionTokenStore::write(this, key, token);
        AccountManager cold;
        QVERIFY(cold.loadFromOptions());
        cold.restoreAccount(id);
        QTRY_COMPARE(cold.account(id)->state(), AccountConnectionState::AuthenticationRequired);
        QCOMPARE(server.identityRequests, 4);
    }

    void failedEditReleasesOldIdentityAndKeepsNewConfiguration()
    {
        FakeMattermostServer original("user-a"), replacement("user-b");
        QVERIFY(original.listen(QHostAddress::LocalHost));
        QVERIFY(replacement.listen(QHostAddress::LocalHost));
        replacement.transientIdentityStatus = "400 Bad Request";
        replacement.transientIdentityResponses = 1;
        AccountManager manager;
        auto* owner = manager.createAccount();
        const auto id = owner->id();
        auto first = credentials(original, QStringLiteral("token-a"));
        first.username = QStringLiteral("login-a");
        owner->login(first, QStringLiteral("Server A"));
        QTRY_VERIFY(owner->backend());
        const auto originalKeys = SessionTokenStore::keysFor(*owner->record());
        const auto view = manager.activeViewId();
        ViewNavigationSession::Location location;
        location.accountId = id;
        location.channelId = QStringLiteral("channel-a");
        QVERIFY(manager.viewSession(view)->openTab(location) >= 0);
        QVERIFY(manager.disconnectAccount(id));
        QTRY_VERIFY(!owner->backend());
        QVERIFY(owner->storage()->loginUser); // Suspension retains data for normal reconnects.
        auto edited = credentials(replacement, QStringLiteral("token-b"));
        edited.username = QStringLiteral("login-b");
        owner->login(edited, {});
        QVERIFY(!owner->storage()->loginUser);
        QVERIFY(!owner->storage()->getUserById(QStringLiteral("user-a")));
        QTRY_VERIFY(!owner->loginInProgress());
        QVERIFY(!owner->backend());
        QCOMPARE(replacement.preferencesRequests, 0);
        bool removed = false;
        SessionTokenStore::read(this, originalKeys,
            [&](SessionTokenStore::ReadStatus status, const QString&) {
                removed = status == SessionTokenStore::ReadStatus::NotFound;
            });
        QTRY_VERIFY(removed);

        AccountManager restored;
        QVERIFY(restored.loadFromOptions());
        auto* saved = restored.account(id);
        QVERIFY(saved);
        QCOMPARE(restored.viewSession(view)->rowCount(), 0);
        QCOMPARE(saved->record()->serverBaseUrl, edited.domain);
        QCOMPARE(saved->record()->loginName, edited.username);
        QVERIFY(saved->record()->serverUserId.isEmpty());
        restored.restoreActiveProfile();
        restored.restoreAccount(id);
        QVERIFY(!saved->loginInProgress());
        QCOMPARE(original.identityRequests, 1);
        QCOMPARE(replacement.identityRequests, 1);
        saved->login(edited, {});
        QTRY_VERIFY(saved->backend());
        QCOMPARE(saved->record()->serverUserId, QStringLiteral("user-b"));
        QCOMPARE(restored.activeViewId(), view);
        const auto editedKeys = SessionTokenStore::keysFor(*saved->record());
        QVERIFY(restored.disconnectAccount(id));
        QTRY_VERIFY(!saved->backend());
        QVERIFY(restored.removeAccount(id));
        QVERIFY(restored.empty());
        removed = false;
        SessionTokenStore::read(this, editedKeys,
            [&](SessionTokenStore::ReadStatus status, const QString&) {
                removed = status == SessionTokenStore::ReadStatus::NotFound;
            });
        QTRY_VERIFY(removed);
    }

    void personalTokenCannotReplaceAnotherUsersSavedLogin()
    {
        FakeMattermostServer server("user-b");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto input = credentials(server, QStringLiteral("token-b"));
        input.username = QStringLiteral("login-a");
        WorkspaceLayout layout;
        const QString original = layout.upsertAuthenticatedAccount(server.origin(), QStringLiteral("user-a"),
                                                                   input.username, QStringLiteral("Server A"));
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* other = manager.createAccount();
        other->login(input, {});
        QTRY_VERIFY(!other->loginInProgress());
        QCOMPARE(manager.selectedAccountId(), original);
        QVERIFY(!other->backend() && !other->storage()->loginUser);
        QVERIFY(!other->lastLoginFailure().summary.isEmpty());
        QCOMPARE(server.preferencesRequests, 0);
        input.username = QStringLiteral("login-b");
        other->login(input, {});
        QTRY_VERIFY(other->backend());
        QCOMPARE(other->record()->serverUserId, QStringLiteral("user-b"));
    }

    void unverifiedAccountCanBeRemovedWithoutAnotherNetworkAttempt()
    {
        AccountManager manager;
        auto* item = manager.createAccount();
        const auto id = item->id();
        QVERIFY(item->saveConfiguration(QStringLiteral("https://a.invalid"), QStringLiteral("login-a"),
                                        QStringLiteral("Server A"), {}));
        QVERIFY(!item->loginInProgress());
        const auto viewId = manager.activeViewId();
        QVERIFY(manager.viewSession(viewId));
        QVERIFY(manager.removeAccount(id));
        QVERIFY(!manager.account(id));
        QVERIFY(manager.empty() && manager.selectedAccountId().isEmpty());
        QVERIFY(!manager.viewSession(viewId));
        QCOMPARE(manager.workspaceTreeModel()->rowCount(), 0);
        AccountManager restored;
        QVERIFY(restored.loadFromOptions());
        QVERIFY(restored.empty());
    }

    void removingAccountOnConfigurationPreventsSignIn()
    {
        FakeMattermostServer server("user-a");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* owner = manager.createAccount();
        const auto id = owner->id();
        connect(&manager, &AccountManager::layoutChanged, this, [&] {
            if (manager.account(id)) QVERIFY(manager.removeAccount(id));
        });
        bool rejected = false;
        auto input = credentials(server, QStringLiteral("token-a"));
        input.username = QStringLiteral("login-a");
        owner->login(input, {}, [&](bool ok, const QString&) { rejected = !ok; });
        QVERIFY(rejected);
        QVERIFY(!owner->findChild<Backend*>());
        QVERIFY(manager.empty());
        QCOMPARE(server.identityRequests, 0);
    }

    void accountFacadeRegistersBeforeLogin()
    {
        FakeMattermostServer server(QByteArrayLiteral("facade-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* item = manager.createAccount();
        const QString id = item->id();
        QCOMPARE(manager.account(id), item);
        QVERIFY(!item->backend());
        QVERIFY(!item->record());
        bool accepted = false;
        item->login(credentials(server, QStringLiteral("facade-token")), QStringLiteral("Facade"),
                    [&](bool ok, const QString&) { accepted = ok; });
        QTRY_VERIFY(accepted);
        QCOMPARE(manager.account(id), item);
        QVERIFY(item->record());
        QVERIFY(item->backend());
        QCOMPARE(item->backend()->parent(), static_cast<QObject*>(item));
    }

    void candidateAccountsOwnBackendsThroughQObjectParentage()
    {
        QPointer<Backend> firstGuard;
        QPointer<Backend> secondGuard;
        {
            FakeMattermostServer server(QByteArrayLiteral("pending-owner"));
            server.holdIdentity = true;
            QVERIFY(server.listen(QHostAddress::LocalHost));
            AccountManager manager;
            auto* ownerOne = manager.createAccount();
            auto* ownerTwo = manager.createAccount();
            ownerOne->login(credentials(server, QStringLiteral("one")), {});
            ownerTwo->login(credentials(server, QStringLiteral("two")), {});
            auto* first = ownerOne->findChild<Backend*>();
            auto* second = ownerTwo->findChild<Backend*>();
            QVERIFY(first && second);
            QVERIFY(!ownerOne->backend());
            QVERIFY(!ownerTwo->backend());
            firstGuard = first;
            secondGuard = second;
            QPointer<Account> firstOwner(qobject_cast<Account*>(first->parent()));
            QPointer<Account> secondOwner(qobject_cast<Account*>(second->parent()));
            QVERIFY(firstOwner && secondOwner && firstOwner != secondOwner);
            QCOMPARE(firstOwner->parent(), static_cast<QObject*>(&manager));
            QCOMPARE(secondOwner->parent(), static_cast<QObject*>(&manager));
            QCOMPARE(manager.findChildren<Backend*>().size(), 2);
            QSignalSpy destroyed(first, &QObject::destroyed);
            QVERIFY(destroyed.isValid());
            firstOwner->cancelLogin();
            QVERIFY(manager.removeAccount(firstOwner->id()));
            // Drain only this candidate's deferred deletion, not unrelated
            // WebSocket reconnect events left over from earlier test cases.
            // The API contract is QObject ownership, not a retrying timer.
            QCoreApplication::sendPostedEvents(first, QEvent::DeferredDelete);
            QVERIFY(firstGuard.isNull());
            QCOMPARE(destroyed.count(), 1);
            QTRY_VERIFY(firstOwner.isNull());
            QVERIFY(secondOwner);
            QVERIFY(secondGuard);
            QCOMPARE(manager.findChildren<Backend*>().size(), 1);
        }
        QVERIFY(secondGuard.isNull());
    }

    void perViewNavigationStateSurvivesProfileSelection()
    {
        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("a"), QStringLiteral("First")},
            {QStringLiteral("b"), QStringLiteral("Second")}
        };
        layout.profiles = {
            {QStringLiteral("profile-a"), QStringLiteral("A"), {QStringLiteral("a")}},
            {QStringLiteral("profile-b"), QStringLiteral("B"), {QStringLiteral("b")}}
        };
        layout.views = {
            {QStringLiteral("view-a"), QStringLiteral("profile-a"),
             QStringLiteral("A"), {QStringLiteral("a")}},
            {QStringLiteral("view-b"), QStringLiteral("profile-b"),
             QStringLiteral("B"), {QStringLiteral("b")}}
        };
        layout.activeViewId = QStringLiteral("view-a");
        QVERIFY(layout.validate());

        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* first = manager.viewSession(QStringLiteral("view-a"));
        auto* second = manager.viewSession(QStringLiteral("view-b"));
        QVERIFY(first);
        QVERIFY(second);
        QVERIFY(first != second);
        QCOMPARE(manager.activeViewTabs(), static_cast<QAbstractItemModel*>(first));

        ViewNavigationSession::Location location;
        location.accountId = QStringLiteral("a");
        location.channelId = QStringLiteral("channel");
        QCOMPARE(first->openTab(location, QStringLiteral("Pinned"), true), 0);
        QSignalSpy firstReset(first, &QAbstractItemModel::modelReset);
        QSignalSpy selected(&manager, &AccountManager::activeViewSessionChanged);

        QVERIFY(manager.activateView(QStringLiteral("view-b")));
        QCOMPARE(manager.activeViewTabs(), static_cast<QAbstractItemModel*>(second));
        QCOMPARE(selected.count(), 1);
        QCOMPARE(second->rowCount(), 0);
        location.accountId = QStringLiteral("b");
        QCOMPARE(second->openTab(location), 0);
        QCOMPARE(second->data(second->index(0, 0),
                              ViewNavigationSession::AccountIdRole).toString(),
                 QStringLiteral("b"));
        QVERIFY(manager.activateView(QStringLiteral("view-a")));
        QCOMPARE(manager.viewSession(QStringLiteral("view-a")), first);
        QCOMPARE(first->rowCount(), 1);
        QCOMPARE(first->data(first->index(0, 0),
                             ViewNavigationSession::PinnedRole).toBool(), true);
        QCOMPARE(firstReset.count(), 0);
        QCOMPARE(selected.count(), 2);
    }

    void profileTransitionsKeepSharedAccountAndWaitForWidgetsTeardown()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("profile-a"));
        FakeMattermostServer sharedServer(QByteArrayLiteral("profile-shared"));
        FakeMattermostServer thirdServer(QByteArrayLiteral("profile-c"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(sharedServer.listen(QHostAddress::LocalHost));
        QVERIFY(thirdServer.listen(QHostAddress::LocalHost));

        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("a"), QStringLiteral("First"),
             firstServer.origin(), QStringLiteral("profile-a"),
             QStringLiteral("first-token")},
            {QStringLiteral("shared"), QStringLiteral("Shared"),
             sharedServer.origin(), QStringLiteral("profile-shared"),
             QStringLiteral("shared-token")},
            {QStringLiteral("c"), QStringLiteral("Third"),
             thirdServer.origin(), QStringLiteral("profile-c"),
             QStringLiteral("third-token")}
        };
        layout.profiles = {
            {QStringLiteral("office"), QStringLiteral("Office"),
             {QStringLiteral("a"), QStringLiteral("shared")}},
            {QStringLiteral("away"), QStringLiteral("Away"),
             {QStringLiteral("shared"), QStringLiteral("c")}}
        };
        layout.views = {
            {QStringLiteral("office-all"), QStringLiteral("office"),
             QStringLiteral("Office all"),
             {QStringLiteral("a"), QStringLiteral("shared")}},
            {QStringLiteral("office-shared"), QStringLiteral("office"),
             QStringLiteral("Shared only"), {QStringLiteral("shared")}},
            {QStringLiteral("away-all"), QStringLiteral("away"),
             QStringLiteral("Away"), {QStringLiteral("shared"), QStringLiteral("c")}}
        };
        layout.activeViewId = QStringLiteral("office-all");
        QVERIFY(layout.validate());

        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        Account* firstAccount = manager.account(QStringLiteral("a"));
        Account* sharedAccount = manager.account(QStringLiteral("shared"));
        Account* thirdAccount = manager.account(QStringLiteral("c"));
        QVERIFY(firstAccount && sharedAccount && thirdAccount);
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("a"));

        bool firstReady = false, sharedReady = false;
        firstAccount->login(credentials(firstServer, QStringLiteral("first-token")),
                            firstAccount->record()->name,
                            [&](bool ok, const QString&) { firstReady = ok; },
                            Account::TokenPersistence::AlreadyStored);
        sharedAccount->login(credentials(sharedServer, QStringLiteral("shared-token")),
                             sharedAccount->record()->name,
                             [&](bool ok, const QString&) { sharedReady = ok; },
                             Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(firstReady && sharedReady);
        auto* first = firstAccount->backend();
        auto* shared = sharedAccount->backend();
        QVERIFY(first && shared);

        QSignalSpy activeViewChanges(&manager, &AccountManager::activeViewChanged);
        QSignalSpy modelResets(manager.workspaceTreeModel(),
                              &QAbstractItemModel::modelReset);
        QObject presentation;
        QVERIFY(manager.registerRetirementParticipant(presentation));
        QVector<QPair<Account*, Backend*>> suspensionRequests;
        connect(&manager, &AccountManager::sessionRetirementRequested, this,
                [&](Account* account, Backend* backend) {
            suspensionRequests.append({account, backend});
        });

        // Another view of the same profile changes presentation selection,
        // not account connections. Its hidden first account stays online.
        QVERIFY(manager.activateView(QStringLiteral("office-shared")));
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("shared"));
        QCOMPARE(manager.activeBackend(), shared);
        QCOMPARE(manager.registeredBackends().size(), 2);
        QVERIFY(first->loggedIn());
        QVERIFY(suspensionRequests.isEmpty());
        QCOMPARE(modelResets.count(), 0);
        QVERIFY(manager.activateView(QStringLiteral("office-shared")));
        QCOMPARE(activeViewChanges.count(), 1);

        // The other exclusive profile shares an account. Preserve it and
        // suspend First, but do not start Third until the Widgets are gone.
        QVERIFY(manager.activateView(QStringLiteral("away-all")));
        QCOMPARE(activeViewChanges.count(), 2);
        QCOMPARE(suspensionRequests.size(), 1);
        QCOMPARE(suspensionRequests.first().first, firstAccount);
        QCOMPARE(suspensionRequests.first().second, first);
        QCOMPARE(firstAccount->backend(), first);
        QVERIFY(!first->loggedIn()); // Transports stopped, Storage still owned.
        QCOMPARE(firstServer.logoutRequests, 0); // Suspension is not logout.
        QVERIFY(!thirdAccount->loginInProgress());
        QCOMPARE(sharedAccount->backend(), shared);
        QVERIFY(shared->loggedIn());
        QCOMPARE(manager.activeBackend(), shared);

        // A rapid user change before QWidget teardown must supersede the
        // previous desired profile. Never restore Third behind the user.
        QVERIFY(manager.activateView(QStringLiteral("office-all")));
        QCOMPARE(suspensionRequests.size(), 1);
        QCOMPARE(firstAccount->backend(), first);
        QVERIFY(!thirdAccount->loginInProgress());
        manager.finishSessionRetirement(firstAccount, first);
        QVERIFY(!firstAccount->backend());
        QVERIFY(firstAccount->loginInProgress());
        // The replacement exists before the old object's DeferredDelete.
        QCOMPARE(firstAccount->findChildren<Backend*>(QString(), Qt::FindDirectChildrenOnly).size(), 1);
        QVERIFY(firstAccount->findChild<Backend*>() != first);
        QVERIFY(first->networkSession().retired());
        QVERIFY(!first->parent());
        QVERIFY(!thirdAccount->loginInProgress());
        QCOMPARE(sharedAccount->backend(), shared);
        QCOMPARE(modelResets.count(), 0);

        // The reverse switch cancels the pending First restore and starts
        // Third. The one shared authenticated session never changed pointer.
        QVERIFY(manager.activateView(QStringLiteral("away-all")));
        QVERIFY(!firstAccount->loginInProgress());
        QVERIFY(thirdAccount->loginInProgress());
        QCOMPARE(firstServer.logoutRequests, 0);
        QCOMPARE(sharedServer.logoutRequests, 0);
        QCOMPARE(sharedAccount->backend(), shared);
        QVERIFY(shared->loggedIn());
        QCOMPARE(suspensionRequests.size(), 1);
        QCOMPARE(manager.registeredBackends().size(), 1);

        QVERIFY(!manager.activateView(QStringLiteral("no-such-view")));
        QCOMPARE(manager.activeViewId(), QStringLiteral("away-all"));
        QCOMPARE(modelResets.count(), 0);
    }

    void incomingProfileWaitsForEveryOutgoingBackend_data()
    {
        QTest::addColumn<bool>("withPresentation");
        QTest::newRow("presentation-acknowledgement") << true;
        QTest::newRow("autonomous-runtime") << false;
    }

    void incomingProfileWaitsForEveryOutgoingBackend()
    {
        QFETCH(bool, withPresentation);
        FakeMattermostServer firstServer(QByteArrayLiteral("stop-a"));
        FakeMattermostServer secondServer(QByteArrayLiteral("stop-b"));
        FakeMattermostServer newServer(QByteArrayLiteral("start-c"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));
        QVERIFY(newServer.listen(QHostAddress::LocalHost));

        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("a"), QStringLiteral("First"),
             firstServer.origin(), QStringLiteral("stop-a"),
             QStringLiteral("token-a")},
            {QStringLiteral("b"), QStringLiteral("Second"),
             secondServer.origin(), QStringLiteral("stop-b"),
             QStringLiteral("token-b")},
            {QStringLiteral("c"), QStringLiteral("New"),
             newServer.origin(), QStringLiteral("start-c"),
             QStringLiteral("token-c")}
        };
        layout.profiles = {
            {QStringLiteral("old"), QStringLiteral("Old"),
             {QStringLiteral("a"), QStringLiteral("b")}},
            {QStringLiteral("new"), QStringLiteral("New"),
             {QStringLiteral("c")}}
        };
        layout.views = {
            {QStringLiteral("old-view"), QStringLiteral("old"),
             QStringLiteral("Old view"),
             {QStringLiteral("a"), QStringLiteral("b")}},
            {QStringLiteral("new-view"), QStringLiteral("new"),
             QStringLiteral("New view"), {QStringLiteral("c")}}
        };
        layout.activeViewId = QStringLiteral("old-view");
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* firstAccount = manager.account(QStringLiteral("a"));
        auto* secondAccount = manager.account(QStringLiteral("b"));
        bool firstReady = false, secondReady = false;
        firstAccount->login(credentials(firstServer, QStringLiteral("token-a")), QStringLiteral("First"),
                            [&](bool ok, const QString&) { firstReady = ok; },
                            Account::TokenPersistence::AlreadyStored);
        secondAccount->login(credentials(secondServer, QStringLiteral("token-b")), QStringLiteral("Second"),
                             [&](bool ok, const QString&) { secondReady = ok; },
                             Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(firstReady && secondReady);
        auto* first = firstAccount->backend();
        auto* second = secondAccount->backend();
        QVERIFY(first && second);
        QObject presentation;
        if (withPresentation)
            QVERIFY(manager.registerRetirementParticipant(presentation));
        QVector<QPair<Account*, Backend*>> suspensions;
        connect(&manager, &AccountManager::sessionRetirementRequested, this,
                [&](Account* item, Backend* backend) {
            suspensions.append({item, backend});
        });

        QVERIFY(manager.activateView(QStringLiteral("new-view")));
        QCOMPARE(suspensions.size(), 2);
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("c"));
        QVERIFY(!first->loggedIn());
        QVERIFY(!second->loggedIn());
        QVERIFY(!manager.account(QStringLiteral("c"))->loginInProgress());
        // Even an explicit Connect button cannot start the new profile
        // before its old session teardown has finished.
        manager.restoreAccount(QStringLiteral("c"));
        manager.onNetworkChanged();
        QVERIFY(!manager.account(QStringLiteral("c"))->loginInProgress());
        QCOMPARE(firstServer.logoutRequests, 0);
        QCOMPARE(secondServer.logoutRequests, 0);

        if (withPresentation) {
            QCoreApplication::sendPostedEvents(&manager, QEvent::MetaCall);
            QVERIFY(!manager.account(QStringLiteral("c"))->loginInProgress());
            manager.finishSessionRetirement(suspensions.first().first,
                                             suspensions.first().second);
            QCOMPARE(suspensions.size(), 2);
            QVERIFY(!manager.account(QStringLiteral("c"))->loginInProgress());
            manager.finishSessionRetirement(suspensions.last().first,
                                             suspensions.last().second);
        } else {
            QCoreApplication::sendPostedEvents(&manager, QEvent::MetaCall);
        }
        QVERIFY(!manager.hasRetiringSessions());
        QVERIFY(manager.account(QStringLiteral("c"))->loginInProgress());
        QVERIFY(!manager.account(QStringLiteral("a"))->backend());
        QVERIFY(!manager.account(QStringLiteral("b"))->backend());
        QCOMPARE(firstServer.logoutRequests, 0);
        QCOMPARE(secondServer.logoutRequests, 0);

        // The still-pending new login can be cancelled without waiting for
        // wallet/network completion when the user returns to the old profile.
        QVERIFY(manager.activateView(QStringLiteral("old-view")));
        QVERIFY(!manager.account(QStringLiteral("c"))->loginInProgress());
        QVERIFY(manager.account(QStringLiteral("a"))->loginInProgress());
        QVERIFY(manager.account(QStringLiteral("b"))->loginInProgress());
    }

    void profileSwitchWaitsForAnAlreadyRequestedLogout_data()
    {
        QTest::addColumn<bool>("withPresentation");
        QTest::newRow("presentation-acknowledgement") << true;
        QTest::newRow("autonomous-runtime") << false;
    }

    void profileSwitchWaitsForAnAlreadyRequestedLogout()
    {
        QFETCH(bool, withPresentation);
        FakeMattermostServer oldServer(QByteArrayLiteral("logout-old"));
        FakeMattermostServer newServer(QByteArrayLiteral("logout-new"));
        QVERIFY(oldServer.listen(QHostAddress::LocalHost));
        QVERIFY(newServer.listen(QHostAddress::LocalHost));

        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("old"), QStringLiteral("Old"), oldServer.origin(),
             QStringLiteral("logout-old"), QStringLiteral("old-login")},
            {QStringLiteral("new"), QStringLiteral("New"), newServer.origin(),
             QStringLiteral("logout-new"), QStringLiteral("new-login")}
        };
        layout.profiles = {
            {QStringLiteral("old-profile"), QStringLiteral("Old"), {QStringLiteral("old")}},
            {QStringLiteral("new-profile"), QStringLiteral("New"), {QStringLiteral("new")}}
        };
        layout.views = {
            {QStringLiteral("old-view"), QStringLiteral("old-profile"), QStringLiteral("Old"),
             {QStringLiteral("old")}},
            {QStringLiteral("new-view"), QStringLiteral("new-profile"), QStringLiteral("New"),
             {QStringLiteral("new")}}
        };
        layout.activeViewId = QStringLiteral("old-view");
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* oldAccount = manager.account(QStringLiteral("old"));
        auto* newAccount = manager.account(QStringLiteral("new"));
        QVERIFY(oldAccount && newAccount);
        bool ready = false;
        auto login = credentials(oldServer, QStringLiteral("old-token"));
        login.username = QStringLiteral("old-login");
        oldAccount->login(login, oldAccount->record()->name,
                          [&](bool ok, const QString&) { ready = ok; },
                          Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        auto* backend = oldAccount->backend();
        QVERIFY(backend);
        QObject presentation;
        if (withPresentation)
            QVERIFY(manager.registerRetirementParticipant(presentation));
        QSignalSpy requests(&manager, &AccountManager::sessionRetirementRequested);
        QSignalSpy newState(newAccount, &Account::stateChanged);
        QVERIFY(manager.requestLogout(*backend));
        QVERIFY(manager.isRetiring(backend));
        QCOMPARE(requests.count(), 1);
        QVERIFY(!manager.requestLogout(*backend));
        QVERIFY(manager.activateView(QStringLiteral("new-view")));
        QCOMPARE(requests.count(), 1);
        QVERIFY(!newAccount->loginInProgress());
        manager.restoreAccount(newAccount->id());
        QCOMPARE(newState.count(), 0);
        QCOMPARE(oldServer.logoutRequests, 0);
        QCOMPARE(oldAccount->backend(), backend);
        QVERIFY(backend->getStorage().loginUser);

        if (withPresentation) {
            QCoreApplication::sendPostedEvents(&manager, QEvent::MetaCall);
            QCOMPARE(oldServer.logoutRequests, 0);
            manager.finishSessionRetirement(oldAccount, backend);
            manager.finishSessionRetirement(oldAccount, backend);
        }
        QTRY_VERIFY(!oldAccount->backend());
        QCOMPARE(oldServer.logoutRequests, 1);
        QVERIFY(!manager.hasRetiringSessions());
        QVERIFY(newState.count() > 0);
    }

    void activeProfileRestoresHiddenAccountsButNotOtherProfiles()
    {
        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("one"), QStringLiteral("One"),
             QStringLiteral("https://one.example.org"), QStringLiteral("user-one"),
             QStringLiteral("login-one")},
            {QStringLiteral("hidden"), QStringLiteral("Hidden"),
             QStringLiteral("https://hidden.example.org"), QStringLiteral("user-hidden"),
             QStringLiteral("login-hidden")},
            {QStringLiteral("other"), QStringLiteral("Other"),
             QStringLiteral("https://other.example.org"), QStringLiteral("user-other"),
             QStringLiteral("login-other")}
        };
        layout.profiles = {
            {QStringLiteral("first"), QStringLiteral("First"),
             {QStringLiteral("one"), QStringLiteral("hidden")}},
            {QStringLiteral("second"), QStringLiteral("Second"),
             {QStringLiteral("other")}}
        };
        layout.views = {
            {QStringLiteral("shown"), QStringLiteral("first"),
             QStringLiteral("Shown"), {QStringLiteral("one")}},
            {QStringLiteral("hidden-view"), QStringLiteral("first"),
             QStringLiteral("Hidden view"), {QStringLiteral("hidden")}},
            {QStringLiteral("other-view"), QStringLiteral("second"),
             QStringLiteral("Other view"), {QStringLiteral("other")}}
        };
        layout.activeViewId = QStringLiteral("shown");
        QVERIFY(layout.validate());
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));

        // "Connect" for an account outside the active profile must not
        // silently violate profile exclusivity.
        manager.restoreAccount(QStringLiteral("other"));
        QVERIFY(!manager.account(QStringLiteral("other"))->loginInProgress());

        manager.restoreActiveProfile();
        QVERIFY(manager.account(QStringLiteral("one"))->loginInProgress());
        QVERIFY(manager.account(QStringLiteral("hidden"))->loginInProgress());
        QVERIFY(!manager.account(QStringLiteral("other"))->loginInProgress());

        QVERIFY(manager.activateView(QStringLiteral("hidden-view")));
        QVERIFY(manager.account(QStringLiteral("one"))->loginInProgress());
        QVERIFY(manager.account(QStringLiteral("hidden"))->loginInProgress());
        QVERIFY(!manager.account(QStringLiteral("other"))->loginInProgress());

        QVERIFY(manager.activateView(QStringLiteral("other-view")));
        QVERIFY(!manager.account(QStringLiteral("one"))->loginInProgress());
        QVERIFY(!manager.account(QStringLiteral("hidden"))->loginInProgress());
        QVERIFY(manager.account(QStringLiteral("other"))->loginInProgress());
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("other"));
    }

    void accountEditPreservesIdentityWithoutCreatingBackend()
    {
        WorkspaceLayout layout;
        const QString id = layout.upsertAuthenticatedAccount(
            QStringLiteral("https://account.example.test/"),
            QStringLiteral("remote-user"), QStringLiteral("saved-login"),
            QStringLiteral("Original name"));
        QVERIFY(!id.isEmpty());
        AccountManager sessions;
        QVERIFY(sessions.load(layout.toJson()));
        QVERIFY(!sessions.beginAccountEdit(QStringLiteral("missing")));
        auto* item = sessions.account(id);
        QVERIFY(item);
        QSignalSpy stateChanges(item, &Account::stateChanged);
        QCOMPARE(sessions.beginAccountEdit(id), item);
        QCOMPARE(item->state(), AccountConnectionState::Disconnected);
        QCOMPARE(stateChanges.count(), 0);
        QVERIFY(!item->loginInProgress());
        QVERIFY(!item->backend());
        const QUrl link(QStringLiteral("https://mirror.invalid/team-a/pl/post-a"));
        auto& navigation = item->navigation();
        QCOMPARE(navigation.classifyUrl(link).kind, MattermostUrlRoute::Kind::External);
        const QStringList mirrors{QStringLiteral("https://mirror.invalid")};
        QVERIFY(item->saveServerSettings(QStringLiteral("Renamed"), mirrors));
        QCOMPARE(navigation.classifyUrl(link).kind, MattermostUrlRoute::Kind::Post);
        QCOMPARE(item->record()->mirrors, mirrors);
        QVERIFY(item->saveServerSettings(QString(), {}));
        QVERIFY(item->record()->mirrors.isEmpty());
        QCOMPARE(navigation.classifyUrl(link).kind, MattermostUrlRoute::Kind::External);
        QCOMPARE(item->record()->name, QStringLiteral("Renamed"));
        QCOMPARE(item->record()->serverUserId, QStringLiteral("remote-user"));
        QCOMPARE(item->record()->loginName, QStringLiteral("saved-login"));
        QVERIFY(!sessions.activeBackend());
        QCOMPARE(sessions.allAccounts().size(), 1);
        QCOMPARE(item->state(), AccountConnectionState::Disconnected);
        QCOMPARE(stateChanges.count(), 0);

        FakeMattermostServer replacement(QByteArrayLiteral("wrong-user"));
        QVERIFY(replacement.listen(QHostAddress::LocalHost));
        auto login = credentials(replacement, QStringLiteral("new-token"));
        login.username = QStringLiteral("new-login");
        const auto viewId = sessions.activeViewId();
        auto* storage = item->storage();
        bool completed = false, accepted = false;
        const auto done = [&](bool ok, const QString&) { accepted = ok; completed = true; };
        item->login(login, QStringLiteral("Renamed"), done, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(completed);
        QVERIFY(!accepted);
        QCOMPARE(item->record()->serverBaseUrl, QStringLiteral("https://account.example.test/"));
        QVERIFY(!storage->getUserById(QStringLiteral("wrong-user")));
        QCOMPARE(item->record()->loginName, QStringLiteral("saved-login"));
        QCOMPARE(item->state(), AccountConnectionState::AuthenticationRequired);
        const int changesAfterFailure = stateChanges.count();
        QCOMPARE(sessions.beginAccountEdit(id), item);
        QCOMPARE(item->state(), AccountConnectionState::AuthenticationRequired);
        QCOMPARE(stateChanges.count(), changesAfterFailure);
        completed = false;
        item->login(login, QStringLiteral("Renamed"), done);
        QCOMPARE(item->state(), AccountConnectionState::Connecting);
        const int changesDuringLogin = stateChanges.count();
        QCOMPARE(sessions.beginAccountEdit(id), item);
        QVERIFY(item->loginInProgress());
        QCOMPARE(stateChanges.count(), changesDuringLogin);
        QTRY_VERIFY(completed);
        QVERIFY(accepted);
        QCOMPARE(item->record()->serverBaseUrl, replacement.origin());
        QCOMPARE(item->record()->loginName, QStringLiteral("new-login"));
        QCOMPARE(item->record()->serverUserId, QStringLiteral("wrong-user"));
        QCOMPARE(item->id(), id);
        QCOMPARE(sessions.activeViewId(), viewId);
        QCOMPARE(item->storage(), storage);
        QCOMPARE(sessions.allAccounts().size(), 1);
    }

    void duplicateSessionRegistrationCannotReplaceAnExistingAccount()
    {
        FakeMattermostServer server(QByteArrayLiteral("same-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager sessions;
        auto* persistent = sessions.createAccount();
        auto* duplicateAccount = sessions.createAccount();
        bool firstReady = false;
        persistent->login(credentials(server, QStringLiteral("one-token")), QStringLiteral("Office"),
                          [&](bool ok, const QString&) { firstReady = ok; },
                          Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(firstReady);
        auto* first = persistent->backend();
        QVERIFY(first);
        const QString id = persistent->id();
        bool duplicateComplete = false, duplicateAccepted = true;
        QString duplicateId;
        const auto duplicateDone = [&](bool ok, const QString& existingId) {
            duplicateAccepted = ok;
            duplicateId = existingId;
            duplicateComplete = true;
        };
        QTRY_VERIFY(server.preferencesRequests > 0);
        const int preferences = server.preferencesRequests;
        auto other = credentials(server, QStringLiteral("two-token"));
        other.username = QStringLiteral("login-b");
        duplicateAccount->login(other, QStringLiteral("Other"), duplicateDone);
        QTRY_VERIFY(duplicateComplete);
        QVERIFY(!duplicateAccepted);
        QCOMPARE(duplicateId, id);
        QVERIFY(!duplicateAccount->backend());
        QVERIFY(!duplicateAccount->storage()->loginUser);
        QCOMPARE(server.preferencesRequests, preferences);
        QVERIFY(!duplicateAccount->record()->hasConnectionIdentity());
        QVERIFY(!duplicateAccount->lastLoginFailure().summary.isEmpty());
        QCOMPARE(sessions.layout().account(id)->name, QStringLiteral("Office"));
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QCOMPARE(sessions.activeBackend(), first);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("same-user")),
                 first);

        // A new Backend may reuse the exact same persistent account ID.
        QPointer<Backend> firstGuard = first;
        QVERIFY(sessions.requestLogout(*first, true));
        sessions.finishSessionRetirement(persistent, first);
        QTRY_VERIFY(!persistent->backend());
        QTRY_VERIFY(firstGuard.isNull());
        QVERIFY(sessions.activeBackend() == nullptr);

        // A duplicate cannot replace the existing Account even while offline.
        duplicateComplete = false;
        duplicateAccount->login(credentials(server, QStringLiteral("two-token")), QStringLiteral("Other"),
                                duplicateDone, Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(duplicateComplete);
        QVERIFY(!duplicateAccepted);
        QCOMPARE(duplicateId, id);
        QPointer<Account> duplicateOwner(duplicateAccount);
        QVERIFY(sessions.removeAccount(duplicateAccount->id()));
        QTRY_VERIFY(duplicateOwner.isNull());
        bool recovered = false;
        persistent->login(credentials(server, QStringLiteral("two-token")), QStringLiteral("Recovered"),
                          [&](bool ok, const QString&) { recovered = ok; },
                          Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(recovered);
        auto* duplicate = persistent->backend();
        QCOMPARE(sessions.account(id), persistent);
        QCOMPARE(sessions.layout().account(id)->name, QStringLiteral("Recovered"));
        persistent->cancelLogin(); // Cannot cancel a connected session.
        QCOMPARE(persistent->backend(), duplicate);
        QCOMPARE(duplicate->parent(), static_cast<QObject*>(persistent));
        QCOMPARE(persistent->id(), id);
        QCOMPARE(sessions.activeBackend(), duplicate);
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("same-user")),
                 duplicate);
        QCOMPARE(sessions.allAccounts().size(), 1);

        QPointer<Backend> duplicateGuard = duplicate;
        QVERIFY(sessions.requestLogout(*duplicate, true));
        sessions.finishSessionRetirement(persistent, duplicate);
        QTRY_VERIFY(!persistent->backend());
        QTRY_VERIFY(duplicateGuard.isNull());
        QCOMPARE(sessions.registeredBackends().size(), 0);
        QCOMPARE(sessions.allAccounts().size(), 1);
    }

    void savedAttachmentPathsDoNotSurviveAccountSwitch()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("old-account"));
        FakeMattermostServer secondServer(QByteArrayLiteral("new-account"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));

        AccountManager manager;
        auto* first = manager.createAccount();
        auto* second = manager.createAccount();
        bool firstReady = false;
        first->login(credentials(firstServer, QStringLiteral("old-token")), {},
                     [&](bool success, const QString&) { firstReady = success; },
                     Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(firstReady);

        QTemporaryDir local;
        QVERIFY(local.isValid());
        const QString savedPath = local.filePath(QStringLiteral("saved.bin"));
        QFile saved(savedPath);
        QVERIFY(saved.open(QIODevice::WriteOnly));
        QCOMPARE(saved.write(QByteArrayLiteral("old-account-private-bytes")),
                 qint64(QByteArrayLiteral("old-account-private-bytes").size()));
        saved.close();

        AttachmentService& attachments = first->attachments();
        attachments.rememberLocalFile(QStringLiteral("shared-file"), savedPath);
        QCOMPARE(attachments.localFilePath(QStringLiteral("shared-file")),
                 savedPath);

        bool secondReady = false;
        second->login(credentials(secondServer, QStringLiteral("new-token")), {},
                      [&](bool success, const QString&) { secondReady = success; },
                      Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(secondReady);
        // Equal attachment IDs in another account must not reuse local paths.
        QVERIFY(second->attachments().localFilePath(QStringLiteral("shared-file")).isEmpty());
        QCOMPARE(attachments.localFilePath(QStringLiteral("shared-file")), savedPath);
        QByteArray secondData;
        second->attachments().retrieveFile(QStringLiteral("shared-file"),
                             [&](const QByteArray& data) { secondData = data; });
        QTRY_COMPARE(secondData, QByteArrayLiteral("bytes-new-account"));
        QCOMPARE(firstServer.fileRequests, 0);
        QCOMPARE(secondServer.fileRequests, 1);
        checkCookies(secondServer.fileCookies,
                     "new-token", "old-token");
    }

    void unauthorizedEndpointValidatesOnlyItsOwnAccount()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("first-user"));
        FakeMattermostServer secondServer(QByteArrayLiteral("second-user"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));

        Backend first;
        Backend second;
        bool firstReady = false;
        bool secondReady = false;
        first.login(credentials(firstServer, QStringLiteral("first-token")),
                    [&](const QString& token) { firstReady = !token.isEmpty(); });
        second.login(credentials(secondServer, QStringLiteral("second-token")),
                     [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        QTRY_VERIFY(first.preferences().loaded() && second.preferences().loaded());
        QSignalSpy firstExpired(&first, &Backend::authenticationExpired);
        QSignalSpy secondExpired(&second, &Backend::authenticationExpired);
        QVERIFY(firstExpired.isValid());
        QVERIFY(secondExpired.isValid());

        // An endpoint-specific 401 alone is insufficient to invalidate the
        // session if /users/me still accepts this account's token.
        firstServer.rejectPreferences = true;
        first.retrieveUserPreferences();
        QTRY_COMPARE(firstServer.identityRequests, 2);
        QCOMPARE(firstExpired.count(), 0);
        QVERIFY(first.loggedIn());
        QVERIFY(second.loggedIn());

        // The same server subsequently rejects /users/me as well. Emit just
        // one account-local expiration notification; do not kill the process.
        firstServer.rejectIdentity = true;
        first.retrieveUserPreferences();
        QTRY_COMPARE(firstExpired.count(), 1);
        QCOMPARE(secondExpired.count(), 0);
        QVERIFY(second.loggedIn());
        const int previousSecondPreferences = secondServer.preferencesRequests;
        second.retrieveUserPreferences();
        QTRY_VERIFY(secondServer.preferencesRequests > previousSecondPreferences);
        checkCookies(secondServer.preferenceCookies,
                     "second-token", "first-token");

        // Further simultaneous errors must not create multiple logout flows.
        first.retrieveUserPreferences();
        QTRY_VERIFY(firstServer.preferencesRequests >= 4);
        QCOMPARE(firstExpired.count(), 1);
    }

    void cancellationOfOneLoginDoesNotCancelTheOther()
    {
        FakeMattermostServer stalled(QByteArrayLiteral("stalled-user"));
        FakeMattermostServer healthy(QByteArrayLiteral("healthy-user"));
        stalled.holdIdentity = true;
        QVERIFY(stalled.listen(QHostAddress::LocalHost));
        QVERIFY(healthy.listen(QHostAddress::LocalHost));
        AccountManager sessions;
        auto* waiting = sessions.createAccount();
        auto* active = sessions.createAccount();
        bool staleCallback = false;
        waiting->login(credentials(stalled, QStringLiteral("stalled-token")), QStringLiteral("Stalled"),
                       [&](bool, const QString&) { staleCallback = true; });
        QPointer<Backend> waitingGuard(waiting->findChild<Backend*>());
        QVERIFY(waitingGuard);
        bool activeComplete = false;
        active->login(credentials(healthy, QStringLiteral("active-token")), QStringLiteral("Healthy"),
                      [&](bool ok, const QString&) { activeComplete = ok; },
                      Account::TokenPersistence::AlreadyStored);
        QTRY_COMPARE(stalled.identityRequests, 1);
        waiting->cancelLogin();
        QTRY_VERIFY(activeComplete);
        QVERIFY(!staleCallback);
        QVERIFY(!waiting->backend());
        auto* activeBackend = active->backend();
        QVERIFY(activeBackend && activeBackend->loggedIn());
        QCOMPARE(activeBackend->networkSession().token(), QStringLiteral("active-token"));
        QCOMPARE(sessions.selectedAccountId(), waiting->id());
        QVERIFY(sessions.removeAccount(waiting->id()));
        QCOMPARE(sessions.activeBackend(), activeBackend);
        QTRY_VERIFY(waitingGuard.isNull());
        QCOMPARE(sessions.registeredBackends().size(), 1);

        QTRY_COMPARE(healthy.preferencesRequests, 1);
        QTRY_VERIFY(activeBackend->preferences().loaded());
        activeBackend->retrieveUserPreferences();
        QTRY_COMPARE(healthy.preferencesRequests, 2);
        checkCookies(healthy.preferenceCookies, "active-token", "stalled-token");
    }
    void sidebarWidthSurvivesPermanentWindowRestartAndHiddenShutdown()
    {
        const QString key = QStringLiteral("sidebar_splitter_state");
        auto* options = MLOptions::instance();
        struct RestoreOption {
            MLOptions* options;
            QString key;
            QByteArray original;
            ~RestoreOption() { options->setValue(key, original); }
        } restore {options, key, options->value<QByteArray>(key)};

        QSplitter previous(Qt::Horizontal);
        previous.addWidget(new QWidget);
        previous.addWidget(new QWidget);
        previous.resize(1100, 720);
        previous.setSizes({400, 699});
        options->setValue(key, previous.saveState());

        QSystemTrayIcon tray;
        QByteArray saved;
        int savedWidth = 0;
        {
            AccountManager accounts;
            Backend profile;
            auto* user = AccountTestSession::seedLoginUser(profile,
                {{"id", "profile-a"}, {"username", "user-a"}});
            QVERIFY(user);
            user->props.customStatus.text = QString(100, QLatin1Char('X'));
            MainWindow window(nullptr, tray);
            window.installServersSidebar(accounts);
            window.showChannelsSidebar();
            window.setProfileBackend(&profile);
            window.resize(1100, 720);
            window.show();
            auto* sidebar = window.findChild<QSplitter*>(QStringLiteral("sidebarSplitter"));
            QVERIFY(sidebar);
            QTRY_VERIFY(sidebar->width() > 800);
            QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - 400) <= 35);
            // Long profile text and the inactive Activity page must not
            // impose their natural text width on the Channels splitter.
            int minimum = 0, maximum = 0;
            sidebar->getRange(1, &minimum, &maximum);
            const int initialWidth = sidebar->sizes().at(0);
            const int target = minimum + 5;
            const auto geometry = [&] {
                QString details = QStringLiteral("sidebar range %1..%2, initial %3, requested %4, actual %5")
                    .arg(minimum).arg(maximum).arg(initialWidth).arg(target)
                    .arg(sidebar->sizes().at(0));
                for (const auto* name : {"lefttop_frame", "usericon_label", "statusLabel",
                                         "searchButton", "toolButton", "sidebarTabs", "teamToolbar",
                                         "teamButtonScrollArea", "serversSidebarPage", "unreadSidebarPage"}) {
                    if (auto* child = sidebar->findChild<QWidget*>(QString::fromLatin1(name)))
                        details += QStringLiteral("; %1 min=%2 hint=%3")
                            .arg(QString::fromLatin1(name)).arg(child->minimumWidth())
                            .arg(child->minimumSizeHint().width());
                }
                return details;
            };
            QVERIFY2(minimum <= 225 && target < maximum, qPrintable(geometry()));
            sidebar->setSizes({target, sidebar->sizes().at(0) + sidebar->sizes().at(1) - target});
            QTRY_VERIFY2(qAbs(sidebar->sizes().at(0) - target) <= 5, qPrintable(geometry()));

            auto* status = window.findChild<QLabel*>(QStringLiteral("statusLabel"));
            auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("sidebarTabs"));
            auto* activity = window.findChild<QWidget*>(QStringLiteral("unreadSidebarPage"));
            QVERIFY(status && tabs && activity);
            QVERIFY(status->isVisible());
            QVERIFY(status->text().contains(user->props.customStatus.text));
            options->setValue(TOP_RIGHT_TOOLBAR, true);
            QCoreApplication::processEvents();
            QVERIFY(!status->isVisible());
            auto* avatar = window.findChild<QWidget*>("usericon_label");
            QVERIFY(avatar && avatar->toolTip().contains(user->props.customStatus.text));
            auto* strip = window.findChild<QTabBar*>("navigationTabs");
            QVERIFY(strip);
            int edge = strip->isVisible() ? strip->mapTo(&window, QPoint()).x() + strip->width() : 0;
            for (const auto* name : {"searchButton", "navigationBackButton", "navigationForwardButton",
                                     "toolButton", "usericon_label"}) {
                const auto* child = window.findChild<QWidget*>(QString::fromLatin1(name));
                QVERIFY(child && child->isVisible());
                const auto origin = child->mapTo(&window, QPoint());
                QVERIFY(origin.x() >= edge);
                edge = origin.x() + child->width();
                QVERIFY(child->parentWidget()->rect().contains(child->geometry()));
                QCOMPARE(child->parentWidget()->childAt(child->geometry().center()), child);
            }
            options->setValue(TOP_RIGHT_TOOLBAR, false);
            QCoreApplication::processEvents();
            const QList<QWidget*> filters{
                activity->findChild<QWidget*>(QStringLiteral("markActivityReadButton")),
                activity->findChild<QWidget*>(QStringLiteral("unreadFollowingFilter")),
                activity->findChild<QWidget*>(QStringLiteral("unreadDirectFilter")),
                activity->findChild<QWidget*>(QStringLiteral("unreadChannelsFilter")),
                activity->findChild<QWidget*>(QStringLiteral("unreadFavoritesFilter")),
                activity->findChild<QWidget*>(QStringLiteral("unreadMutedFilter"))};
            for (const auto* filter : filters) QVERIFY(filter);
            tabs->setCurrentWidget(activity);
            // At the narrow width, wrapping must keep every whole control
            // inside its row instead of clipping the rightmost checkbox.
            const auto filtersFit = [&] {
                for (int i = 0; i < filters.size(); ++i) {
                    const auto* filter = filters.at(i);
                    if (!filter->isVisible() || !filter->parentWidget()->rect().contains(filter->geometry()))
                        return false;
                    for (int j = 0; j < i; ++j)
                        if (filter->geometry().intersects(filters.at(j)->geometry())) return false;
                }
                return true;
            };
            QTRY_VERIFY(filtersFit());
            QTRY_VERIFY2(qAbs(sidebar->sizes().at(0) - target) <= 5, qPrintable(geometry()));
            window.showChannelsSidebar();
            savedWidth = sidebar->sizes().at(0);
            QVERIFY2(qAbs(savedWidth - initialWidth) >= 25, qPrintable(geometry()));
            window.saveState();
            saved = options->value<QByteArray>(key);
            QVERIFY(!saved.isEmpty());
            window.hide();
            window.saveState();
            QCOMPARE(options->value<QByteArray>(key), saved);
        }

        MainWindow restarted(nullptr, tray);
        restarted.resize(1100, 720);
        restarted.show();
        auto* sidebar = restarted.findChild<QSplitter*>(QStringLiteral("sidebarSplitter"));
        QVERIFY(sidebar);
        QTRY_VERIFY(sidebar->width() > 800);
        QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - savedWidth) <= 35);
        restarted.resize(1250, 720);
        QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - savedWidth) <= 35);
    }

    void navigationControllerStopsObservingAreasBeforeWindowDestruction()
    {
        // Regression: during MainWindow's QObject child teardown, a ChatArea
        // emits destroyed after its QStackedWidget has been deleted. The old
        // navigation controller immediately synchronized using that dead widget.
        FakeMattermostServer server(QByteArrayLiteral("exit-account"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager accountManager;
        Account& account = AccountTestSession::createAccount(accountManager, QStringLiteral("exit-account-local"));
        auto backendSession = AccountTestSession::create(account);
        Backend& backend = *backendSession;
        bool ready = false;
        backend.login(credentials(server, QStringLiteral("saved-token")),
                      [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);

        QSystemTrayIcon tray;
        ViewNavigationSession view(QStringLiteral("exit-view"));
        view.setAllowedAccounts({account.id()});
        auto* window = new MainWindow(nullptr, tray);
        window->setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
        window->bindViewNavigation(&view);
        backend.startAccountData();
        QVERIFY(AccountTestSession::present(*window, account));
        window->selectPresentationBackend(&backend);
        auto& navigation = NavigationUiController::instance(*window);

        auto* threads = window->findChild<QStackedWidget*>(
            QStringLiteral("threadStack"));
        QVERIFY(threads);
        // Model a tracked conversation whose destroyed signal is delivered
        // synchronously during the recursive destruction of Qt Widgets.
        auto* conversation = new QWidget;
        threads->addWidget(conversation);
        QPointer<QWidget> conversationGuard(conversation);
        QPointer<NavigationUiController> navigationGuard(&navigation);
        connect(conversation, &QObject::destroyed, &navigation,
                [&navigation] { navigation.saveSession(); });
        delete window;
        QVERIFY(conversationGuard.isNull());
        QVERIFY(navigationGuard.isNull());
    }
};

QTEST_MAIN(BackendMultiServerLoginTest)
#include "BackendMultiServerLoginTest.moc"
