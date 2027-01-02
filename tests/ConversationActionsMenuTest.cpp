#include <QTextDocument>
#include <QTextBrowser>
#include "Settings.h"
#include <QTextBlock>
#include <QtTest>

#include <QAction>
#include <QCheckBox>
#include <QMessageBox>
#include <QTimer>
#include <QKeySequenceEdit>
#include <QScopeGuard>
#include <QWidgetAction>
#include "ui/FocusColor.h"
#include "ui/IconUtils.h"
#include <QPainter>
#include <QStyleOptionMenuItem>
#include "ui/ContextMenus.h"
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include "navigation/ConversationReference.h"
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QMenu>
#include <QLayout>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include "application/ApplicationRuntime.h"
#include "chat-area/ChatArea.h"
#include "ui/ApplicationAppearance.h"
#include <QToolButton>
#include <QLabel>
#include <QScreen>
#include "chat-area/QuotedReplyController.h"
#include "chat-area/QuotedPostPreview.h"
#include "chat-area/outgoing-post/OutgoingPostCreator.h"
#include "backend/PostProps.h"
#include "options/MLOptions.h"
#include <QPushButton>
#include "SettingsWindow.h"
#include "ui/NotificationExceptions.h"

#include "backend/Backend.h"
#include "backend/ChannelNamePolicy.h"
#include "AccountTestSession.h"
#include "FakeMattermostServer.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "ui/ConversationActionsMenu.h"
#include "navigation/AppNavigationService.h"
#include "plugins/api/ProfileAvatarOverlayInterface.h"

using namespace Mattermost;

namespace {

QAction* actionNamed(QMenu& menu, const QString& name)
{
    for (QAction* action : menu.actions()) {
        if (action->objectName() == name) {
            return action;
        }
    }
    return nullptr;
}

QStringList actionSignature(QMenu& menu)
{
    QStringList result;
    for (QAction* action : menu.actions()) {
        result << action->objectName() + QLatin1Char('|')
                      + action->text() + QLatin1Char('|')
                      + action->property("matterleastMenuIconPath").toString();
    }
    return result;
}

BackendChannel* addTeamChannel(Backend& backend, const QString& id)
{
    Storage& storage = backend.getStorage();
    BackendTeam* team = storage.addTeam(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("team")},
        {QStringLiteral("name"), QStringLiteral("team")},
        {QStringLiteral("display_name"), QStringLiteral("Team")},
    });
    if (!team) {
        return nullptr;
    }
    return storage.addTeamChannel(*team, QJsonObject {
        {QStringLiteral("id"), id},
        {QStringLiteral("team_id"), QStringLiteral("team")},
        {QStringLiteral("type"), QStringLiteral("O")},
        {QStringLiteral("name"), QStringLiteral("general")},
        {QStringLiteral("display_name"), QStringLiteral("General")},
    });
}

SidebarTeamState teamStateFor(const QString& channelId)
{
    SidebarTeamState result;
    SidebarCategory favorites;
    favorites.id = QStringLiteral("favorites-id");
    favorites.type = QStringLiteral("favorites");
    favorites.teamId = QStringLiteral("team");
    favorites.displayName = QStringLiteral("Favorites");

    SidebarCategory channels;
    channels.id = QStringLiteral("channels-id");
    channels.type = QStringLiteral("channels");
    channels.teamId = QStringLiteral("team");
    channels.channelIds = QStringList{channelId};

    SidebarCategory custom;
    custom.id = QStringLiteral("custom-id");
    custom.type = QStringLiteral("custom");
    custom.teamId = QStringLiteral("team");
    custom.displayName = QStringLiteral("My category");

    result.categories.insert(favorites.id, favorites);
    result.categories.insert(channels.id, channels);
    result.categories.insert(custom.id, custom);
    result.order = QStringList{favorites.id, channels.id, custom.id};
    return result;
}

} // namespace

class ConversationActionsMenuTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Match the application's native settings scope on Windows.
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("conversation-actions-menu-test"));
    }

    void channelNamesAreSharedAcrossCreationAndConversion()
    {
        QCOMPARE(generatedChannelName(QStringLiteral(" Private Project 2026 ")),
                 QStringLiteral("private-project-2026"));
        QVERIFY(validChannelUrlName(generatedChannelName(QStringLiteral("Проект"))));
        QVERIFY(generatedChannelName(QStringLiteral("   ")).isEmpty());
        QVERIFY(validChannelDisplayName(QStringLiteral("Проект")));
        QVERIFY(!validChannelDisplayName(QStringLiteral("   ")));
        QVERIFY(validChannelUrlName(QStringLiteral("a_b-2")));
        QVERIFY(validChannelUrlName(QString(64, QLatin1Char('a'))));
        QVERIFY(!validChannelUrlName(QString(65, QLatin1Char('a'))));
        QVERIFY(!validChannelUrlName(QStringLiteral("-channel")));
        QVERIFY(!validChannelUrlName(QStringLiteral("UPPER")));
        QVERIFY(!validChannelUrlName(QStringLiteral("a\n")));
    }

    void channelCopyLinksUseOwningBackend()
    {
        Backend first;
        Backend second;
        first.networkSession().setHost(QStringLiteral("https://first.example.test/"));
        second.networkSession().setHost(QStringLiteral("https://second.example.test/"));
        BackendChannel* firstChannel = addTeamChannel(first, QStringLiteral("shared-channel"));
        BackendChannel* secondChannel = addTeamChannel(second, QStringLiteral("shared-channel"));
        QVERIFY(firstChannel);
        QVERIFY(secondChannel);

        QCOMPARE(ConversationReference::destinationWebUrl(first, *firstChannel, {}, {}),
                 QStringLiteral("https://first.example.test/team/channels/general"));
        QCOMPARE(ConversationReference::destinationWebUrl(second, *secondChannel, {}, {}),
                 QStringLiteral("https://second.example.test/team/channels/general"));
    }

    void threadCopyLinkTargetsRootWithoutLoadingIt()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(QStringLiteral("https://thread.example.test/"));
        const auto channelId = QStringLiteral("general-id");
        const auto rootId = QStringLiteral("root-post-id");
        auto* channel = addTeamChannel(backend, channelId);
        QVERIFY(channel);
        const QString expected = QStringLiteral("https://thread.example.test/_redirect/pl/root-post-id");
        QCOMPARE(ConversationReference::destinationWebUrl(backend, *channel, {}, rootId), expected);

        QWidget host;
        QMenu thread(&host);
        ConversationActionsMenu::populate(thread, account, channelId, {}, &host, rootId);
        emit thread.aboutToShow();
        auto* copy = actionNamed(thread, QStringLiteral("copyConversationLinkAction"));
        QVERIFY(copy && copy->isEnabled());
        QCOMPARE(copy->text(), QStringLiteral("Copy link to thread"));
        copy->trigger();
        QCOMPARE(QApplication::clipboard()->text(), expected);

        QMenu normal(&host);
        ConversationActionsMenu::populate(normal, account, channelId, {}, &host);
        emit normal.aboutToShow();
        const auto name = QStringLiteral("threadMode1");
        QVERIFY(!thread.findChild<QAction*>(name));
        auto* toggle = normal.findChild<QAction*>(name);
        QVERIFY(toggle && toggle->isCheckable() && !toggle->isChecked());
        ChatArea chat(&account, *channel, QStringLiteral("team"), false);
        toggle->trigger();
        QVERIFY(chat.inlineThreads());
        QVERIFY(!account.inlineThreads(QStringLiteral("channel-b")));
        QMenu second;
        ConversationActionsMenu::populate(second, account, channelId, {}, &host);
        auto* other = second.findChild<QAction*>(name);
        QVERIFY(other && other->isChecked());
        second.findChild<QAction*>("threadMode2")->trigger();
        QVERIFY(chat.latestResponse());
        second.findChild<QAction*>("threadMode-1")->trigger();
        QVERIFY(!chat.latestResponse());
        QVERIFY(!toggle->isChecked() && !chat.inlineThreads());
        auto* options = MLOptions::instance();
        const int previous = options->value<int>(ChannelModeKey, 0);
        options->setValue(ChannelModeKey, int(ThreadDisplayMode::LatestResponse));
        QVERIFY(chat.latestResponse());
        account.setThreadMode(channelId, ThreadDisplayMode::Classic);
        options->setValue(ChannelModeKey, int(ThreadDisplayMode::Inline));
        QVERIFY(!chat.inlineThreads() && !chat.latestResponse());
        options->setValue(ChannelModeKey, previous);
        account.setThreadMode(channelId, ThreadDisplayMode::Default);
        copy = actionNamed(normal, QStringLiteral("copyConversationLinkAction"));
        QVERIFY(copy && copy->isEnabled());
        copy->trigger();
        QCOMPARE(QApplication::clipboard()->text(),
                 ConversationReference::webUrl(backend, *channel));
    }

    void composerPreviewColors()
    {
        SingleAccountTestSession fixture(QStringLiteral("composer-preview"));
        auto* channel = addTeamChannel(fixture.backend, QStringLiteral("channel-a"));
        QVERIFY(channel);
        auto* root = channel->addPost(QJsonObject {
            {"id", "root-a"}, {"user_id", "user-a"}, {"channel_id", channel->id},
            {"message", "Message A"}, {"create_at", 1000}});
        QVERIFY(root);
        fixture.account.setThreadMode(channel->id, ThreadDisplayMode::Inline);

        auto* options = MLOptions::instance();
        auto* mode = options->optionObject<QString>(APPEARANCE_DESKTOP_MODE);
        auto* light = options->optionObject<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME);
        auto* schemes = options->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        const auto restore = qScopeGuard([&, m = mode->value(), l = light->value(), s = schemes->value(),
                original = QApplication::palette(), colors = selectionColors(),
                scheme = qApp->property("_matterleast_effectiveColorScheme")] {
            mode->setValue(m);
            light->setValue(l);
            schemes->setValue(s);
            qApp->setProperty("_matterleast_effectiveColorScheme", scheme);
            selectionColors() = colors;
            QApplication::setPalette(original);
        });
        mode->setValue(QStringLiteral("light"));
        light->setValue(QStringLiteral("mattermostish"));
        QScopedPointer<QObject> owner(initializeApplicationAppearance(*qApp));
        ChatArea chat(&fixture.account, *channel, QStringLiteral("team"), false);
        chat.resize(480, 600);
        chat.show();
        auto* editor = chat.findChild<OutgoingPostCreator*>();
        QVERIFY(editor);
        QuotedReplyController::instance(chat).begin(*root);
        auto* row = chat.findChild<QWidget*>("composerContextPreviewRow");
        auto* inlineRow = chat.findChild<QWidget*>("inlineThreadPreview");
        QVERIFY(row && inlineRow);
        auto* card = row->findChild<QuotedPostPreview*>();
        QVERIFY(card);
        QTRY_VERIFY(card->isVisible());
        auto* excerpt = inlineRow->layout()->itemAt(0)->widget();
        QCOMPARE(card->textBrowser()->palette().color(QPalette::Text), QColor("#686c77"));
        QCOMPARE(excerpt->palette().color(QPalette::PlaceholderText), QColor("#686c77"));

        // Change only the footer while the same previews remain open.
        auto theme = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish"));
        theme.selection.composerBackground = QColor("#293145");
        theme.selection.composerText = QColor("#fafbfc");
        theme.selection.composerPlaceholder = QColor("#c4c5ce");
        AppearanceCatalog catalog;
        QVERIFY(catalog.setEntry("custom-preview", theme.toEntry("Theme A", false)));
        schemes->setValue(catalog.toJson());
        light->setValue(QStringLiteral("custom-preview"));
        const auto& colors = theme.selection;
        QTRY_COMPARE(card->palette().color(QPalette::Base), colors.composerBackground);
        QCOMPARE(card->palette().color(QPalette::Text), colors.composerText);
        QCOMPARE(card->textBrowser()->palette().color(QPalette::Text), colors.composerPlaceholder);
        QCOMPARE(excerpt->palette().color(QPalette::PlaceholderText), colors.composerPlaceholder);
        const int tone = (9 * qGray(colors.composerBackground.rgb()) + qGray(colors.composerText.rgb())) / 10;
        QCOMPARE(card->grab().toImage().pixelColor(5, 2), QColor(tone, tone, tone));
        chat.replyInline({});
        editor->postEditInitiated(*root);
        QVERIFY(editor->editingPost());
        QTRY_VERIFY(card->isVisible());
        QCOMPARE(card->textBrowser()->palette().color(QPalette::Text), colors.composerPlaceholder);
        editor->cancelPostEdit();
    }

    void inlineQuoteComposer()
    {
        SingleAccountTestSession fixture(QStringLiteral("inline-composer"));
        auto& [manager, account, session, backend] = fixture;
        const auto channelId = QStringLiteral("channel-a");
        const auto rootId = QStringLiteral("root-a");
        auto* channel = addTeamChannel(backend, channelId);
        QVERIFY(channel);
        auto* root = channel->addPost(QJsonObject {
            {"id", rootId}, {"user_id", "user-a"}, {"channel_id", channelId},
            {"message", "Starter A"}, {"create_at", 1000}});
        auto* reply = channel->addPost(QJsonObject {
            {"id", "reply-a"}, {"root_id", rootId}, {"channel_id", channelId},
            {"user_id", "user-b"}, {"message", "Reply A"}, {"create_at", 2000}});
        QVERIFY(root && reply);
        account.setThreadMode(channelId, ThreadDisplayMode::Inline);
        ChatArea chat(&account, *channel, QStringLiteral("team"), false);
        chat.resize(480, 600);
        chat.show();
        auto* editor = chat.findChild<OutgoingPostCreator*>();
        auto* attach = chat.findChild<QWidget*>(QStringLiteral("attachButton"));
        auto* quote = chat.findChild<QWidget*>(QStringLiteral("composerContextPreviewRow"));
        QVERIFY(editor && attach && quote);
        const auto text = QStringLiteral("Draft A\nDraft B");
        editor->setPlainText(text);
        auto& controller = QuotedReplyController::instance(chat);
        controller.begin(*reply);
        auto* preview = chat.findChild<QWidget*>(QStringLiteral("inlineThreadPreview"));
        auto* bar = chat.findChild<QWidget*>(QStringLiteral("inlineThreadBar"));
        QVERIFY(preview && bar);
        QTRY_VERIFY(preview->isVisible() && quote->isVisible() && bar->isVisible());
        auto* excerpt = preview->layout()->itemAt(0)->widget();
        QVERIFY(excerpt);
        QCOMPARE(excerpt->accessibleName(), QStringLiteral("Replying in thread Starter A"));
        auto* link = preview->findChild<QToolButton*>(QStringLiteral("threadPreviewLink"));
        QVERIFY(link);
        QCOMPARE(excerpt->height(), excerpt->fontMetrics().lineSpacing() + 4);
        const auto original = root->message;
        root->message = QStringLiteral("[A :wave:](https://example.invalid/a)");
        emit channel->onPostEdited(*root);
        QVERIFY(excerpt->accessibleName().endsWith(QStringLiteral("A 👋")));
        QCOMPARE(excerpt->height(), excerpt->fontMetrics().lineSpacing() + 4);
        QSignalSpy opened(&account.navigation(), &AppNavigationService::externalUrlRequested);
        QTest::mouseClick(excerpt, Qt::LeftButton, Qt::NoModifier,
                          QPoint(link->width() + 7, excerpt->height() / 2));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().first().toUrl(), QUrl(QStringLiteral("https://example.invalid/a")));
        root->message = QStringLiteral("https://example.invalid/") + QString(300, QLatin1Char('a'));
        emit channel->onPostEdited(*root);
        QTest::mouseClick(excerpt, Qt::LeftButton, Qt::NoModifier,
                          QPoint(link->width() + 7, excerpt->height() / 2));
        QCOMPARE(opened.size(), 1);
        root->message = QStringLiteral("https://example.invalid/a**b**c") + QString(300, QLatin1Char('d'));
        emit channel->onPostEdited(*root);
        QTest::mouseClick(excerpt, Qt::LeftButton, Qt::NoModifier,
                          QPoint(link->width() + 7, excerpt->height() / 2));
        QCOMPARE(opened.size(), 1);
        // The compact preview retains 255 source characters before its ellipsis.
        const QString prefix = QStringLiteral("[A](https://example.invalid/");
        const QString complete = prefix + QString(254 - int(prefix.size()), QLatin1Char('b')) + QLatin1Char(')');
        QCOMPARE(complete.size(), 255);
        root->message = complete + QStringLiteral(" more");
        emit channel->onPostEdited(*root);
        QTest::mouseClick(excerpt, Qt::LeftButton, Qt::NoModifier,
                          QPoint(link->width() + 7, excerpt->height() / 2));
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened.last().first().toUrl(), QUrl(complete.mid(4, 250)));
        root->message = QStringLiteral(":wave:").repeated(8);
        emit channel->onPostEdited(*root);
        auto* document = excerpt->findChild<QTextDocument*>();
        QVERIFY(document);
        QCOMPARE(document->toPlainText(), QStringLiteral("👋").repeated(8));
        const auto first = document->begin().begin().fragment().charFormat().fontPointSize();
        for (auto it = document->begin().begin(); !it.atEnd(); ++it)
            QCOMPARE(it.fragment().charFormat().fontPointSize(), first);
        root->message = QStringLiteral("![A](https://example.invalid/image)");
        emit channel->onPostEdited(*root);
        QCOMPARE(document->toPlainText(), QStringLiteral("Attachment"));
        root->message = QStringLiteral("Long starter A ").repeated(80);
        emit channel->onPostEdited(*root);
        QCOMPARE(excerpt->height(), excerpt->fontMetrics().lineSpacing() + 4);
        QVERIFY(excerpt->accessibleName().endsWith(QChar(0x2026)));
        QVERIFY(excerpt->accessibleName().size() <= 256 + link->text().size() + 1);
        editor->postEditInitiated(*root);
        QCOMPARE(editor->toPlainText(), text);
        QCOMPARE(editor->inlineReplyRoot(), rootId);
        QVERIFY(link->geometry().right() < excerpt->width() - excerpt->fontMetrics().horizontalAdvance(QStringLiteral("...")));
        root->message = original;
        emit channel->onPostEdited(*root);
        QSignalSpy destinations(&account.navigation(), &AppNavigationService::channelRequested);
        QTest::mouseClick(link, Qt::LeftButton);
        QCOMPARE(destinations.size(), 1);
        QCOMPARE(destinations.first().at(0).toString(), channelId);
        QCOMPARE(destinations.first().at(2).toString(), rootId);
        root->reply_count = 0;
        reply->isDeleted = true;
        emit channel->onPostEdited(*root);
        QCOMPARE(link->text(), QStringLiteral("Starting a thread"));
        QSignalSpy started(&account.navigation(), &AppNavigationService::navigationStarted);
        QTest::mouseClick(link, Qt::LeftButton);
        QCOMPARE(started.size(), 1);
        QCOMPARE(destinations.size(), 1);
        reply->isDeleted = false;
        root->reply_count = 1;
        emit channel->onThreadSummaryChanged(*root);
        QCOMPARE(link->text(), QStringLiteral("Replying in thread"));
        QCOMPARE(editor->inlineReplyRoot(), rootId);
        QCOMPARE(editor->property(PostProps::ReplyToPostId).toString(), reply->id);
        auto* cancel = preview->findChild<QToolButton*>();
        auto* unquote = quote->findChild<QToolButton*>();
        QVERIFY(cancel && unquote);
        QCOMPARE(cancel->text(), unquote->text());
        const auto pos = [&chat](QWidget* widget) { return widget->mapTo(&chat, QPoint()); };
        QTRY_VERIFY(pos(preview).y() + preview->height() <= pos(quote).y());
        QCOMPARE(pos(cancel).x(), pos(unquote).x());
        QVERIFY(pos(bar).y() <= pos(preview).y());
        QVERIFY(pos(bar).y() + bar->height() >= pos(editor).y() + editor->height());
        QVERIFY(pos(attach).x() >= pos(editor).x() + editor->width());
        for (int value : {245, 25}) {
            auto palette = chat.palette();
            palette.setColor(QPalette::Base, QColor(value, value, value));
            palette.setColor(QPalette::Window, QColor(value, value, value));
            chat.setPalette(palette);
            QCOMPARE(bar->palette().color(QPalette::Window), ThreadAppearance::instance().colors().accentFor(rootId, palette));
            QCOMPARE(editor->viewport()->palette().color(QPalette::Window),
                     ThreadAppearance::instance().colors().composerBackground(rootId, palette));
            auto* card = quote->findChild<QuotedPostPreview*>();
            QVERIFY(card && card->width() > 10);
            const auto pixel = card->grab().toImage().pixelColor(5, 2);
            QCOMPARE(pixel.red(), pixel.green());
            QCOMPARE(pixel.green(), pixel.blue());
        }
        cancel->click();
        QVERIFY(preview->isHidden() && bar->isHidden() && quote->isVisible());
        QVERIFY(editor->inlineReplyRoot().isEmpty());
        QCOMPARE(editor->viewport()->palette().color(QPalette::Window), chat.palette().color(QPalette::Window));
        controller.begin(*root);
        unquote->click();
        QVERIFY(quote->isHidden() && bar->isVisible());
        QCOMPARE(editor->inlineReplyRoot(), rootId);
        chat.replyInline({});
        QTRY_VERIFY(pos(attach).x() < pos(editor).x());
        QCOMPARE(editor->toPlainText(), text);
        account.setThreadMode(channelId, ThreadDisplayMode::Classic);
    }

    void desktopNotificationRulesFollowMembershipAndExpire()
    {
        SingleAccountTestSession fixture(QStringLiteral("notification-rules"));
        auto& [manager, account, session, backend] = fixture;
        const auto id = QStringLiteral("notify-channel");
        const auto category = QStringLiteral("channels-id");
        const auto team = QStringLiteral("team");
        QVERIFY(addTeamChannel(backend, id));
        auto& model = account.conversations();
        model.applyLocalTeamState(team, teamStateFor(id));
        model.setNotificationRule(id, false, {});
        model.setNotificationRule(category, true, {});
        QMenu menu;
        ConversationActionsMenu::addNotifications(menu, account, id);
        auto* entry = menu.actions().first();
        QVERIFY(entry->menu());
        using Mode = NotificationExceptions::Mode;
        auto* sound = actionNamed(*entry->menu(), QStringLiteral("notificationMode3"));
        QVERIFY(sound);
        sound->trigger();
        QVERIFY(sound->isChecked());
        model.loadNotificationRules(account.id());
        QVERIFY(model.effectiveNotifications(id).silent());
        QVERIFY(!model.effectiveNotifications(id).paused());
        entry->menu()->actions().last()->trigger();
        QVERIFY(model.effectiveNotifications(id).paused());
        emit menu.aboutToShow();
        QVERIFY(!entry->menu());
        entry->trigger();
        QVERIFY(!model.effectiveNotifications(id).paused());
        QVERIFY(model.effectiveNotifications(id).silent());
        model.setNotificationRule(id, false, {1});
        QVERIFY(!model.effectiveNotifications(id).paused());
        emit menu.aboutToShow();
        QVERIFY(entry->menu());
        model.setNotificationRule(category, true, {0, ConversationsManager::NotificationRule::Mode::Silent});
        emit entry->menu()->aboutToShow();
        QVERIFY(model.effectiveNotifications(id).silent());
        auto* force = actionNamed(*entry->menu(), QStringLiteral("notificationMode1"));
        QVERIFY(force && force->isEnabled());
        force->trigger();
        QCOMPARE(model.effectiveNotifications(id).mode, Mode::AlwaysSound);
        model.loadNotificationRules(account.id());
        QCOMPARE(model.effectiveNotifications(id).mode, Mode::AlwaysSound);
        model.setNotificationRule(id, false, {});
        QVERIFY(model.effectiveNotifications(id).silent());
        QMenu categoryMenu;
        ConversationActionsMenu::addNotifications(categoryMenu, account, category, team);
        auto* categoryForce = categoryMenu.findChild<QAction*>(QStringLiteral("notificationMode1"));
        QVERIFY(categoryForce);
        categoryForce->trigger();
        QCOMPARE(model.effectiveNotifications(id).mode, Mode::AlwaysSound);
        model.setNotificationRule(id, false, {0, Mode::Off});
        QCOMPARE(model.effectiveNotifications(id).mode, Mode::Off);
        model.setNotificationRule(id, false, {});
        model.setNotificationRule(category, true, {-1, ConversationsManager::NotificationRule::Mode::Silent});
        QVERIFY(model.effectiveNotifications(id).paused());
        QVERIFY(model.effectiveNotifications(id).silent());
        QVERIFY(!model.isChannelMuted(id));
        model.applyLocalTeamState(team, teamStateFor(QStringLiteral("moved")));
        QVERIFY(!model.effectiveNotifications(id).paused());
        QVERIFY(!model.effectiveNotifications(id).silent());
        QVERIFY(model.effectiveNotifications(QStringLiteral("moved")).paused());
        model.setNotificationRule(category, true, {});
    }

    void disconnectedExceptionRefreshesOnLogin()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("offline-exception"));
        const auto id = QStringLiteral("channel-offline");
        auto& service = account.conversations();
        service.setNotificationRule(id, false, {0, NotificationExceptions::Mode::AlwaysPopup});
        NotificationExceptions editor({&account}, nullptr);
        editor.show();
        auto* list = editor.findChild<QTreeWidget*>("notificationExceptions");
        QVERIFY(list && list->currentItem());
        QCOMPARE(list->currentItem()->text(0), NotificationExceptions::tr("Server offline — %1").arg(id));
        QVERIFY(account.storage()->addUser({{"id", "self"}, {"username", "user-b"}}, true));
        QVERIFY(account.storage()->addGroupChannel({{"id", id}, {"name", "group"},
            {"type", "G"}, {"display_name", "Group A"}}));
        auto session = AccountTestSession::create(account);
        QVERIFY(session);
        QCOMPARE(list->currentItem()->text(0), QStringLiteral("Group A"));
        service.setNotificationRule(id, false, {});
    }

    void missingExceptionChannelLookupDoesNotJoinChannel()
    {
        Test::FakeMattermostServer server("self");
        const auto id = QString(26, QLatin1Char('a'));
        server.lookupChannel = {{"id", id}, {"type", "P"}, {"display_name", "Channel A"}};
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("exception-lookup"));
        fixture.backend.networkSession().setHost(server.origin());
        auto& storage = fixture.backend.getStorage();
        QVERIFY(storage.addUser({{"id", "self"}, {"username", "user-b"}}, true));
        auto& service = fixture.account.conversations();
        service.setNotificationRule(id, false, {0, NotificationExceptions::Mode::AlwaysPopup});
        NotificationExceptions editor({&fixture.account}, nullptr);
        auto* list = editor.findChild<QTreeWidget*>("notificationExceptions");
        QVERIFY(list && list->currentItem());
        QCOMPARE(server.channelLookupRequests, 0);
        editor.show();
        QTRY_COMPARE(list->currentItem()->text(0), QStringLiteral("Channel A"));
        QCOMPARE(server.channelLookupRequests, 1);
        QVERIFY(!storage.getChannelById(id));
        service.setNotificationRule(id, false, {});
    }

    void exceptionEditorResolvesColdDirectProfileAndKeepsStagedMode()
    {
        Test::FakeMattermostServer server("self");
        server.typingProfileFixture = true;
        server.typingProfiles.insert("peer", QJsonObject{{"id", "peer"}, {"username", "user-a"}});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("exception-names"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(server.origin());
        auto& storage = backend.getStorage();
        QVERIFY(storage.addUser({{"id", "self"}, {"username", "user-b"}}, true));
        const auto id = QStringLiteral("direct-a");
        QVERIFY(storage.addDirectChannel({{"id", id}, {"type", "D"}, {"name", "self__peer"}}));
        auto& service = account.conversations();
        using Mode = NotificationExceptions::Mode;
        service.setNotificationRule(id, false, {0, Mode::AlwaysSound});
        NotificationExceptions editor({&account}, nullptr);
        auto* list = editor.findChild<QTreeWidget*>("notificationExceptions");
        auto* mode = editor.findChild<QComboBox*>("notificationExceptionMode");
        QVERIFY(list && mode && list->currentItem());
        QVERIFY(list->currentItem()->text(0).contains(id));
        editor.show();
        mode->setCurrentIndex(int(Mode::Off));
        QTRY_COMPARE(list->currentItem()->text(0), QStringLiteral("user-a"));
        QCOMPARE(mode->currentIndex(), int(Mode::Off));
        QCOMPARE(service.notificationRule(id, false).mode, Mode::AlwaysSound);
        SingleAccountTestSession offline(account.id());
        QCOMPARE(offline.account.conversations().notificationChannelName(id), QStringLiteral("user-a"));
        service.setNotificationRule(id, false, {});
        offline.account.conversations().loadNotificationRules(account.id());
        QVERIFY(offline.account.conversations().notificationChannelName(id).isEmpty());
    }

    void exceptionEditorStagesChangesAndPrunesDefaults()
    {
        SingleAccountTestSession fixture(QStringLiteral("exception-editor"));
        auto& [manager, account, session, backend] = fixture;
        const auto id = QStringLiteral("channel-a");
        const auto category = QStringLiteral("custom-id");
        QVERIFY(addTeamChannel(backend, id));
        auto& service = account.conversations();
        using Mode = NotificationExceptions::Mode;
        service.applyLocalTeamState(QStringLiteral("team"), teamStateFor(id));
        service.setNotificationRule(id, false, {0, Mode::AlwaysSound});
        service.setNotificationRule(category, true, {-1, Mode::AlwaysPopup});
        {
            SettingsWindow cancelled(nullptr, true, {&account});
            auto* remove = cancelled.findChild<QPushButton*>("deleteNotificationException");
            QVERIFY(remove);
            remove->click();
        }
        QCOMPARE(service.notificationRule(id, false).mode, Mode::AlwaysSound);
        QVERIFY(service.notificationRule(category, true).paused());
        SettingsWindow settings(nullptr, true, {&account});
        auto* list = settings.findChild<QTreeWidget*>("notificationExceptions");
        auto* mode = settings.findChild<QComboBox*>("notificationExceptionMode");
        auto* pause = settings.findChild<QComboBox*>("notificationExceptionPause");
        auto* remove = settings.findChild<QPushButton*>("deleteNotificationException");
        QVERIFY(list && mode && pause && remove);
        QCOMPARE(list->topLevelItemCount(), 2);
        auto* group = list->topLevelItem(0);
        auto* channel = list->topLevelItem(1);
        if (!group->text(0).contains("My category")) std::swap(group, channel);
        list->setCurrentItem(group);
        QCOMPARE(mode->currentIndex(), int(Mode::AlwaysPopup));
        mode->setCurrentIndex(int(Mode::Inherit));
        list->setCurrentItem(channel);
        QCOMPARE(list->topLevelItemCount(), 2); // Still paused.
        list->setCurrentItem(group);
        pause->setCurrentIndex(0);
        list->setCurrentItem(channel);
        QTRY_COMPARE(list->topLevelItemCount(), 1);
        QCOMPARE(mode->currentIndex(), int(Mode::AlwaysSound));
        remove->click();
        QTRY_COMPARE(list->topLevelItemCount(), 0);
        QVERIFY(service.notificationRule(id, false).active());
        settings.applyNewSettings();
        service.loadNotificationRules(account.id());
        QVERIFY(service.notificationRuleIds(true).isEmpty());
        QVERIFY(service.notificationRuleIds(false).isEmpty());
    }

    void menuPreferencesAreScopedAndStaged()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{});
        SettingsWindow settings;
        auto* page = settings.findChild<QComboBox*>("contextMenuGroup");
        QVERIFY(page);
        QCOMPARE(page->count(), 5);
        QVERIFY(settings.findChild<QCheckBox*>("hover/reply"));
        QVERIFY(!settings.findChild<QKeySequenceEdit*>("hover/reply/key"));
        QVERIFY(settings.findChild<QCheckBox*>("thread/searchConversationAction"));
        QVERIFY(settings.findChild<QCheckBox*>("direct/convertGroupMessageAction"));
        auto* reply = settings.findChild<QCheckBox*>("message/reply");
        auto* key = settings.findChild<QKeySequenceEdit*>("message/reply/key");
        auto* reset = settings.findChild<QPushButton*>("contextMenuReset");
        auto* current = settings.findChild<QCheckBox*>("message/openCurrentTab");
        QVERIFY(current && !current->isChecked());
        current->setChecked(true);
        QVERIFY(reply && key && reset);
        page->setCurrentIndex(1);
        key->setKeySequence(QKeySequence("Ctrl+Y"));
        reply->setChecked(false);
        QVERIFY(key->isEnabled());
        auto* info = settings.findChild<QPushButton*>("message/openCombo/info");
        QVERIFY(info && !info->toolTip().isEmpty());
        auto* comboRow = settings.findChild<QCheckBox*>("message/openCombo");
        QVERIFY(comboRow);
        bool hasSuffix = false;
        for (auto* label : info->parentWidget()->findChildren<QLabel*>()) {
            if (label->buddy() == comboRow && label->text() == "(combo)")
                hasSuffix = label->foregroundRole() == QPalette::PlaceholderText;
        }
        QVERIFY(hasSuffix);
        QVERIFY(!settings.findChild<QKeySequenceEdit*>("message/openCombo/key"));
        {
            const auto original = QApplication::palette();
            const auto restorePalette = qScopeGuard([&] { QApplication::setPalette(original); });
            auto palette = original;
            palette.setColor(QPalette::ButtonText, Qt::black);
            QApplication::setPalette(palette);
            const auto darkIcon = info->grab().toImage();
            QVERIFY(!darkIcon.isNull());
            palette.setColor(QPalette::ButtonText, Qt::white);
            QApplication::setPalette(palette);
            QVERIFY(info->grab().toImage() != darkIcon);
        }
        QVERIFY(option->value().toMap().isEmpty());
        settings.applyNewSettings();
        QCOMPARE(option->value().toMap().value("message/openCurrentTab/hidden"), QVariant(false));
        QCOMPARE(option->value().toMap().value("message/reply").toString(), QStringLiteral("Ctrl+Y"));
        QVERIFY(option->value().toMap().value("message/reply/hidden").toBool());
        QVERIFY(ContextMenus::hoverPosition("reply") >= 0);
        reset->click();
        QVERIFY(!current->isChecked());
        for (const auto* name : {"message/forward", "message/unread", "message/reminder",
                                 "message/copy"}) {
            auto* row = settings.findChild<QCheckBox*>(name);
            QVERIFY(row && row->isChecked());
        }
        for (const auto* name : {"message/openTab", "message/openThread"}) {
            auto* row = settings.findChild<QCheckBox*>(name);
            QVERIFY(row && !row->isChecked());
        }
        auto* pin = settings.findChild<QCheckBox*>("message/pin");
        auto* pinKey = settings.findChild<QKeySequenceEdit*>("message/pin/key");
        QVERIFY(pin && pin->isChecked() && pinKey && pinKey->keySequence() == QKeySequence("P"));
        QVERIFY(comboRow->isChecked());
        QVERIFY(reply->isChecked());
        QCOMPARE(key->keySequence(), QKeySequence("R"));
        settings.applyNewSettings();
        QVERIFY(option->value().toMap().isEmpty());
    }

    void menuOrderIsStagedAndScoped()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{});
        ContextMenus::Page page(nullptr);
        auto* group = page.findChild<QComboBox*>("contextMenuGroup");
        auto* reset = page.findChild<QPushButton*>("contextMenuReset");
        auto* down = page.findChild<QToolButton*>("channel/conversationAlias/down");
        auto* up = page.findChild<QToolButton*>("channel/conversationAlias/up");
        auto* first = page.findChild<QToolButton*>("channel/threadMode/up");
        QVERIFY(group && reset && down && up && first);
        group->setCurrentIndex(2);
        QVERIFY(!up->isEnabled());
        down->click();
        QVERIFY(up->isEnabled());
        QVERIFY(!first->isEnabled());
        QVERIFY(option->value().toMap().isEmpty());
        page.apply();
        QVERIFY(!option->value().toMap().contains("direct/order"));
        ContextMenus::Page reopened(nullptr);
        auto* restored = reopened.findChild<QToolButton*>("channel/threadMode/up");
        QVERIFY(restored && !restored->isEnabled());

        QMenu menu;
        ContextMenus::install(menu, ContextMenus::Channel);
        auto* alias = menu.addAction("Alias");
        alias->setObjectName("conversationAlias");
        auto* separator = menu.addSeparator();
        auto* modes = menu.addMenu("Modes")->menuAction();
        modes->setObjectName("threadMode");
        auto* extension = menu.addAction("Extension");
        menu.popup(QPoint(20, 20));
        QCOMPARE(menu.actions(), QList<QAction*>({modes, separator, alias, extension}));
        menu.close();
        reset->click();
        page.apply();
        QVERIFY(option->value().toMap().isEmpty());
        menu.popup(QPoint(20, 20));
        QCOMPARE(menu.actions(), QList<QAction*>({alias, separator, modes, extension}));
        menu.close();
    }

    void selectionCommandsLeadMessageMenu()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{});
        QMenu menu;
        ContextMenus::install(menu, ContextMenus::Message);
        const auto add = [&](const char* id) {
            auto* action = menu.addAction(QString::fromLatin1(id));
            action->setProperty("contextEntry", id);
            return action;
        };
        auto* image = add("image");
        auto* quote = add("quote");
        auto* reply = add("reply");
        auto* copy = add("selection");
        auto* link = add("copyLink");
        menu.popup(QPoint(20, 20));
        QCOMPARE(menu.actions(), QList<QAction*>({link, copy, quote, image, reply}));
        menu.close();
        option->setValue(QVariantMap{{"message/order", QStringList{"reply", "quote", "image", "selection"}}});
        menu.popup(QPoint(20, 20));
        QCOMPARE(menu.actions(), QList<QAction*>({quote, copy, link, reply, image}));
        menu.close();
    }

    void menuConflictsOnlyWithinVisibleGroup()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{});
        ContextMenus::Page page(nullptr);
        auto* channel = page.findChild<QKeySequenceEdit*>("channel/searchConversationAction/key");
        auto* reply = page.findChild<QKeySequenceEdit*>("message/reply/key");
        auto* visible = page.findChild<QCheckBox*>("message/reply");
        QVERIFY(channel && reply && visible);
        channel->setKeySequence(QKeySequence("T"));
        QVERIFY(page.validate());
        auto* combo = page.findChild<QCheckBox*>("message/openCombo");
        auto* normal = page.findChild<QCheckBox*>("message/openThread");
        QVERIFY(combo && normal && combo->isChecked() && !normal->isChecked());
        combo->setChecked(false);
        auto* tabRow = page.findChild<QCheckBox*>("message/openTab");
        QVERIFY(tabRow && !tabRow->isChecked());
        tabRow->setChecked(true);
        reply->setKeySequence(QKeySequence("T"));
        QVERIFY(page.validate());
        combo->setChecked(true);
        QTimer::singleShot(0, &page, [] {
            if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                warning->accept();
        });
        QVERIFY(!page.validate());
        visible->setChecked(false);
        QVERIFY(page.validate());
        visible->setChecked(true);
        reply->clear();
        QVERIFY(page.validate());
        page.apply();
        QVERIFY(option->value().toMap().contains("message/reply"));
        QVERIFY(option->value().toMap().value("message/reply").toString().isEmpty());

        QMenu menu;
        ContextMenus::install(menu, ContextMenus::Message);
        auto* action = menu.addAction("Combo");
        action->setProperty("contextEntry", "openCombo");
        auto* tab = menu.addAction("New tab");
        tab->setProperty("contextEntry", "openTab");
        menu.popup(QPoint(20, 20));
        QCOMPARE(menu.actions(), QList<QAction*>({tab, action}));
        QCOMPARE(action->text(), QStringLiteral("Combo\tt │ T"));
        menu.close();
        QCOMPARE(action->text(), QStringLiteral("Combo"));
        normal->setChecked(true);
        page.apply();
        menu.popup(QPoint(20, 20));
        QCOMPARE(action->text(), QStringLiteral("Combo\tt │ T"));
        menu.close();
    }

    void menuSubmenuAndEmptyState()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{{"channel/threadMode", "M"}});
        QMenu menu;
        ContextMenus::install(menu, ContextMenus::Channel);
        auto* child = menu.addMenu("Modes");
        child->menuAction()->setObjectName("threadMode");
        child->addAction("Choice");
        menu.popup(QPoint(20, 20));
        QTest::keyClick(&menu, Qt::Key_M);
        QTRY_VERIFY(child->isVisible());
        child->close();
        menu.close();
        option->setValue(QVariantMap{{"channel/threadMode/hidden", true}});
        menu.popup(QPoint(20, 20));
        QVERIFY(menu.isVisible());
        QTest::keyClick(&menu, Qt::Key_Down);
        QVERIFY(menu.activeAction());
        QCOMPARE(menu.activeAction()->objectName(), QStringLiteral("showHiddenActions"));
        QTest::keyClick(&menu, Qt::Key_Right);
        QVERIFY(child->menuAction()->isVisible());
        QCOMPARE(menu.activeAction(), child->menuAction());
        child->close();
        menu.close();
        option->setValue(QVariantMap{});
        menu.popup(QPoint(20, 20));
        QVERIFY(child->menuAction()->isVisible());
        menu.close();
    }

    void revealHiddenMessageActions()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        QMenu menu;
        ContextMenus::install(menu, ContextMenus::Message);
        const auto add = [&](const char* id) {
            auto* action = menu.addAction(QString::fromLatin1(id));
            action->setProperty("contextEntry", id);
            return action;
        };
        auto* normal = add("openThread");
        auto* current = add("openCurrentTab");
        auto* tab = add("openTab");
        auto* combo = add("openCombo");
        auto* edit = add("edit");
        auto* unavailable = add("delete");
        unavailable->setVisible(false);
        const auto original = menu.actions();
        const auto area = QGuiApplication::primaryScreen()->availableGeometry();
        auto colors = menu.palette();
        colors.setColor(QPalette::Highlight, QColor(50, 50, 50));
        colors.setColor(QPalette::HighlightedText, QColor(255, 100, 100));
        menu.setPalette(colors);
        for (int mask = 0; mask < 4; ++mask) {
            option->setValue(QVariantMap{{"message/openThread/hidden", true},
                                         {"message/openTab/hidden", true},
                                         {"message/openCombo/hidden", false},
                                         {"message/openThread", mask & 1 ? "X" : ""},
                                         {"message/openTab", mask & 2 ? "Y" : ""},
                                         {"message/edit/hidden", true},
                                         {"message/delete/hidden", true}});
            menu.popup(area.bottomRight() - QPoint(4, 4));
            QCoreApplication::processEvents();
            auto* arrow = menu.actions().last();
            QCOMPARE(arrow->objectName(), QStringLiteral("showHiddenActions"));
            auto* expand = qobject_cast<QWidgetAction*>(arrow);
            QVERIFY(expand && expand->defaultWidget());
            const auto savedColors = selectionColors();
            const auto restoreColors = qScopeGuard([savedColors] { selectionColors() = savedColors; });
            auto& roles = selectionColors();
            roles.menuBackground = QColor("#fdfdfd");
            roles.menuNormalText = roles.menuHoverText = roles.menuText = QColor("#203040");
            roles.menuHoverText = QColor("#eb2943");
            roles.hover = QColor("#abcdef");
            roles.menu = QColor("#6789ab");
            menu.setActiveAction(combo);
            QCOMPARE(expand->defaultWidget()->grab().toImage().pixelColor(1, 1), roles.menuBackground);
            const auto rect = menu.actionGeometry(arrow);
            QVERIFY(rect.height() > 0 && rect.height() < menu.actionGeometry(combo).height());
            if (mask < 2) {
                menu.setActiveAction(combo);
                QTest::mouseMove(&menu, menu.actionGeometry(combo).center());
                QTest::mouseMove(&menu, rect.center());
                QTRY_COMPARE_WITH_TIMEOUT(menu.activeAction(), arrow, 500);
                QCOMPARE(expand->defaultWidget()->grab().toImage().pixelColor(1, 1), roles.hover);
                const auto hovered = menu.grab(rect).toImage();
                bool tinted = false;
                for (int y = 0; y < hovered.height(); ++y)
                    for (int x = hovered.width() / 3; x < 2 * hovered.width() / 3; ++x) {
                        const auto pixel = hovered.pixelColor(x, y);
                        if (pixel.red() - pixel.green() > 50) tinted = true;
                    }
                QVERIFY(tinted);
                QTest::mouseClick(&menu, Qt::LeftButton, Qt::NoModifier, rect.center());
            } else {
                menu.setActiveAction(combo);
                const auto idle = menu.grab(rect).toImage();
                QTest::keyClick(&menu, Qt::Key_Down);
                QCOMPARE(menu.activeAction(), arrow);
                QVERIFY(menu.grab(rect).toImage() != idle);
                QCOMPARE(expand->defaultWidget()->grab().toImage().pixelColor(1, 1), roles.menu);
                QTest::keyClick(&menu, mask == 2 ? Qt::Key_Return : Qt::Key_Space);
                QCOMPARE(menu.activeAction(), mask == 2 ? normal : current);
            }
            QVERIFY(menu.isVisible());
            QVERIFY(!menu.actions().contains(arrow));
            QVERIFY(current->isVisible() && edit->isVisible() && !unavailable->isVisible());
            QCOMPARE(normal->isVisible(), mask == 2);
            QCOMPARE(tab->isVisible(), mask != 2);
            QCOMPARE(menu.actions().last(), edit);
            QCOMPARE(edit->text(), QStringLiteral("edit"));
            QTest::keyClick(&menu, Qt::Key_E);
            QVERIFY(menu.isVisible());
            QVERIFY(area.contains(menu.geometry()));
            if (mask == 3) {
                QSignalSpy triggered(edit, &QAction::triggered);
                menu.setActiveAction(edit);
                QTest::keyClick(&menu, Qt::Key_Return);
                QCOMPARE(triggered.size(), 1);
            } else {
                QTest::keyClick(&menu, Qt::Key_Escape);
            }
            QVERIFY(!menu.isVisible());
            QCOMPARE(menu.actions(), original);
        }
        option->setValue(QVariantMap{{"message/openCurrentTab/hidden", false},
                                     {"message/openTab/hidden", false}, {"message/openThread/hidden", false},
                                     {"message/openCombo/hidden", true}});
        menu.popup(area.center());
        QCOMPARE(menu.actions(), original);
        QVERIFY(!combo->isVisible());
        menu.close();
    }

    void menuKeysFollowVisibleActions()
    {
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{{"message/reply", "Ctrl+Y"}, {"message/edit/hidden", true}});
        QMenu menu;
        ContextMenus::install(menu, ContextMenus::Message);
        auto* reply = menu.addAction("Reply");
        reply->setProperty("contextEntry", "reply");
        auto* edit = menu.addAction("Edit");
        edit->setProperty("contextEntry", "edit");
        auto* open = menu.addAction("Open");
        open->setProperty("contextEntry", "openCombo");
        auto* follow = menu.addAction("Follow");
        follow->setProperty("contextEntry", "follow");
        QSignalSpy replied(reply, &QAction::triggered);
        auto* normal = menu.addAction("Normal");
        normal->setProperty("contextEntry", "openThread");
        auto* tab = menu.addAction("Tab");
        tab->setProperty("contextEntry", "openTab");
        QSignalSpy opened(normal, &QAction::triggered);
        QSignalSpy tabbed(tab, &QAction::triggered);
        QSignalSpy followed(follow, &QAction::triggered);
        menu.popup(QPoint(20, 20));
        QVERIFY(!edit->isVisible());
        QVERIFY(open->text().endsWith(QStringLiteral("\tt │ T")));
        follow->setText("Unfollow");
        QVERIFY(follow->text().endsWith("\tF"));
        QTest::keyClick(&menu, Qt::Key_E);
        QVERIFY(menu.isVisible());
        QTest::keyClick(&menu, Qt::Key_F, Qt::ShiftModifier);
        QCOMPARE(followed.size(), 1);
        QCOMPARE(opened.size(), 0);
        menu.popup(QPoint(20, 20));
        QTest::keyClick(&menu, Qt::Key_Y, Qt::ControlModifier);
        QCOMPARE(replied.size(), 1);
        option->setValue(QVariantMap{});
        menu.popup(QPoint(20, 20));
        QVERIFY(edit->isVisible());
        QKeyEvent russian(QEvent::KeyPress, 0x415, Qt::NoModifier, QStringLiteral("е"));
        QApplication::sendEvent(&menu, &russian);
        QCOMPARE(opened.size(), 1);
        for (int i = 0; i < 2; ++i) {
            menu.popup(QPoint(20, 20));
            QVERIFY(!tab->isVisible());
            QTest::keyClick(&menu, Qt::Key_T, Qt::ShiftModifier);
            QCOMPARE(tabbed.size(), i + 1);
            tab->setObjectName("unrelated");
        }
        menu.popup(QPoint(20, 20));
        delete tab;
        QTest::keyClick(&menu, Qt::Key_T, Qt::ShiftModifier);
        QCOMPARE(opened.size(), 1);
        menu.close();
        menu.popup(QPoint(20, 20));
        QTest::keyClick(&menu, Qt::Key_T, Qt::ShiftModifier);
        QCOMPARE(opened.size(), 1);
        menu.close();
    }

    void headerAndSidebarExposeExactlyTheSameActions()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QString channelId = QStringLiteral("general-id");
        QVERIFY(addTeamChannel(backend, channelId));
        account.conversations().applyLocalTeamState(
            QStringLiteral("team"), teamStateFor(channelId));

        QWidget host;
        QMenu header(&host);
        QMenu sidebar(&host);
        ConversationActionsMenu::populate(
            header, account, channelId, QStringLiteral("team"), &host);
        ConversationActionsMenu::populate(
            sidebar, account, channelId, QStringLiteral("team"), &host);

        emit header.aboutToShow();
        emit sidebar.aboutToShow();
        QCOMPARE(actionSignature(header), actionSignature(sidebar));
        QVERIFY(actionNamed(header, QStringLiteral("editChannelTopicAction")));
        QVERIFY(actionNamed(sidebar, QStringLiteral("editChannelTopicAction")));
        QVERIFY(actionNamed(header, QStringLiteral("toggleConversationMuteAction")));
        QVERIFY(actionNamed(sidebar, QStringLiteral("toggleConversationFavoriteAction")));

        QMenu* headerCategories = actionNamed(
            header, QStringLiteral("moveConversationToCategoryMenu"))->menu();
        QMenu* sidebarCategories = actionNamed(
            sidebar, QStringLiteral("moveConversationToCategoryMenu"))->menu();
        QVERIFY(headerCategories && sidebarCategories);
        emit headerCategories->aboutToShow();
        emit sidebarCategories->aboutToShow();
        QCOMPARE(actionSignature(*headerCategories),
                 actionSignature(*sidebarCategories));
        auto* option = ContextMenus::preferences();
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(QVariantMap{{"channel/editChannelTopicAction/hidden", true}});
        for (auto* menu : {&header, &sidebar}) {
            menu->popup(QPoint(20, 20));
            QVERIFY(!actionNamed(*menu, QStringLiteral("editChannelTopicAction"))->isVisible());
            menu->close();
        }
    }

    void directAndGroupConversationMenusAreIdenticalAcrossSurfaces()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        QVERIFY(addTeamChannel(backend, QStringLiteral("normal")));
        Storage& storage = backend.getStorage();
        storage.addUser(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("me")},
            {QStringLiteral("username"), QStringLiteral("me")},
        }, true);
        storage.addUser(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("peer")},
            {QStringLiteral("username"), QStringLiteral("peer")},
        });
        QVERIFY(storage.addDirectChannel(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("direct-id")},
            {QStringLiteral("type"), QStringLiteral("D")},
            {QStringLiteral("name"), QStringLiteral("me__peer")},
        }));
        QVERIFY(storage.addGroupChannel(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("group-id")},
            {QStringLiteral("type"), QStringLiteral("G")},
            {QStringLiteral("name"), QStringLiteral("group")},
            {QStringLiteral("display_name"), QStringLiteral("me, peer")},
        }));

        SidebarTeamState state = teamStateFor(QStringLiteral("normal"));
        SidebarCategory directs;
        directs.id = QStringLiteral("directs-id");
        directs.teamId = QStringLiteral("team");
        directs.type = QStringLiteral("direct_messages");
        directs.channelIds = QStringList{QStringLiteral("direct-id"), QStringLiteral("group-id")};
        state.categories.insert(directs.id, directs);
        state.order.append(directs.id);
        account.conversations().applyLocalTeamState(
            QStringLiteral("team"), state);

        QWidget host;
        for (const QString& id : {QStringLiteral("direct-id"),
                                  QStringLiteral("group-id")}) {
            QMenu header(&host);
            QMenu sidebar(&host);
            ConversationActionsMenu::populate(
                header, account, id, QStringLiteral("team"), &host);
            ConversationActionsMenu::populate(
                sidebar, account, id, QStringLiteral("team"), &host);
            emit header.aboutToShow();
            emit sidebar.aboutToShow();
            QCOMPARE(actionSignature(header), actionSignature(sidebar));
            QCOMPARE(actionNamed(header, QStringLiteral("viewConversationProfileAction"))
                         != nullptr,
                     id == QLatin1String("direct-id"));
            QVERIFY(actionNamed(header, QStringLiteral("toggleConversationFavoriteAction")));
            QVERIFY(actionNamed(sidebar, QStringLiteral("toggleConversationFavoriteAction")));
            auto* topic = actionNamed(header, QStringLiteral("editChannelTopicAction"));
            QVERIFY(!topic || !topic->isVisible());
            auto* convert = actionNamed(header, QStringLiteral("convertGroupMessageAction"));
            QCOMPARE(convert && convert->isVisible(), id == QLatin1String("group-id"));
        }
    }

    void conversionPreservesChannelIdentityAndUpdatesPersistentMenu()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        QVERIFY(addTeamChannel(backend, QStringLiteral("normal")));
        auto& storage = backend.getStorage();
        storage.addUser(QJsonObject {{"id", "me"}, {"username", "me"}}, true);
        BackendChannel* group = storage.addGroupChannel(QJsonObject {
            {"id", "group-id"}, {"type", "G"}, {"name", "group"},
            {"display_name", "me, peer"}
        });
        QVERIFY(group);
        QPointer<BackendChannel> guard(group);
        BackendPost* post = group->addPost(QJsonObject {
            {"id", "post-id"}, {"user_id", "me"}, {"channel_id", "group-id"},
            {"message", "Preserve history"}, {"create_at", 1000}
        });
        QVERIFY(post);
        QWidget host;
        QMenu menu(&host);
        ConversationActionsMenu::populate(menu, account, group->id, QStringLiteral("team"), &host);
        auto* convert = actionNamed(menu, QStringLiteral("convertGroupMessageAction"));
        auto* topic = actionNamed(menu, QStringLiteral("editChannelTopicAction"));
        QVERIFY(convert && convert->isVisible());
        QVERIFY(topic && !topic->isVisible());

        const QJsonObject converted {{"id", "group-id"}, {"team_id", "team"},
            {"type", "P"}, {"name", "private-project"}, {"display_name", "Private project"}};
        QJsonObject invalid = converted;
        invalid.insert(QStringLiteral("team_id"), QStringLiteral("unknown-team"));
        QVERIFY(!storage.applyConvertedGroupChannel(invalid));
        QCOMPARE(group->type, int(BackendChannel::groupChannel));
        QSignalSpy updates(group, &BackendChannel::onUpdated);
        QCOMPARE(backend.applyConvertedGroupChannel(converted), group);
        QVERIFY(guard);
        QCOMPARE(storage.getChannelById(QStringLiteral("group-id")), group);
        QCOMPARE(group->postIdToPost.value(QStringLiteral("post-id")), post);
        QCOMPARE(group->type, int(BackendChannel::privateChannel));
        QCOMPARE(group->team, storage.getTeamById(QStringLiteral("team")));
        QVERIFY(storage.groupChannels.channels.empty());
        QCOMPARE(group->team->channels.back().get(), group);
        QCOMPARE(updates.size(), 1);
        // A second delivery (REST after WebSocket) must not duplicate ownership.
        QCOMPARE(backend.applyConvertedGroupChannel(converted), group);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(int(group->team->channels.size()), 2);
        emit menu.aboutToShow();
        QVERIFY(!convert->isVisible());
        QVERIFY(topic->isVisible());
    }

    void conversionUsesCommonTeamsAndPreservesStateOnRejectedRequest()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray lastRequest;
        QJsonObject lastPayload;
        bool rejectConversion = true;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (server.hasPendingConnections()) {
                auto* socket = server.nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                    if (socket->property("answered").toBool()) return;
                    const QByteArray data = socket->property("input").toByteArray() + socket->readAll();
                    socket->setProperty("input", data);
                    const int end = data.indexOf("\r\n\r\n");
                    if (end < 0) return;
                    int length = 0;
                    for (const auto& line : data.left(end).split('\n')) {
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
                    }
                    if (data.size() < end + 4 + length) return;
                    socket->setProperty("answered", true);
                    lastRequest = data.left(data.indexOf('\r'));
                    lastPayload = QJsonDocument::fromJson(data.mid(end + 4, length)).object();
                    const bool common = lastRequest.startsWith("GET ")
                        && lastRequest.contains("/channels/group-id/common_teams");
                    const bool conversion = lastRequest.startsWith("POST ")
                        && lastRequest.contains("/channels/group-id/convert_to_channel");
                    const bool success = common || (conversion && !rejectConversion);
                    QJsonDocument doc;
                    if (common) {
                        doc = QJsonDocument(QJsonArray {QJsonObject {{"id", "team"}, {"name", "team"}}});
                    } else if (success) {
                        doc = QJsonDocument(QJsonObject {{"id", "group-id"}, {"team_id", "team"},
                            {"type", "P"}, {"name", "private-project"}, {"display_name", "Private project"}});
                    } else {
                        doc = QJsonDocument(QJsonObject {{"message", "Conversion denied"}});
                    }
                    const QByteArray body = doc.toJson(QJsonDocument::Compact);
                    socket->write(QByteArray(success ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 403 Forbidden\r\n")
                        + "Content-Type: application/json\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
        Backend backend;
        backend.networkSession().setHost(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        QVERIFY(addTeamChannel(backend, QStringLiteral("normal")));
        auto& storage = backend.getStorage();
        storage.addUser(QJsonObject {{"id", "me"}, {"username", "me"}}, true);
        BackendChannel* group = storage.addGroupChannel(QJsonObject {
            {"id", "group-id"}, {"type", "G"}, {"name", "group"}, {"display_name", "me, peer"}
        });
        QVERIFY(group);
        bool completed = false;
        QString error;
        QJsonArray teams;
        backend.retrieveGroupConversionTeams(group->id, [&](QJsonArray result, const QString& message) {
            teams = result; error = message; completed = true;
        });
        QTRY_VERIFY(completed);
        QVERIFY(error.isEmpty());
        QCOMPARE(teams.size(), 1);
        QCOMPARE(teams.first().toObject().value("id").toString(), QStringLiteral("team"));
        bool accepted = false;
        const auto submit = [&] {
            completed = false;
            backend.convertGroupMessageToChannel(group->id, QStringLiteral("team"),
                QStringLiteral("private-project"), QStringLiteral("Private project"),
                [&](bool success, const QString& message) {
                    accepted = success; error = message; completed = true;
                });
        };
        submit();
        QTRY_VERIFY(completed);
        QVERIFY(!accepted);
        QCOMPARE(error, QStringLiteral("Conversion denied"));
        QCOMPARE(group->type, int(BackendChannel::groupChannel));
        QCOMPARE(lastPayload.value("channel_id").toString(), QStringLiteral("group-id"));
        QCOMPARE(lastPayload.value("team_id").toString(), QStringLiteral("team"));
        QCOMPARE(lastPayload.value("name").toString(), QStringLiteral("private-project"));
        QCOMPARE(lastPayload.value("display_name").toString(), QStringLiteral("Private project"));
        rejectConversion = false;
        submit();
        QTRY_VERIFY(completed);
        QVERIFY(accepted);
        QCOMPARE(storage.getChannelById(QStringLiteral("group-id")), group);
        QCOMPARE(group->type, int(BackendChannel::privateChannel));
    }

    void openInNewTabRequestsTheClickedConversation()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QString channelId = QStringLiteral("general-id");
        QVERIFY(addTeamChannel(backend, channelId));
        QWidget host;
        QMenu menu(&host);
        ConversationActionsMenu::populate(
            menu, account, channelId, QStringLiteral("team"), &host);

        QAction* open = actionNamed(menu, QStringLiteral("openConversationInTabAction"));
        QVERIFY(open);
        auto& navigation = account.navigation();
        QSignalSpy tabs(&navigation, &AppNavigationService::tabRequested);
        QSignalSpy ordinaryNavigation(&navigation,
                                      &AppNavigationService::channelRequested);

        open->trigger();
        QCOMPARE(tabs.size(), 1);
        QCOMPARE(tabs.takeFirst().at(0).toString(), channelId);
        QCOMPARE(ordinaryNavigation.size(), 0);
    }

    void favoritesStatusAndIconUpdateInBothMenus()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QString channelId = QStringLiteral("general-id");
        QVERIFY(addTeamChannel(backend, channelId));
        auto& sidebarState = account.conversations();
        SidebarTeamState state = teamStateFor(channelId);
        sidebarState.applyLocalTeamState(QStringLiteral("team"), state);

        QWidget host;
        QMenu header(&host);
        QMenu sidebar(&host);
        ConversationActionsMenu::populate(
            header, account, channelId, QStringLiteral("team"), &host);
        ConversationActionsMenu::populate(
            sidebar, account, channelId, QStringLiteral("team"), &host);

        QAction* headFavorite = actionNamed(
            header, QStringLiteral("toggleConversationFavoriteAction"));
        QAction* sideFavorite = actionNamed(
            sidebar, QStringLiteral("toggleConversationFavoriteAction"));
        QVERIFY(headFavorite && sideFavorite);
        emit header.aboutToShow();
        emit sidebar.aboutToShow();
        QCOMPARE(headFavorite->text(), QStringLiteral("Add to Favorites"));
        QCOMPARE(sideFavorite->text(), headFavorite->text());
        QCOMPARE(headFavorite->property("matterleastMenuIconPath").toString(),
                 QStringLiteral(":/icons/heart-outline"));

        state.categoryByType(QStringLiteral("channels"))->channelIds.clear();
        state.categoryByType(QStringLiteral("favorites"))->channelIds.append(channelId);
        sidebarState.applyLocalTeamState(QStringLiteral("team"), state);
        emit header.aboutToShow();
        emit sidebar.aboutToShow();
        QCOMPARE(headFavorite->text(), QStringLiteral("Remove from Favorites"));
        QCOMPARE(sideFavorite->text(), headFavorite->text());
        QCOMPARE(headFavorite->property("matterleastMenuIconPath").toString(),
                 QStringLiteral(":/icons/heart-filled"));
        QCOMPARE(sideFavorite->property("matterleastMenuIconPath").toString(),
                 headFavorite->property("matterleastMenuIconPath").toString());
    }

#ifdef MATTERLEAST_TEST_HEADER_MENU
    void headerPluginActionsFollowMenuScopeAndLifecycle()
    {
        QStandardPaths::setTestModeEnabled(true);
        const QString source = qEnvironmentVariable("MATTERLEAST_TEST_HEADER_MENU_PLUGIN_PATH");
        QVERIFY(!source.isEmpty());
        const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("plugins"));
        QVERIFY(QDir().mkpath(path));
        const QString destination = QDir(path).filePath(QFileInfo(source).fileName());
        if (QFile::exists(destination))
            QVERIFY(QFile::remove(destination));
        QVERIFY(QFile::copy(source, destination));
        const QString pluginId = QStringLiteral("io.github.Ri0n.MatterLeast.tests.conversation");
        const auto enabledOption = QStringLiteral("plugins/") + pluginId + QStringLiteral("/enabled");
        MLOptions::instance()->setValue<bool>(enabledOption, true);
        {
            ApplicationRuntime runtime;
            runtime.plugins().initializePlugins();
            QObject* plugin = nullptr;
            for (auto* object : runtime.plugins().enabledPluginObjects()) {
                if (object->metaObject()->className() == QByteArrayLiteral("TestConversationPlugin")) {
                    plugin = object;
                    break;
                }
            }
            QVERIFY(plugin);

            const auto contributed = [&pluginId](QMenu* menu) {
                QList<QAction*> actions;
                for (auto* action : menu->actions()) {
                    if (action->property("matterleastPluginId").toString() == pluginId)
                        actions.append(action);
                }
                return actions;
            };

            QSystemTrayIcon tray;
            MainWindow window(nullptr, tray);
            QCOMPARE(plugin->property("profileAvatarAttachments").toInt(), 1);
            auto* header = window.findChild<QWidget*>(QStringLiteral("lefttop_frame"));
            auto* avatar = window.findChild<QWidget*>(QStringLiteral("usericon_label"));
            QVERIFY(header && header->layout() && avatar);
            QCOMPARE(header->layout()->contentsMargins().left(), 6);
            const auto extent = avatar->size();
            QCOMPARE(extent.width(), extent.height());
            QVERIFY(extent.width() >= 24 && extent.width() <= 48);

            // Only the host reserves the largest requested right overhang.
            // Clearing a decoration's entry restores ordinary spacing.
            auto* profileLayout = header->findChild<QLayout*>("profileAvatarLayout");
            QVERIFY(profileLayout);
            const auto originalMargins = profileLayout->contentsMargins();
            QCOMPARE(header->layout()->contentsMargins().right(), 6);
            constexpr auto overhangProperty = MatterLeast::PluginApi::ProfileAvatarRightOverhangProperty;
            QVariantMap requests{{QStringLiteral("probe.A"), 16}, {QStringLiteral("probe.B"), 6}};
            avatar->setProperty(overhangProperty, requests);
            QCOMPARE(profileLayout->contentsMargins().right(), originalMargins.right() + 16);
            requests.remove(QStringLiteral("probe.A"));
            avatar->setProperty(overhangProperty, requests);
            QCOMPARE(profileLayout->contentsMargins().right(), originalMargins.right() + 6);
            avatar->setProperty(overhangProperty, QVariant());
            QCOMPARE(profileLayout->contentsMargins(), originalMargins);
            QCOMPARE(avatar->size(), extent);
            auto* sidebar = window.findChild<QMenu*>(QStringLiteral("sidebarMainMenu"));
            QVERIFY(sidebar);
            auto* quit = actionNamed(*sidebar, QStringLiteral("sidebarQuitAction"));
            QVERIFY(quit);
            emit sidebar->aboutToShow();
            QCOMPARE(contributed(sidebar).size(), 1);
            auto* action = contributed(sidebar).first();
            QCOMPARE(action->text(), QStringLiteral("sidebar"));
            QVERIFY(action->isCheckable());
            QVERIFY(!action->isChecked());
            QVERIFY(sidebar->actions().indexOf(action) < sidebar->actions().indexOf(quit));
            action->trigger();
            QCOMPARE(plugin->property("headerInvocations").toInt(), 1);
            QCOMPARE(plugin->property("lastHeaderContext").toHash().value(QStringLiteral("location")).toString(),
                     QStringLiteral("sidebar"));

            QPointer<QAction> oldAction(action);
            emit sidebar->aboutToShow();
            QVERIFY(oldAction.isNull());
            QCOMPARE(contributed(sidebar).size(), 1);
            QVERIFY(contributed(sidebar).first()->isChecked());
            QCOMPARE(actionNamed(*sidebar, QStringLiteral("sidebarQuitAction")), quit);

            auto& account = AccountTestSession::createAccount(runtime.accounts(), QStringLiteral("account-A"));
            auto session = AccountTestSession::create(account);
            AccountTestSession::seedLoginUser(*session, {
                {QStringLiteral("id"), QStringLiteral("user-A")},
                {QStringLiteral("username"), QStringLiteral("user-a")}
            });
            auto* channel = addTeamChannel(*session, QStringLiteral("channel-A"));
            QVERIFY(channel);
            ChatArea chat(&account, *channel, QStringLiteral("team"), false);
            ChatArea thread(&account, *channel, QStringLiteral("root-A"), &chat);

            for (auto* area : {&chat, &thread}) {
                auto* menu = area->headerActionsMenu();
                QVERIFY(menu);
                emit menu->aboutToShow();
                QCOMPARE(contributed(menu).size(), 1);
                const auto target = area == &thread ? QStringLiteral("thread") : QStringLiteral("chat");
                QCOMPARE(contributed(menu).first()->text(), target);
                contributed(menu).first()->trigger();
                const auto context = plugin->property("lastHeaderContext").toHash();
                QCOMPARE(context.value(QStringLiteral("location")).toString(), target);
                QCOMPARE(context.value(QStringLiteral("accountId")).toString(), account.id());
                QCOMPARE(context.value(QStringLiteral("conversationId")).toString(), channel->id);
                QCOMPARE(context.value(QStringLiteral("teamId")).toString(), QStringLiteral("team"));
                QCOMPARE(context.value(QStringLiteral("threadRootId")).toString(),
                         area == &thread ? QStringLiteral("root-A") : QString());
            }

            // Stale proxies cannot invoke an action that is no longer offered.
            plugin->setProperty("headerVisible", false);
            const int previous = plugin->property("headerInvocations").toInt();
            contributed(sidebar).first()->trigger();
            QCOMPARE(plugin->property("headerInvocations").toInt(), previous);
            emit sidebar->aboutToShow();
            QVERIFY(contributed(sidebar).isEmpty());
            plugin->setProperty("headerVisible", true);
            emit sidebar->aboutToShow();
            QCOMPARE(contributed(sidebar).size(), 1);

            // A submenu groups the plugin's leaf actions and tracks one
            // selected preset. Changes are persisted via the scoped host.
            const auto originalSetting = runtime.plugins().pluginSettings(pluginId).first()
                .value(QStringLiteral("value"));
            plugin->setProperty("headerSubmenu", true);
            emit sidebar->aboutToShow();
            QCOMPARE(contributed(sidebar).size(), 1);
            auto* group = contributed(sidebar).first()->menu();
            QVERIFY(group);
            QCOMPARE(group->title(), QStringLiteral("Preset"));
            QCOMPARE(group->actions().size(), 2);
            auto* low = group->actions().at(0);
            auto* high = group->actions().at(1);
            QVERIFY(low->actionGroup() && low->actionGroup() == high->actionGroup());
            QVERIFY(low->actionGroup()->isExclusive());
            low->trigger();
            QVERIFY(plugin->property("settingsAccepted").toBool());
            QVERIFY(low->isChecked() && !high->isChecked());
            QCOMPARE(runtime.plugins().pluginSettings(pluginId).first().value(QStringLiteral("value")).toInt(), 20);
            plugin->setProperty("invalidBatch", true);
            high->trigger();
            QVERIFY(!plugin->property("settingsAccepted").toBool());
            QCOMPARE(runtime.plugins().pluginSettings(pluginId).first().value(QStringLiteral("value")).toInt(), 20);
            plugin->setProperty("invalidBatch", false);
            QPointer<QMenu> oldGroup(group);
            QPointer<QAction> oldLeaf(high);
            emit sidebar->aboutToShow();
            QVERIFY(oldGroup.isNull() && oldLeaf.isNull());
            group = contributed(sidebar).first()->menu();
            QVERIFY(group);
            low = group->actions().at(0);
            high = group->actions().at(1);
            QVERIFY(low->isChecked() && !high->isChecked());
            high->trigger();
            QVERIFY(plugin->property("settingsAccepted").toBool());
            QVERIFY(!low->isChecked() && high->isChecked());
            QCOMPARE(runtime.plugins().pluginSettings(pluginId).first().value(QStringLiteral("value")).toInt(), 80);
            // An unavailable leaf cannot persist a stale selection.
            plugin->setProperty("headerVisible", false);
            low->trigger();
            QCOMPARE(runtime.plugins().pluginSettings(pluginId).first().value(QStringLiteral("value")).toInt(), 80);
            plugin->setProperty("headerVisible", true);

            QVERIFY(runtime.plugins().setPluginEnabled(pluginId, false));
            high->trigger(); // Stale child action after plugin unload.
            // The old QAction is host-owned and safe even after unload.
            contributed(sidebar).first()->trigger();
            emit sidebar->aboutToShow();
            QVERIFY(contributed(sidebar).isEmpty());
            QVERIFY(runtime.plugins().setPluginEnabled(pluginId, true));
            plugin = nullptr;
            for (auto* object : runtime.plugins().enabledPluginObjects()) {
                if (object->metaObject()->className() == QByteArrayLiteral("TestConversationPlugin")) {
                    plugin = object;
                    break;
                }
            }
            QVERIFY(plugin);
            QCOMPARE(plugin->property("profileAvatarAttachments").toInt(), 1);
            QCOMPARE(plugin->property("probeAtEnable").toInt(), 80);
            QVERIFY(runtime.plugins().setPluginSetting(pluginId, QStringLiteral("probe"), originalSetting));
            emit sidebar->aboutToShow();
            QCOMPARE(contributed(sidebar).size(), 1);
            QVERIFY(!contributed(sidebar).first()->isChecked());
        }
        QVERIFY(QFile::remove(destination));
        QStandardPaths::setTestModeEnabled(false);
    }
#endif


    void messageShortcutTrailingEdges()
    {
        initializeApplicationAppearance(*qApp);
        QMenu menu;
        menu.ensurePolished();
        {
            const auto saved = selectionColors();
            const auto restore = qScopeGuard([saved] { selectionColors() = saved; });
            auto& colors = selectionColors();
            colors.menuBackground = colors.menu = Qt::white;
            colors.menuNormalText = Qt::red;
            colors.menuText = Qt::blue;
            QStyleOptionMenuItem item;
            item.initFrom(&menu);
            item.rect = QRect(0, 0, 180, 32);
            item.maxIconWidth = 20;
            item.icon = IconUtils::menuIcon(QStringLiteral(":/icons/edit"));
            item.state |= QStyle::State_Selected;
            QImage row(item.rect.size(), QImage::Format_ARGB32);
            row.fill(Qt::white);
            QPainter painter(&row);
            menu.style()->drawControl(QStyle::CE_MenuItem, &item, &painter, &menu);
            painter.end();
            int blue = 0;
            for (int y = 5; y < row.height() - 5; ++y)
                for (int x = 5; x < row.width() - 5; ++x) {
                    const auto pixel = row.pixelColor(x, y);
                    if (pixel.blue() - pixel.red() > 80) ++blue;
                }
            QVERIFY(blue > 5);
        }
        ContextMenus::install(menu, ContextMenus::Message);
        auto* single = menu.addAction("Action\tT");
        auto* pair = menu.addAction(QStringLiteral("Action\tt │ T"));
        auto palette = menu.palette();
        palette.setColor(QPalette::PlaceholderText, QColor(220, 20, 180));
        menu.setPalette(palette);
        menu.popup(QPoint(20, 20));
        const auto image = menu.grab().toImage();
        const auto lastInk = [&](QAction* action) {
            const auto rect = menu.actionGeometry(action);
            const auto scale = image.devicePixelRatio();
            for (int x = int((rect.right() - 4) * scale); x > int(rect.center().x() * scale); --x) {
                const auto background = image.pixel(x, int((rect.top() + 1) * scale));
                for (int y = int((rect.top() + 2) * scale); y < int((rect.bottom() - 1) * scale); ++y)
                    if (image.pixel(x, y) != background) return x;
            }
            return -1;
        };
        auto hasDivider = [&](QAction* action) {
            const auto row = menu.grab(menu.actionGeometry(action)).toImage();
            for (int y = 0; y < row.height(); ++y) {
                for (int x = row.width() / 2; x < row.width(); ++x) {
                    const auto pixel = row.pixelColor(x, y);
                    if (pixel.red() - pixel.green() > 40 && pixel.blue() - pixel.green() > 40) return true;
                }
            }
            return false;
        };
        QVERIFY(hasDivider(pair));
        QVERIFY(!hasDivider(single));
        QVERIFY(lastInk(single) > 0);
        QVERIFY(qAbs(lastInk(single) - lastInk(pair)) <= 2);
        menu.close();
    }
};

QTEST_MAIN(ConversationActionsMenuTest)
#include "ConversationActionsMenuTest.moc"
