#include <algorithm>

#include <QApplication>
#include <QCursor>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsEffect>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QScopeGuard>
#include <QMouseEvent>
#include <QPalette>
#include <QRegularExpression>
#include <QUrl>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/emoji/EmojiInfo.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "chat-area/post/PostWidget.h"
#include "AccountTestSession.h"
#include "chat-area/PostListWidget.h"
#include "chat-area/ChatArea.h"
#include "chat-area/post/ThreadSummaryWidget.h"
#include "options/MLOptions.h"
#include "Settings.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"
#include "chat-area/post/ReactionChipStyle.h"
#include "chat-area/post/reactions/PostReaction.h"
#include "chat-area/post/reactions/PostReactionList.h"

using namespace Mattermost;

class HoverTestList final : public PostListWidget
{
public:
    using PostListWidget::hoverHighlightOverlayColor;
protected:
    QWidget* createItemWidget(int) override { return nullptr; }
};

class PostReactionInteractionTest : public QObject
{
    Q_OBJECT

private slots:
    void stackedReactionsPlaceReplyChipBeforeParticipants()
    {
        auto* option = MLOptions::instance()->optionObject<bool>(CHAT_STACK_REACTIONS, false);
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(false);

        SingleAccountTestSession fixture(QStringLiteral("thread-summary-order"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user-a"}, {"username", "user_a"}}));
        QVERIFY(storage.addUser({{"id", "user-b"}, {"username", "user_b"}}));
        auto* channel = storage.addGroupChannel({{"id", "channel-a"}, {"type", "G"}});
        QVERIFY(channel);
        auto* root = channel->addPost({
            {"id", "root-a"}, {"channel_id", channel->id}, {"user_id", "user-a"},
            {"message", "Example message"}, {"create_at", 1}, {"reply_count", 2},
            {"participants", QJsonArray{"user-a", "user-b"}}});
        QVERIFY(root);
        root->addReaction(QStringLiteral("user-a"), QStringLiteral("eyes"));
        root->addReaction(QStringLiteral("user-b"), QStringLiteral("eyes"));

        ChatArea area(&account, *channel, QString(), false);
        PostWidget widget(account, *root, nullptr, &area);
        auto* summary = widget.findChild<ThreadSummaryWidget*>();
        QVERIFY(summary);
        auto* chip = summary->openThreadControl();
        auto* row = static_cast<QWidget*>(summary)->layout();
        QVERIFY(chip && row);
        QCOMPARE(row->count(), 3);
        QCOMPARE(row->itemAt(2)->widget(), chip);
        auto* firstParticipant = row->itemAt(0)->widget();
        auto* secondParticipant = row->itemAt(1)->widget();

        option->setValue(true);
        QCOMPARE(row->count(), 3);
        QCOMPARE(row->itemAt(0)->widget(), chip);
        QCOMPARE(row->itemAt(1)->widget(), firstParticipant);
        QCOMPARE(row->itemAt(2)->widget(), secondParticipant);

        auto* reactions = widget.findChild<PostReactionList*>();
        QVERIFY(reactions);
        widget.resize(480, widget.sizeHint().height());
        widget.show();
        QApplication::processEvents();
        QVERIFY(reactions->mapToGlobal(QPoint()).y() < summary->mapToGlobal(QPoint()).y());
        auto* reactionChip = reactions->findChild<PostReaction*>();
        auto* reactionIcon = reactionChip ? reactionChip->findChild<QLabel*>("emoji") : nullptr;
        auto* threadIcon = chip->findChild<QLabel*>("threadSummaryIcon");
        QVERIFY(reactionIcon && threadIcon);
        QCOMPARE(threadIcon->size(), reactionIcon->size());
        QCOMPARE(chip->sizeHint().width(), reactionChip->sizeHint().width());
        QCOMPARE(chip->height(), reactionChip->height());

        // Live participant updates must preserve the chosen order.
        summary->refresh();
        QCOMPARE(row->count(), 3);
        QCOMPARE(row->itemAt(0)->widget(), chip);
        QSignalSpy opened(&area, &ChatArea::threadToggleRequested);
        QTest::mouseClick(chip, Qt::LeftButton);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().at(0).toString(), root->id);

        option->setValue(false);
        QCOMPARE(row->count(), 3);
        QCOMPARE(row->itemAt(2)->widget(), chip);
    }

    void floatingToolbarStaysVisibleWhenPointerReturnsToItsPost()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        Storage& storage = backend.getStorage();
        auto postOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("aaaaabbbbbcccccdddddeeeee")},
                {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("message"), QStringLiteral("hello")},
            }, storage);
        auto& post = *postOwner;

        HoverTestList list;
        list.resize(450, 350);
        list.show();
        auto* row = new PostWidget(account, post, list.viewport(), nullptr);
        row->resize(400, 140);
        row->move(0, 10);
        row->show();
        QApplication::processEvents();
        row->setHovered(true, true);

        auto* toolbar = list.viewport()->findChild<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly);
        QVERIFY(toolbar);
        QVERIFY(toolbar->isVisible());

        // The popup reaction animation starts as the cursor enters its icon.
        // Leaving it for the body of the SAME post must not dismiss the whole
        // action bar after its 160ms leave grace period.
        QCursor::setPos(row->mapToGlobal(QPoint(65, 70)));
        QEvent leaveToolbar(QEvent::Leave);
        QCoreApplication::sendEvent(toolbar, &leaveToolbar);
        QTest::qWait(230);
        QVERIFY2(toolbar->isVisible(),
                 "Returning from the action bar to its post lost the toolbar");

        // Leaving both the action bar and the post still hides the toolbar.
        QCursor::setPos(list.viewport()->mapToGlobal(QPoint(440, 280)));
        QCoreApplication::sendEvent(toolbar, &leaveToolbar);
        QTRY_VERIFY_WITH_TIMEOUT(!toolbar->isVisible(), 1000);
    }

    void floatingToolbarRecoversFromLostLeave()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto post = std::make_shared<BackendPost>(QJsonObject{
            {"id", "lost-leave"}, {"channel_id", "channel"},
            {"create_at", 1}, {"message", "hello"}}, backend.getStorage());
        HoverTestList list;
        list.resize(450, 350);
        list.show();
        auto* row = new PostWidget(account, *post, list.viewport(), nullptr);
        row->setGeometry(0, 10, 400, 140);
        row->show();
        QApplication::processEvents();
        // Keep cursor coordinates inside the row, as they can remain on
        // Wayland after a missed Leave. No delivered input must expire hover.
        QCursor::setPos(row->mapToGlobal(QPoint(65, 70)));
        QApplication::processEvents();
        row->setHovered(true, true);
        auto* bar = list.viewport()->findChild<QFrame*>(QStringLiteral("postHoverActions"));
        QVERIFY(bar && bar->isVisible());
        QPropertyAnimation* fade = nullptr;
        for (auto* animation : list.findChildren<QPropertyAnimation*>()) {
            if (animation->targetObject() == bar->graphicsEffect()) {
                fade = animation;
                break;
            }
        }
        QVERIFY(fade);
        QSignalSpy fadeStates(fade, &QPropertyAnimation::stateChanged);
        QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 4000);
        QVERIFY(!fadeStates.isEmpty()); // Idle expiry uses the normal fade.
        // The same row can be reactivated without a fresh Enter event.
        QEvent enter(QEvent::Enter);
        QCoreApplication::sendEvent(row, &enter);
        QVERIFY(!bar->isVisible());
        // Deliver motion through the application's real event filters,
        // without relying on the offscreen QPA cursor to generate events.
        const auto move = [](QWidget* receiver, const QPoint& pos) {
            QMouseEvent event(QEvent::MouseMove, QPointF(pos),
                              QPointF(receiver->mapToGlobal(pos)),
                              Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(receiver, &event);
        };
        // An initial movement in a gap must not consume the recovery state.
        move(list.viewport(), QPoint(440, 280));
        QVERIFY(!bar->isVisible());
        move(row, QPoint(75, 70));
        QTRY_VERIFY(bar->isVisible());
        QTest::qWait(1800);
        move(row, QPoint(85, 70));
        QTest::qWait(1800);
        QVERIFY(bar->isVisible());
        // Input elsewhere in the application must not prolong chat hover.
        QWidget unrelated;
        move(&unrelated, QPoint(1, 1));
        QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 2000);

        // Repeat with motion delivered by a child, not the row itself.
        auto* body = row->findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(body);
        move(body, body->rect().center());
        QTRY_VERIFY(bar->isVisible());

        // A normal Leave fade must also be recoverable without another Enter.
        QCursor::setPos(list.viewport()->mapToGlobal(QPoint(440, 280)));
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(bar, &leave);
        QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 1000);
        move(body, body->rect().center());
        QTRY_VERIFY(bar->isVisible());
    }

    void oneFloatingToolbarFollowsTheHoveredPost()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        Storage& storage = backend.getStorage();
        auto firstOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("aaaaabbbbbcccccdddddeeeee")},
                {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("message"), QStringLiteral("first")},
            }, storage);
        auto& first = *firstOwner;
        auto secondOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("fffffggggghhhhhiiiiijjjjj")},
                {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
                {QStringLiteral("create_at"), 2},
                {QStringLiteral("message"), QStringLiteral("second")},
            }, storage);
        auto& second = *secondOwner;

        HoverTestList list;
        list.resize(450, 360);
        list.show();
        auto* one = new PostWidget(account, first, list.viewport(), nullptr);
        auto* two = new PostWidget(account, second, list.viewport(), nullptr);
        one->resize(400, 100);
        two->resize(400, 100);
        two->move(0, 120);
        one->show();
        two->show();
        QApplication::processEvents();

        // Materializing rows must not create any toolbar at all.
        QCOMPARE(list.viewport()->findChildren<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly).size(), 0);

        one->setHovered(true, true);
        auto bars = list.viewport()->findChildren<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly);
        QCOMPARE(bars.size(), 1);
        QFrame* bar = bars.first();
        QVERIFY(bar->isVisible());
        auto* reaction = bar->findChild<QPushButton*>();
        QVERIFY(reaction);
        QCOMPARE(reaction->property("matterleastPostOwner").value<QObject*>(),
                 static_cast<QObject*>(one));

        auto* save = bar->findChild<QPushButton*>(QStringLiteral("postSaveButton"));
        QVERIFY(save);
        const auto image = [save] { return save->icon().pixmap(24, 24).toImage(); };
        const auto outline = image();
        const auto filled = IconUtils::symbolicIcon(QStringLiteral(":/icons/bookmark-filled"))
                                .pixmap(24, 24).toImage();
        QVERIFY(!filled.isNull());
        QVERIFY(outline != filled);
        QCOMPARE(save->toolTip(), QStringLiteral("Save message"));

        // Exercise the same preference signal as local writes and remote updates.
        emit backend.onFlaggedPostChanged(first.id, true);
        QCOMPARE(image(), filled);
        QCOMPARE(save->toolTip(), QStringLiteral("Remove from saved"));
        QCOMPARE(save->accessibleName(), save->toolTip());
        emit backend.onFlaggedPostChanged(first.id, false);
        QCOMPARE(image(), outline);
        QCOMPARE(save->toolTip(), QStringLiteral("Save message"));
        emit backend.onFlaggedPostChanged(first.id, true);

        // Simulate a lost Leave on the previous row: physically there is
        // still just one toolbar, and its actions now belong to the new post.
        two->setHovered(true, true);
        QCOMPARE(image(), outline);
        QCOMPARE(save->toolTip(), QStringLiteral("Save message"));
        emit backend.onFlaggedPostChanged(first.id, false);
        QCOMPARE(image(), outline); // An old target cannot update the shared bar.
        QCOMPARE(list.viewport()->findChildren<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly).size(), 1);
        QCOMPARE(reaction->property("matterleastPostOwner").value<QObject*>(),
                 static_cast<QObject*>(two));
        QVERIFY(bar->isVisible());

        delete one; // Virtualization of a formerly hovered row.
        QVERIFY(bar->isVisible());
        delete two; // Virtualization of the active target.
        QApplication::processEvents();
        QVERIFY(!bar->isVisible());
        QCOMPARE(reaction->property("matterleastPostOwner").value<QObject*>(),
                 static_cast<QObject*>(nullptr));
    }

    void floatingToolbarAndPostHoverFollowApplicationPaletteWithoutRecreation()
    {
        struct PaletteRestore {
            QPalette original;
            ~PaletteRestore() { qApp->setPalette(original); }
        } restore {qApp->palette()};

        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        Storage& storage = backend.getStorage();
        auto postOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("aaaaabbbbbcccccdddddeeeee")},
                {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("message"), QStringLiteral("hello")},
            }, storage);
        auto& post = *postOwner;

        QPalette first = restore.original;
        first.setColor(QPalette::WindowText, Qt::white);
        first.setColor(QPalette::ButtonText, Qt::white);
        first.setColor(QPalette::Base, QColor(30, 30, 30));
        first.setColor(QPalette::Highlight, QColor(210, 90, 60));
        qApp->setPalette(first);

        HoverTestList list;
        list.viewport()->setBackgroundRole(QPalette::Base);
        list.resize(450, 350);
        list.show();
        auto* row = new PostWidget(account, post, list.viewport(), nullptr);
        row->resize(400, 140);
        row->show();
        QApplication::processEvents();
        row->setHovered(true, true);

        auto* toolbar = list.viewport()->findChild<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly);
        QVERIFY(toolbar);
        QCOMPARE(list.hoverHighlightOverlayColor(), QColor(210, 90, 60, 40));
        QCOMPARE(toolbar->palette().color(QPalette::Window), first.color(QPalette::Base));
        QCOMPARE(toolbar->palette().color(QPalette::Button), first.color(QPalette::Base));
        auto buttons = toolbar->findChildren<QPushButton*>();
        auto* follow = toolbar->findChild<QPushButton*>(QStringLiteral("postThreadFollowButton"));
        QVERIFY(follow);
        QVERIFY(buttons.removeOne(follow));
        QCOMPARE(follow->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bell"));
        // ThemeIconButton paints the SVG directly, even though icon() is empty.
        // Render without a background so a blank button cannot pass on a palette change.
        const auto bellHasColor = [follow](const QColor& expected) {
            QImage image(follow->size(), QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            follow->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const QColor pixel = image.pixelColor(x, y);
                    if (pixel.alpha() > 127 && pixel.rgb() == expected.rgb())
                        return true;
                }
            }
            return false;
        };
        QVERIFY(bellHasColor(Qt::white));
        auto* reply = toolbar->findChild<QPushButton*>(QStringLiteral("postReplyButton"));
        QVERIFY(reply);
        QVERIFY(reply->isHidden()); // No composer in this standalone fixture.
        auto* save = toolbar->findChild<QPushButton*>(QStringLiteral("postSaveButton"));
        QVERIFY(save);
        emit backend.onFlaggedPostChanged(post.id, true);
        const auto checkSavedIcon = [save] {
            QCOMPARE(save->icon().pixmap(24, 24).toImage(),
                     IconUtils::symbolicIcon(QStringLiteral(":/icons/bookmark-filled"))
                         .pixmap(24, 24).toImage());
            QCOMPARE(save->toolTip(), QStringLiteral("Remove from saved"));
        };
        checkSavedIcon();
        QList<QImage> whiteIcons;
        for (auto* button : buttons) {
            const QImage icon = button->icon().pixmap(24, 24).toImage();
            QVERIFY(!icon.isNull());
            whiteIcons.append(icon);
        }

        QPalette second = restore.original;
        second.setColor(QPalette::WindowText, Qt::black);
        second.setColor(QPalette::ButtonText, Qt::black);
        second.setColor(QPalette::Base, QColor(250, 250, 250));
        second.setColor(QPalette::Highlight, QColor(30, 110, 210));
        qApp->setPalette(second);
        QApplication::processEvents();
        checkSavedIcon();
        QVERIFY(bellHasColor(Qt::black));

        QCOMPARE(list.viewport()->findChild<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly), toolbar);
        QCOMPARE(list.hoverHighlightOverlayColor(), QColor(30, 110, 210, 40));
        QCOMPARE(toolbar->palette().color(QPalette::Window), second.color(QPalette::Base));
        QCOMPARE(toolbar->palette().color(QPalette::Button), second.color(QPalette::Base));
        for (int i = 0; i < buttons.size(); ++i) {
            const QImage icon = buttons.at(i)->icon().pixmap(24, 24).toImage();
            QVERIFY(!icon.isNull());
            QVERIFY2(icon != whiteIcons.at(i),
                     "The shared toolbar retained an icon tinted for the previous palette");
        }

        qApp->setPalette(first);
        QApplication::processEvents();
        QVERIFY(bellHasColor(Qt::white));
        QCOMPARE(toolbar->palette().color(QPalette::Window), first.color(QPalette::Base));
        for (int i = 0; i < buttons.size(); ++i) {
            QCOMPARE(buttons.at(i)->icon().pixmap(24, 24).toImage(),
                     whiteIcons.at(i));
        }
    }

    void reactionCountTracksInheritedChatFont()
    {
        Storage storage;
        EmojiRegistry registry;
        PostReactionList list(storage, registry);
        list.addReaction(QStringLiteral("eyes"), QString::fromUtf8("👀"),
                         BackendPostReaction {QStringLiteral("Alice")});

        QFont chatFont = list.font();
        chatFont.setPointSize(19);
        list.setFont(chatFont);
        QApplication::processEvents();

        auto* chip = list.findChild<PostReaction*>();
        QVERIFY(chip);
        auto* count = chip->findChild<QLabel*>(QStringLiteral("count"));
        QVERIFY(count);
        const QFont expected = ReactionChipStyle::countFont(chatFont);
        QCOMPARE(count->font().pointSizeF(), expected.pointSizeF());

        auto* emoji = chip->findChild<QLabel*>(QStringLiteral("emoji"));
        QVERIFY(emoji);
        const int expectedExtent = ReactionChipStyle::iconExtent(chatFont);
        const int expectedBoxExtent = ReactionChipStyle::iconBoxExtent(chatFont);
        QCOMPARE(emoji->size(), QSize(expectedBoxExtent, expectedBoxExtent));
        QCOMPARE(emoji->font().pointSizeF(), chatFont.pointSizeF());
        QVERIFY(expectedBoxExtent > expectedExtent);
        QCOMPARE(chip->minimumHeight(), ReactionChipStyle::chipHeight(chatFont));
        QVERIFY(list.minimumHeight() >= ReactionChipStyle::chipHeight(chatFont));
        QVERIFY2(list.minimumHeight() > 27,
                 "Reaction list must not retain the legacy 27px height cap");
    }

    void smallFontsKeepReactionsLegible()
    {
        QFont font;
        font.setPixelSize(8);
        QVERIFY(ReactionChipStyle::iconExtent(font) >= 16);
        QVERIFY(ReactionChipStyle::chipHeight(font) >= 24);
    }

    void reactionEventsAreIdempotentAndUseUserIds()
    {
        Backend backend;
        Storage& storage = backend.getStorage();

        const QString userId = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa");
        QJsonObject user {
            {QStringLiteral("id"), userId},
            {QStringLiteral("username"), QStringLiteral("alice")},
            {QStringLiteral("first_name"), QStringLiteral("Alice")},
        };
        BackendUser* loginUser = storage.addUser(user, true);
        QVERIFY(loginUser);
        loginUser->isLoginUser = true;

        QJsonArray reactionArray {
            QJsonObject {
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("emoji_name"), QStringLiteral("eyes")},
            },
        };
        QJsonObject metadata {
            {QStringLiteral("reactions"), reactionArray},
        };
        QJsonObject postJson {
            {QStringLiteral("id"), QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb")},
            {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
            {QStringLiteral("user_id"), userId},
            {QStringLiteral("create_at"), 1},
            {QStringLiteral("metadata"), metadata},
        };

        BackendPost post(postJson, storage);
        auto reaction = post.reactions.find(QStringLiteral("eyes"));
        QVERIFY(reaction != post.reactions.end());
        QCOMPARE(reaction->second, BackendPostReaction {userId});

        // A replayed reaction_added event is a repeated fact, not a toggle.
        post.addReaction(userId, QStringLiteral("eyes"));
        reaction = post.reactions.find(QStringLiteral("eyes"));
        QVERIFY(reaction != post.reactions.end());
        QCOMPARE(reaction->second, BackendPostReaction {userId});

        post.removeReaction(userId, QStringLiteral("eyes"));
        QVERIFY(post.reactions.find(QStringLiteral("eyes"))
                == post.reactions.end());
    }

    void serverEmojiNameRemainsReactionIdentity()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        Storage& storage = backend.getStorage();

        const QString userId = QStringLiteral("zzzzzzzzzzzzzzzzzzzzzzzzzz");
        BackendUser* loginUser = storage.addUser(
            QJsonObject {
                {QStringLiteral("id"), userId},
                {QStringLiteral("username"), QStringLiteral("alias-tester")},
            },
            true);
        QVERIFY(loginUser);
        loginUser->isLoginUser = true;

        // The built-in registry intentionally aliases "thumbsup" to the same
        // presentation as "+1". That makes this a deterministic regression for
        // reaction identity being replaced by EmojiInfo's canonical name.
        const QString wireName = QStringLiteral("thumbsup");
        const auto presentation =
            account.emojiRegistry().resolveByName(wireName);
        QVERIFY(presentation);
        QCOMPARE(presentation->name, QStringLiteral("+1"));
        QVERIFY(presentation->name != wireName);

        auto postOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("yyyyyyyyyyyyyyyyyyyyyyyyyy")},
                {QStringLiteral("channel_id"), QStringLiteral("xxxxxxxxxxxxxxxxxxxxxxxxxx")},
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("message"), QStringLiteral("alias")},
                {QStringLiteral("metadata"),
                 QJsonObject {
                     {QStringLiteral("reactions"),
                      QJsonArray {
                          QJsonObject {
                              {QStringLiteral("user_id"), userId},
                              {QStringLiteral("emoji_name"), wireName},
                          },
                      }},
                 }},
            },
            storage);
        auto& post = *postOwner;

        auto reaction = post.reactions.find(wireName);
        QVERIFY(reaction != post.reactions.end());
        QCOMPARE(reaction->second, BackendPostReaction {userId});
        QVERIFY(post.hasReaction(userId, wireName));
        QVERIFY(!post.hasReaction(userId, presentation->name));

        PostWidget widget(account, post, nullptr, nullptr);
        auto* chip = widget.findChild<PostReaction*>();
        QVERIFY(chip);
        QVERIFY2(chip->toolTip().startsWith(wireName + QStringLiteral("  ")),
                 qPrintable(chip->toolTip()));

        auto* emojiLabel = chip->findChild<QLabel*>(QStringLiteral("emoji"));
        QVERIFY(emojiLabel);
        QVERIFY(emojiLabel->text().contains(QString::fromUtf8("👍")));
    }

    void customReactionSurvivesUntilEmojiRegistration()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        Storage& storage = backend.getStorage();

        const QString userId = QStringLiteral("dddddddddddddddddddddddddd");
        BackendUser* loginUser = storage.addUser(
            QJsonObject {
                {QStringLiteral("id"), userId},
                {QStringLiteral("username"), QStringLiteral("customtester")},
                {QStringLiteral("first_name"), QStringLiteral("Custom")},
            },
            true);
        QVERIFY(loginUser);
        loginUser->isLoginUser = true;

        const QString customName =
            QStringLiteral("matterleast_pending_reaction_regression");
        QVERIFY(!account.emojiRegistry().resolveByName(customName));

        QJsonArray reactionArray {
            QJsonObject {
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("emoji_name"), QStringLiteral("eyes")},
            },
            QJsonObject {
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("emoji_name"), customName},
            },
        };
        auto postOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("eeeeeeeeeeeeeeeeeeeeeeeeee")},
                {QStringLiteral("channel_id"), QStringLiteral("ffffffffffffffffffffffffff")},
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("message"), QStringLiteral("hello")},
                {QStringLiteral("metadata"),
                 QJsonObject {{QStringLiteral("reactions"), reactionArray}}},
            },
            storage);
        auto& post = *postOwner;

        QCOMPARE(static_cast<int>(post.reactions.size()), 2);
        auto customReaction = post.reactions.find(customName);
        QVERIFY(customReaction != post.reactions.end());
        QCOMPARE(customReaction->second, BackendPostReaction {userId});
        QVERIFY(post.hasReaction(userId, customName));

        PostWidget widget(account, post, nullptr, nullptr);
        PostWidget secondWidget(account, post, nullptr, nullptr);
        auto* list = widget.findChild<PostReactionList*>();
        auto* secondList = secondWidget.findChild<PostReactionList*>();
        QVERIFY2(list,
                 "An unresolved custom reaction must still have a visible placeholder chip");
        QVERIFY(secondList);
        QCOMPARE(list->findChildren<PostReaction*>().size(), 2);
        QCOMPARE(secondList->findChildren<PostReaction*>().size(), 2);

        const auto customChipText = [&customName](PostReactionList* reactionList) {
            const auto chips = reactionList->findChildren<PostReaction*>();
            for (PostReaction* chip : chips) {
                auto* emoji = chip->findChild<QLabel*>(QStringLiteral("emoji"));
                if (emoji && emoji->text().contains(customName)) {
                    return emoji->text();
                }
            }
            return QString();
        };
        const QString unresolvedText =
            QStringLiteral(":") + customName + QLatin1Char(':');
        QCOMPARE(customChipText(list), unresolvedText);
        QCOMPARE(customChipText(secondList), unresolvedText);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString imagePath = dir.filePath(QStringLiteral("custom.png"));
        QImage image(16, 16, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QVERIFY(image.save(imagePath));

        // Registration can happen later through either the eager /emoji load or
        // CustomEmojiService. The existing post/widget must adopt it in place.
        account.emojiRegistry().addCustomEmoji(customName, imagePath);

        QVERIFY(account.emojiRegistry().resolveByName(customName));
        customReaction = post.reactions.find(customName);
        QVERIFY(customReaction != post.reactions.end());
        QCOMPARE(customReaction->second, BackendPostReaction {userId});
        QVERIFY(post.hasReaction(userId, customName));

        QApplication::processEvents();
        list = widget.findChild<PostReactionList*>();
        secondList = secondWidget.findChild<PostReactionList*>();
        QVERIFY(list);
        QVERIFY(secondList);
        QCOMPARE(list->findChildren<PostReaction*>().size(), 2);
        QCOMPARE(secondList->findChildren<PostReaction*>().size(), 2);
        const auto imageChipText = [](PostReactionList* reactionList) {
            const auto chips = reactionList->findChildren<PostReaction*>();
            for (PostReaction* chip : chips) {
                auto* emoji = chip->findChild<QLabel*>(QStringLiteral("emoji"));
                if (emoji && emoji->text().contains(QStringLiteral("<img"))) {
                    return emoji->text();
                }
            }
            return QString();
        };
        const QString firstRendered = imageChipText(list);
        const QString secondRendered = imageChipText(secondList);
        QVERIFY(!firstRendered.isEmpty());
        QVERIFY(!secondRendered.isEmpty());
        QVERIFY2(!firstRendered.contains(QStringLiteral("width=\"1\""))
                     && !firstRendered.contains(QStringLiteral("height=\"1\"")),
                 qPrintable(firstRendered));
        QVERIFY2(!secondRendered.contains(QStringLiteral("width=\"1\""))
                     && !secondRendered.contains(QStringLiteral("height=\"1\"")),
                 qPrintable(secondRendered));
    }

    void largeCustomReactionUsesSmoothedImageSource()
    {
        Storage storage;
        EmojiRegistry registry;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QImage image(64, 64, QImage::Format_ARGB32);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                const int shade = (x % 2 == 0) ? 0 : 255;
                image.setPixelColor(x, y, QColor(shade, shade, shade));
            }
        }
        const QString source = directory.filePath(QStringLiteral("jagged.png"));
        QVERIFY(image.save(source, "PNG"));
        const QString name = QStringLiteral("smoothed_reaction_test");
        registry.addCustomEmoji(name, source);
        const auto presentation = registry.resolveByName(name);
        QVERIFY(presentation);

        PostReaction chip(storage, registry, name, presentation->unicodeString,
                          BackendPostReaction {}, nullptr);
        const QLabel* label = chip.findChild<QLabel*>(QStringLiteral("emoji"));
        QVERIFY(label);

        // The reaction chip must use the smoothed PNG, not ask QLabel to
        // downsample the original 64px custom image itself.
        const QRegularExpression sourceExpression(
            QStringLiteral("src=\"([^\"]+)\""));
        const auto match = sourceExpression.match(label->text());
        QVERIFY(match.hasMatch());
        const QString rasterPath = QUrl(match.captured(1)).toLocalFile();
        QVERIFY(!rasterPath.isEmpty());
        QVERIFY(rasterPath != source);
        const QImage reduced(rasterPath);
        QVERIFY(!reduced.isNull());
        const int center = reduced.pixelColor(
            reduced.width() / 2, reduced.height() / 2).red();
        QVERIFY(center > 20 && center < 235);
    }

    void customReactionCanBeRemovedBeforeRegistration()
    {
        Storage storage;
        const QString userId = QStringLiteral("gggggggggggggggggggggggggg");
        const QString customName =
            QStringLiteral("matterleast_pending_reaction_remove_test");
        QVERIFY(!EmojiInfo::resolveBuiltInByName(customName));

        BackendPost post(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("hhhhhhhhhhhhhhhhhhhhhhhhhh")},
                {QStringLiteral("channel_id"), QStringLiteral("iiiiiiiiiiiiiiiiiiiiiiiiii")},
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("create_at"), 1},
            },
            storage);

        post.addReaction(userId, customName);
        QVERIFY(post.hasReaction(userId, customName));
        QVERIFY(post.reactions.find(customName) != post.reactions.end());

        post.removeReaction(userId, customName);
        QVERIFY(!post.hasReaction(userId, customName));
        QVERIFY(post.reactions.find(customName) == post.reactions.end());
    }

    void liveReactionUpdateCommitsPostGeometry()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        Storage& storage = backend.getStorage();

        const QString userId = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa");
        BackendUser* user = storage.addUser(
            QJsonObject {
                {QStringLiteral("id"), userId},
                {QStringLiteral("username"), QStringLiteral("alice")},
                {QStringLiteral("first_name"), QStringLiteral("Alice")},
            },
            true);
        QVERIFY(user);
        user->isLoginUser = true;

        auto postOwner = std::make_shared<BackendPost>(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb")},
                {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("message"), QStringLiteral("hello")},
            },
            storage);
        auto& post = *postOwner;

        PostWidget widget(account, post, nullptr, nullptr);
        widget.resize(480, widget.sizeHint().height());
        widget.show();
        QApplication::processEvents();
        const int before = widget.sizeHint().height();

        QSignalSpy dimensions(&widget, &PostWidget::dimensionsChanged);
        post.addReaction(userId, QStringLiteral("eyes"));
        widget.updateReactions();

        QTRY_VERIFY_WITH_TIMEOUT(dimensions.count() > 0, 1000);
        QTRY_VERIFY_WITH_TIMEOUT(widget.sizeHint().height() > before, 1000);

        // PostWidget publishes size hints; its LongList owner owns the physical
        // top-level row rect. Apply the owner's geometry commit before checking
        // that the reaction child is contained.
        widget.resize(widget.width(), widget.sizeHint().height());
        QApplication::processEvents();

        auto* list = widget.findChild<PostReactionList*>();
        QVERIFY(list);
        QVERIFY(list->height() >= list->minimumSizeHint().height());
        QVERIFY(widget.rect().contains(
            list->mapTo(&widget, list->rect().bottomRight())));
    }

    void secondChipIsOneClickableHitTarget()
    {
        Storage storage;
        EmojiRegistry registry;
        PostReactionList list(storage, registry);
        list.addReaction(QStringLiteral("thumbsup"), QString::fromUtf8("👍"),
                         BackendPostReaction {QStringLiteral("Alice")});
        list.addReaction(QStringLiteral("eyes"), QString::fromUtf8("👀"),
                         BackendPostReaction {QStringLiteral("Bob")});
        list.resize(220, 32);
        list.show();
        QVERIFY(QTest::qWaitForWindowExposed(&list));
        QApplication::processEvents();

        auto chips = list.findChildren<PostReaction*>();
        QCOMPARE(chips.size(), 2);
        std::sort(chips.begin(), chips.end(), [](PostReaction* lhs, PostReaction* rhs) {
            return lhs->mapToGlobal(QPoint()).x() < rhs->mapToGlobal(QPoint()).x();
        });
        PostReaction* second = chips.at(1);
        const QPoint globalCenter = second->mapToGlobal(second->rect().center());
        QWidget* hit = QApplication::widgetAt(globalCenter);
        QCOMPARE(hit, static_cast<QWidget*>(second));

        QSignalSpy spy(&list, &PostReactionList::reactionClicked);
        QTest::mouseClick(hit, Qt::LeftButton);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toString(), QStringLiteral("eyes"));
    }
};

QTEST_MAIN(PostReactionInteractionTest)
#include "PostReactionInteractionTest.moc"
