#include <QtTest>

#include <QFrame>
#include <QFontMetrics>
#include <QtMath>
#include <QHBoxLayout>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QJsonArray>
#include <QLocale>
#include <QPalette>
#include <QPushButton>
#include <QSizePolicy>
#include <QScopeGuard>

#include "Settings.h"
#include "options/MLOptions.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendChannel.h"
#include "backend/Account.h"
#include "backend/emoji/EmojiRegistry.h"
#include "post-collection/PostCollectionView.h"
#include "chat-area/post/PostAuthorRunPolicy.h"
#include "chat-area/post/PostTimestampPresentation.h"
#include "chat-area/post/PostDateBoundaryPresentation.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/post/MessageContentWidget.h"
#include "chat-area/post/attachments/PostPoll.h"
#include "backend/types/BackendPoll.h"
#include "chat-area/PostListWidget.h"
#include "AccountTestSession.h"

using namespace Mattermost;

namespace {

BackendPost makePost(Storage& storage,
                     const QString& id,
                     const QString& userId,
                     qint64 createAt,
                     const QString& rootId = {},
                     const QString& type = {})
{
    return BackendPost(
        QJsonObject {
            {QStringLiteral("id"), id},
            {QStringLiteral("channel_id"),
             QStringLiteral("cccccccccccccccccccccccccc")},
            {QStringLiteral("user_id"), userId},
            {QStringLiteral("create_at"), static_cast<double>(createAt)},
            {QStringLiteral("root_id"), rootId},
            {QStringLiteral("type"), type},
            {QStringLiteral("message"), QStringLiteral("message")},
        },
        storage);
}

qint64 localMs(const QDate& date, const QTime& time)
{
    return QDateTime(date, time).toMSecsSinceEpoch();
}

} // namespace

class PostAuthorGroupingTest : public QObject
{
    Q_OBJECT

private slots:
    void compatibleConsecutivePostsContinueRun()
    {
        Storage storage;
        const qint64 firstTime =
            localMs(QDate(2026, 9, 29), QTime(10, 0));
        auto first = makePost(
            storage, QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"), firstTime);
        auto second = makePost(
            storage, QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            firstTime + 60 * 1000);

        QVERIFY(PostAuthorRunPolicy::continues(first, second));
    }

    void fiveMinuteWindowMatchesOfficialClient()
    {
        Storage storage;
        const qint64 base =
            localMs(QDate(2026, 9, 29), QTime(10, 0));
        const QString author =
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu");
        auto first = makePost(
            storage, QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"),
            author, base);

        auto exactlyFiveMinutes = makePost(
            storage, QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb"),
            author, base + 5 * 60 * 1000);
        QVERIFY(PostAuthorRunPolicy::continues(first, exactlyFiveMinutes));

        auto beyondFiveMinutes = makePost(
            storage, QStringLiteral("cccccccccccccccccccccccccc"),
            author, base + 5 * 60 * 1000 + 1);
        QVERIFY(!PostAuthorRunPolicy::continues(first, beyondFiveMinutes));
    }

    void timestampPresentationMatchesMattermostContexts()
    {
        const QLocale locale(QStringLiteral("be_BY"));
        const qint64 now =
            localMs(QDate(2026, 9, 29), QTime(20, 0));

        QCOMPARE(
            PostTimestampPresentation::absoluteTime(now, locale),
            locale.toString(QTime(20, 0), QLocale::ShortFormat));

        QCOMPARE(
            PostTimestampPresentation::threadRelativeTime(
                now - 30 * 1000, now, locale),
            QStringLiteral("now"));
        QCOMPARE(
            PostTimestampPresentation::threadRelativeTime(
                now - 5 * 60 * 1000, now, locale),
            QStringLiteral("5 minutes ago"));
        QCOMPARE(
            PostTimestampPresentation::threadRelativeTime(
                now - 2 * 60 * 60 * 1000, now, locale),
            QStringLiteral("2 hours ago"));
        QCOMPARE(
            PostTimestampPresentation::threadRelativeTime(
                now - 2 * 24 * 60 * 60 * 1000, now, locale),
            QStringLiteral("2 days ago"));
    }

    void fullTimestampContainsOnlyLocalDateAndTime()
    {
        const QLocale ru(QStringLiteral("ru_RU"));
        const QDate date(2026, 9, 30);
        const QTime time(12, 47, 18);
        const qint64 stamp = localMs(date, time);
        const QString formatted =
            PostTimestampPresentation::fullTimestamp(stamp, ru);
        QCOMPARE(formatted,
                 ru.toString(date, QLocale::ShortFormat)
                     + QStringLiteral(" ")
                     + ru.toString(time, QLocale::ShortFormat));
        QVERIFY(!formatted.contains(QStringLiteral("среда"),
                                     Qt::CaseInsensitive));
        QVERIFY(!formatted.contains(QStringLiteral("Москва"),
                                     Qt::CaseInsensitive));
        // A locale with 12-hour clocks must still use its local conventions.
        const QLocale us(QStringLiteral("en_US"));
        QCOMPARE(PostTimestampPresentation::fullTimestamp(stamp, us),
                 us.toString(date, QLocale::ShortFormat)
                     + QStringLiteral(" ")
                     + us.toString(time, QLocale::ShortFormat));
    }

    void dateBoundaryUsesLocalCalendarAndIsResilientToSparseHistory()
    {
        Storage storage;
        const auto first = makePost(storage, QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"),
            QStringLiteral("user"),
            localMs(QDate(2026, 11, 3), QTime(23, 59)));
        const auto sameDay = makePost(storage, QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb"),
            QStringLiteral("user"),
            localMs(QDate(2026, 11, 3), QTime(23, 59, 30)));
        const auto nextDay = makePost(storage, QStringLiteral("cccccccccccccccccccccccccc"),
            QStringLiteral("user"),
            localMs(QDate(2026, 11, 4), QTime(0, 1)));
        const QDate firstDay(2026, 11, 3);
        const QDate secondDay(2026, 11, 4);
        QCOMPARE(PostDateBoundaryPresentation::boundaryDate(first, nullptr, true),
                 firstDay);
        QVERIFY(!PostDateBoundaryPresentation::boundaryDate(
            sameDay, &first, false).isValid());
        QCOMPARE(PostDateBoundaryPresentation::boundaryDate(
            nextDay, &sameDay, false), secondDay);
        // A sparse page cannot prove a date change yet.
        QVERIFY(!PostDateBoundaryPresentation::boundaryDate(
            nextDay, nullptr, false).isValid());
        const QLocale locale(QStringLiteral("be_BY"));
        QCOMPARE(PostDateBoundaryPresentation::label(secondDay, locale),
                 locale.toString(secondDay, QLocale::ShortFormat));
    }

    void collectionUsesVisibleRegionalFullTimestamp()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        const qint64 timestamp = localMs(QDate(2026, 11, 4), QTime(9, 45));
        auto postOwner = std::make_shared<BackendPost>(makePost(backend.getStorage(), QStringLiteral("tttttttttttttttttttttttttt"),
                             QStringLiteral("user"), timestamp));
        auto& post = *postOwner;
        PostWidget widget(account, post, nullptr, nullptr);
        auto* label = widget.findChild<QLabel*>(QStringLiteral("time"));
        QVERIFY(label);
        const QLocale locale = QLocale::system();
        const QString full = PostTimestampPresentation::fullTimestamp(
            timestamp, locale);
        QCOMPARE(label->text(), PostTimestampPresentation::absoluteTime(
            timestamp, locale));
        widget.setShowFullTimestamp(true);
        QVERIFY(label->wordWrap());
        QCOMPARE(label->text(), full);
        QCOMPARE(label->toolTip(), full);
        widget.setShowFullTimestamp(false);
        QVERIFY(!label->wordWrap());
        QCOMPARE(label->text(), PostTimestampPresentation::absoluteTime(
            timestamp, locale));
    }

    void dayDividerIsPresentationOnlyAndCanBeReclassified()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(backend.getStorage(), QStringLiteral("dddddddddddddddddddddddddd"),
                             QStringLiteral("user"),
                             localMs(QDate(2026, 11, 4), QTime(12, 0))));
        auto& post = *postOwner;
        PostWidget widget(account, post, nullptr, nullptr);
        // Ordinary rows must not eagerly allocate hidden separator widgets.
        QVERIFY(!widget.findChild<QWidget*>(
            QStringLiteral("postDayBoundary")));
        const int originalHeight = widget.sizeHint().height();
        QSignalSpy changed(&widget, &PostWidget::dimensionsChanged);
        widget.setDayBoundary(QDate(2026, 11, 4));
        auto* divider = widget.findChild<QWidget*>(
            QStringLiteral("postDayBoundary"));
        auto* label = widget.findChild<QLabel*>(
            QStringLiteral("postDayBoundaryLabel"));
        QVERIFY(divider);
        QVERIFY(label);
        QVERIFY(!divider->isHidden());
        QCOMPARE(label->text(), PostDateBoundaryPresentation::label(
            QDate(2026, 11, 4)));
        QVERIFY(widget.sizeHint().height() > originalHeight);
        QCOMPARE(changed.count(), 1);
        widget.setDayBoundary(QDate(2026, 11, 4));
        QCOMPARE(changed.count(), 1);
        widget.setDayBoundary({});
        QVERIFY(divider->isHidden());
        QCOMPARE(changed.count(), 2);
        QCOMPARE(widget.sizeHint().height(), originalHeight);
    }

    void dateDividerCaptionFollowsLightAndDarkPalettes()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("zzzzzzzzzzzzzzzzzzzzzzzzzz"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 11, 4), QTime(13, 0))));
        auto& post = *postOwner;
        PostWidget widget(account, post, nullptr, nullptr);

        // A dark theme can define Mid as black even though its text is light.
        QPalette dark = widget.palette();
        dark.setColor(QPalette::WindowText, QColor(235, 236, 239));
        dark.setColor(QPalette::Mid, QColor(0, 0, 0));
        widget.setPalette(dark);
        widget.setDayBoundary(QDate(2026, 11, 4));
        auto* caption = widget.findChild<QLabel*>(
            QStringLiteral("postDayBoundaryLabel"));
        QVERIFY(caption);
        QCOMPARE(caption->foregroundRole(), QPalette::WindowText);
        QCOMPARE(caption->palette().color(QPalette::WindowText).rgb(),
                 QColor(235, 236, 239).rgb());

        // Changing theme while a materialized post remains visible must
        // update its caption without rematerializing the post.
        QPalette light = widget.palette();
        light.setColor(QPalette::WindowText, QColor(34, 35, 38));
        light.setColor(QPalette::Mid, QColor(250, 250, 250));
        widget.setPalette(light);
        QCOMPARE(caption->palette().color(QPalette::WindowText).rgb(),
                 QColor(34, 35, 38).rgb());
    }

    void meaningfulBoundariesBreakRun()
    {
        Storage storage;
        const qint64 late =
            localMs(QDate(2026, 9, 29), QTime(23, 59));
        const QString author =
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu");

        auto base = makePost(
            storage, QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"),
            author, late);

        auto otherAuthor = makePost(
            storage, QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb"),
            QStringLiteral("vvvvvvvvvvvvvvvvvvvvvvvvvv"), late + 1);
        QVERIFY(!PostAuthorRunPolicy::continues(base, otherAuthor));

        auto nextDay = makePost(
            storage, QStringLiteral("cccccccccccccccccccccccccc"),
            author,
            localMs(QDate(2026, 9, 30), QTime(0, 1)));
        QVERIFY(!PostAuthorRunPolicy::continues(base, nextDay));

        auto threadReply = makePost(
            storage, QStringLiteral("dddddddddddddddddddddddddd"),
            author, late + 1000,
            QStringLiteral("rrrrrrrrrrrrrrrrrrrrrrrrrr"));
        QVERIFY(!PostAuthorRunPolicy::continues(base, threadReply));

        auto systemPost = makePost(
            storage, QStringLiteral("eeeeeeeeeeeeeeeeeeeeeeeeee"),
            author, late + 1000, {},
            QStringLiteral("system_join_channel"));
        QVERIFY(!PostAuthorRunPolicy::continues(base, systemPost));

        auto deleted = makePost(
            storage, QStringLiteral("ffffffffffffffffffffffffff"),
            author, late + 1000);
        deleted.isDeleted = true;
        QVERIFY(!PostAuthorRunPolicy::continues(base, deleted));
    }

    void authorUsesSameSizeAsConfiguredChatFont()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(),
            QStringLiteral("pppppppppppppppppppppppppp"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 9, 29), QTime(12, 0))));
        auto& post = *postOwner;
        PostWidget widget(account, post, nullptr, nullptr);
        auto* author = widget.findChild<QLabel*>(QStringLiteral("authorName"));
        QVERIFY(author);

        const QString configured = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString())->value().toString();
        QFont expected;
        if (configured.isEmpty() || !expected.fromString(configured)) {
            expected = QApplication::font();
        }
        QCOMPARE(author->font().pointSizeF(), expected.pointSizeF());
        QVERIFY(author->font().bold());
        QVERIFY(author->maximumHeight() > author->fontMetrics().height());
    }

    void pollOptionsFitNarrowMessages()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = theme->value();
        const auto restore = qScopeGuard([&] { theme->setValue(saved); });
        theme->setValue(QStringLiteral("bubble"));
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto post = std::make_shared<BackendPost>(makePost(
            backend.getStorage(), QStringLiteral("poll"), QStringLiteral("author"), 1000));
        const auto longText = QStringLiteral("A long answer that needs to wrap inside a narrow message bubble, without losing its beginning or end.");
        post->poll = std::make_unique<BackendPoll>(QStringLiteral("poll"), QJsonObject{
            {"title", "Question"}, {"text", "**Poll Settings:** anonymous, progress\n**Total votes:** 19"},
            {"actions", QJsonArray{
                QJsonObject{{"id", "vote0"}, {"name", "Short answer"}},
                QJsonObject{{"id", "vote1"}, {"name", longText}}}}});
        PostWidget row(account, *post, nullptr, nullptr);
        auto* card = row.findChild<PostPoll*>();
        QVERIFY(card);
        const auto buttons = card->findChildren<QPushButton*>();
        QCOMPARE(buttons.size(), 2);
        auto* button = buttons.at(1);
        QCOMPARE(button->text(), longText);
        QVERIFY(button->minimumSizeHint().width() < 180);
        row.resize(300, 400);
        row.show();
        QTRY_VERIFY(button->width() <= card->width());
        QTRY_VERIFY(button->height() > buttons.at(0)->height());
        const int narrowHeight = button->height();

        // Measure the complete row just as LongList does, not a standalone
        // button with an arbitrary amount of vertical space.
        const auto rowHeight = [&] {
            row.layout()->activate();
            return qMax(row.heightForWidth(row.width()),
                qMax(row.sizeHint().height(), row.minimumSizeHint().height()));
        };
        QTRY_VERIFY(rowHeight() < 30 * row.fontMetrics().lineSpacing());
        row.resize(1000, 400);
        QTRY_VERIFY(button->height() < narrowHeight);
        QTRY_VERIFY(rowHeight() < 20 * row.fontMetrics().lineSpacing());
        const int wideHeight = button->height();
        auto font = button->font();
        font.setPointSize(20);
        button->setFont(font);
        QTRY_VERIFY(button->height() > wideHeight);
    }

    void desktopChatThemeRearrangesExistingMessage()
    {
        auto* option = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(saved); });
        option->setValue(QStringLiteral("modern"));
        auto* fontOption = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        const auto savedFont = fontOption->value();
        const auto restoreFont = qScopeGuard([&] { fontOption->setValue(savedFont); });
        auto font = QApplication::font();
        font.setBold(false);
        font.setPointSize(10);
        fontOption->setValue(font.toString());
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QString ownId = QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu");
        backend.getStorage().addUser(QJsonObject{
            {QStringLiteral("id"), ownId},
            {QStringLiteral("username"), QStringLiteral("me")}}, true);
        auto owner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(), QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"),
            ownId, localMs(QDate(2026, 11, 4), QTime(13, 0))));
        auto remote = std::make_shared<BackendPost>(makePost(
            backend.getStorage(), QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb"),
            QStringLiteral("vvvvvvvvvvvvvvvvvvvvvvvvvv"),
            localMs(QDate(2026, 11, 4), QTime(13, 1))));
        PostWidget outgoing(account, *owner, nullptr, nullptr);
        PostWidget incoming(account, *remote, nullptr, nullptr);
        outgoing.setLayoutDirection(Qt::LeftToRight);
        incoming.setLayoutDirection(Qt::LeftToRight);
        const int threshold = 2 * (MessageContentWidget::bubbleTextWidth(font) + 20);
        outgoing.resize(threshold, 140);
        incoming.resize(threshold, 140);
        outgoing.show();
        incoming.show();
        outgoing.setAuthorRunContinuation(true);
        auto* outBody = outgoing.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* inBody = incoming.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* outAvatar = outgoing.findChild<QWidget*>(QStringLiteral("authorAvatar"));
        auto* inAvatar = incoming.findChild<QWidget*>(QStringLiteral("authorAvatar"));
        QVERIFY(outBody && inBody && outAvatar && inAvatar);
        QVERIFY(outgoing.authorRunContinuation());

        option->setValue(QStringLiteral("bubble"));
        QTRY_VERIFY(outBody->geometry().right() < outAvatar->geometry().left());
        QTRY_VERIFY(inAvatar->geometry().right() < inBody->geometry().left());
        QVERIFY(!outgoing.authorRunContinuation());
        QVERIFY(outBody->width() < outgoing.width() / 2);
        QVERIFY(inBody->width() < incoming.width() / 2);
        outgoing.resize(threshold + 1, 140);
        incoming.resize(threshold + 1, 140);
        QTRY_VERIFY(outAvatar->geometry().right() < outBody->geometry().left());
        QTRY_COMPARE(outAvatar->x(), inAvatar->x());

        // A larger chat font increases the threshold without resizing the row.
        font.setPointSize(16);
        fontOption->setValue(font.toString());
        QTRY_VERIFY(outBody->geometry().right() < outAvatar->geometry().left());
        font.setPointSize(10);
        fontOption->setValue(font.toString());
        QTRY_VERIFY(outAvatar->geometry().right() < outBody->geometry().left());

        outgoing.setLayoutDirection(Qt::RightToLeft);
        incoming.setLayoutDirection(Qt::RightToLeft);
        QTRY_VERIFY(outBody->geometry().right() < outAvatar->geometry().left());
        QTRY_COMPARE(outAvatar->x(), inAvatar->x());
        outgoing.resize(threshold, 140);
        incoming.resize(threshold, 140);
        QTRY_VERIFY(outAvatar->geometry().right() < outBody->geometry().left());
        QTRY_VERIFY(inBody->geometry().right() < inAvatar->geometry().left());
        outgoing.setLayoutDirection(Qt::LeftToRight);
        incoming.setLayoutDirection(Qt::LeftToRight);
        QTRY_VERIFY(outBody->geometry().right() < outAvatar->geometry().left());
        outgoing.resize(300, 140);
        QTRY_VERIFY(outAvatar->geometry().right() < outgoing.width());

        option->setValue(QStringLiteral("modern"));
        QTRY_VERIFY(outAvatar->geometry().right() < outBody->geometry().left());
        QVERIFY(outgoing.authorRunContinuation());
        QCOMPARE(outgoing.findChild<QWidget*>(QStringLiteral("postBody")), outBody);
        QCOMPARE(outBody->maximumWidth(), QWIDGETSIZE_MAX);

        class HoverProbe : public PostListWidget {
        public:
            using PostListWidget::hoverHighlightOverlayColor;
        protected:
            QWidget* createItemWidget(int) override { return nullptr; }
        } list;
        QVERIFY(list.hoverHighlightOverlayColor().alpha() > 0);
        option->setValue(QStringLiteral("bubble"));
        QCOMPARE(list.hoverHighlightOverlayColor().alpha(), 0);

        auto bot = std::make_shared<BackendPost>(makePost(
            backend.getStorage(), QStringLiteral("cccccccccccccccccccccccccc"),
            QStringLiteral("bot"), localMs(QDate(2026, 11, 4), QTime(13, 2))));
        bot->message.clear();
        bot->props = QJsonObject{{QStringLiteral("attachments"), QJsonArray{
            QJsonObject{{QStringLiteral("text"), QStringLiteral(
                "Merge request is ready, please take a look. You are listed as a reviewer.")}}
        }}};
        PostWidget botWidget(account, *bot, nullptr, nullptr);
        botWidget.resize(1000, 200);
        botWidget.show();
        auto* botBody = botWidget.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(botBody);
        const auto cardName = QStringLiteral("mattermostStructuredPostContent");
        QTRY_COMPARE(botWidget.findChildren<QWidget*>(cardName).size(), 1);
        auto* author = botWidget.findChild<QLabel*>(QStringLiteral("authorName"));
        QVERIFY(author);
        font.setBold(false);
        font.setPointSize(10);
        fontOption->setValue(font.toString());
        const int padding = botBody->layout()->contentsMargins().left()
            + botBody->layout()->contentsMargins().right();
        const auto expectedWidth = [&] {
            return qCeil(QFontMetricsF(font).averageCharWidth() * 60) + padding;
        };
        QTRY_COMPARE(botBody->maximumWidth(), expectedWidth());
        const int smallWidth = botBody->maximumWidth();
        font.setPointSize(16);
        fontOption->setValue(font.toString());
        QTRY_COMPARE(botBody->maximumWidth(), expectedWidth());
        QVERIFY(botBody->maximumWidth() > smallWidth);
        botWidget.resize(260, 200);
        QTRY_VERIFY(botBody->maximumWidth() <= 260 * 85 / 100);
        // Rebuilding on palette changes must not accumulate old card widgets
        // after they were reparented into the body by the new layout.
        QPalette palette = botWidget.palette();
        palette.setColor(QPalette::Window, QColor("#334455"));
        botWidget.setPalette(palette);
        QTRY_COMPARE(botWidget.findChildren<QWidget*>(cardName).size(), 1);
    }

    void pendingContinuationSpinnerDoesNotChangeRowHeight()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(),
            QStringLiteral("pppppppppppppppppppppppppp"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 9, 29), QTime(12, 5))));
        auto& post = *postOwner;

        PostWidget pending(account, post, nullptr, nullptr,
                           PostWidget::PresentationMode::Pending);
        PostWidget delivered(account, post, nullptr, nullptr);
        auto* indicator = pending.findChild<QWidget*>(
            QStringLiteral("pendingDeliveryIndicator"));
        auto* header = pending.findChild<QHBoxLayout*>(
            QStringLiteral("horizontalLayout"));
        QVERIFY(indicator);
        QVERIFY(header);
        QVERIFY(header->indexOf(indicator) >= 0);

        pending.setAuthorRunContinuation(true);
        delivered.setAuthorRunContinuation(true);
        pending.resize(560, 150);
        delivered.resize(560, 150);
        pending.show();
        delivered.show();
        for (int i = 0; i < 4; ++i) {
            QApplication::processEvents();
        }
        QVERIFY(indicator->isVisible());
        QCOMPARE(indicator->parentWidget(), &pending);
        QCOMPARE(header->indexOf(indicator), -1);
        QCOMPARE(pending.sizeHint().height(), delivered.sizeHint().height());

        // If the source removes a preceding post, the same pending widget
        // must restore its ordinary author-header indicator without recreation.
        pending.setAuthorRunContinuation(false);
        QVERIFY(header->indexOf(indicator) >= 0);
        QVERIFY(indicator->isVisible());
    }

    void avatarToTextGapMatchesLeftInset()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(),
            QStringLiteral("avatarspacingtestpost000001"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 11, 4), QTime(12, 0))));
        auto& post = *postOwner;
        PostWidget widget(account, post, nullptr, nullptr);
        auto* row = widget.findChild<QHBoxLayout*>(
            QStringLiteral("horizontalLayout_2"));
        auto* avatar = widget.findChild<QWidget*>(
            QStringLiteral("authorAvatar"));
        auto* author = widget.findChild<QLabel*>(
            QStringLiteral("authorName"));
        QVERIFY(row);
        QVERIFY(avatar);
        QVERIFY(author);
        const int leftInset = row->contentsMargins().left();
        QVERIFY(leftInset > 0);
        QCOMPARE(row->spacing(), leftInset);

        widget.resize(700, 180);
        widget.show();
        QCoreApplication::processEvents();
        const auto visibleGap = [&] {
            return author->mapTo(&widget, QPoint(0, 0)).x()
                - avatar->mapTo(&widget, QPoint(0, 0)).x()
                - avatar->width();
        };
        QCOMPARE(visibleGap(), leftInset);

        // A day separator wraps this very same row, without changing its
        // horizontal geometry or the alignment of continuation messages.
        widget.setDayBoundary(QDate(2026, 11, 4));
        QCoreApplication::processEvents();
        QCOMPARE(visibleGap(), leftInset);
        widget.setAuthorRunContinuation(true);
        QCoreApplication::processEvents();
        QCOMPARE(row->spacing(), leftInset);
        widget.setAuthorRunContinuation(false);
        QCoreApplication::processEvents();
        QCOMPARE(visibleGap(), leftInset);
    }

    void widgetCanMutateBetweenHeadAndContinuation()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(),
            QStringLiteral("gggggggggggggggggggggggggg"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 9, 29), QTime(12, 0))));
        auto& post = *postOwner;

        PostWidget widget(account, post, nullptr, nullptr);
        auto* avatar = widget.findChild<QWidget*>(
            QStringLiteral("authorAvatar"));
        auto* authorName = widget.findChild<QLabel*>(
            QStringLiteral("authorName"));
        auto* time = widget.findChild<QLabel*>(QStringLiteral("time"));
        QVERIFY(avatar);
        QVERIFY(authorName);
        QVERIFY(time);

        const QDateTime postTime =
            QDateTime::fromMSecsSinceEpoch(post.create_at);
        const QLocale locale = QLocale::system();
        QCOMPARE(time->text(),
                 locale.toString(postTime.time(), QLocale::ShortFormat));
        QCOMPARE(time->toolTip(),
                 locale.toString(postTime.date(), QLocale::ShortFormat)
                     + QStringLiteral(" ")
                     + locale.toString(postTime.time(), QLocale::ShortFormat));

        QVERIFY(!widget.authorRunContinuation());
        QCOMPARE(avatar->minimumHeight(), 48);
        QCOMPARE(avatar->maximumHeight(), 48);
        QVERIFY(!authorName->isHidden());
        QVERIFY(!time->isHidden());
        QCOMPARE(time->sizePolicy().horizontalPolicy(), QSizePolicy::Maximum);
        QVERIFY(time->alignment() & Qt::AlignLeft);
        QVERIFY(time->font().pointSizeF() <= authorName->font().pointSizeF());
        QVERIFY(!time->font().bold());
        QVERIFY(time->palette().color(QPalette::WindowText).alphaF() > 0.70);
        QVERIFY(time->palette().color(QPalette::WindowText).alphaF() < 0.75);

        widget.setAuthorRunContinuation(true);
        QVERIFY(widget.authorRunContinuation());
        QCOMPARE(avatar->minimumWidth(), 48);
        QCOMPARE(avatar->maximumWidth(), 48);
        QCOMPARE(avatar->minimumHeight(), 0);
        QCOMPARE(avatar->maximumHeight(), 0);
        QVERIFY(authorName->isHidden());
        QVERIFY(time->isHidden());

        // Removal/filtering/loading can make the same surviving post a run head
        // again. The transition must restore presentation in-place.
        widget.setAuthorRunContinuation(false);
        QVERIFY(!widget.authorRunContinuation());
        QCOMPARE(avatar->minimumHeight(), 48);
        QCOMPARE(avatar->maximumHeight(), 48);
        QVERIFY(!authorName->isHidden());
        QVERIFY(!time->isHidden());

        auto* hoverActions =
            widget.findChild<QFrame*>(QStringLiteral("postHoverActions"));
        QVERIFY(hoverActions);
        QCOMPARE(hoverActions->palette().color(QPalette::Window),
                 widget.palette().color(QPalette::Base));
        auto* hoverOpacity =
            qobject_cast<QGraphicsOpacityEffect*>(hoverActions->graphicsEffect());
        QVERIFY(hoverOpacity);

        widget.setHovered(true, true);
        QVERIFY(!hoverActions->isHidden());
        QCOMPARE(hoverOpacity->opacity(), 1.0);

        widget.setHovered(false, true);
        QVERIFY(hoverActions->isHidden());
        QCOMPARE(hoverOpacity->opacity(), 0.0);
    }

    void expandedQuickBarKeepsReactionButtonStableThroughClick()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(),
            QStringLiteral("iiiiiiiiiiiiiiiiiiiiiiiiii"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 9, 29), QTime(12, 15))));
        auto& post = *postOwner;

        PostWidget widget(account, post, nullptr, nullptr);
        widget.resize(640, 180);
        widget.show();
        widget.setHovered(true, true);
        QApplication::processEvents();

        auto* hoverActions =
            widget.findChild<QFrame*>(QStringLiteral("postHoverActions"));
        auto* quickSlot =
            widget.findChild<QWidget*>(QStringLiteral("reactionQuickBarSlot"));
        QVERIFY(hoverActions);
        QVERIFY(quickSlot);

        QPushButton* reactionButton = nullptr;
        for (QPushButton* button : hoverActions->findChildren<QPushButton*>()) {
            if (button->property("matterleastPostOwner").value<QObject*>() == &widget) {
                reactionButton = button;
                break;
            }
        }
        QVERIFY(reactionButton);

        QEvent enterReaction(QEvent::Enter);
        QCoreApplication::sendEvent(reactionButton, &enterReaction);
        QTRY_VERIFY(quickSlot->maximumWidth() > 0);
        const int expandedSlotWidth = quickSlot->maximumWidth();
        const int expandedToolbarWidth = hoverActions->width();

        // Avoid opening the real chooser in this regression test; we only need
        // QAbstractButton's click contract while the inline extension is open.
        QObject::disconnect(reactionButton, nullptr, &widget, nullptr);
        QSignalSpy clicked(reactionButton, &QPushButton::clicked);

        QTest::mousePress(reactionButton, Qt::LeftButton);
        // The old regression collapsed/moved the toolbar on press, before the
        // button could process its release, which could suppress clicked().
        QCOMPARE(quickSlot->maximumWidth(), expandedSlotWidth);

        QTest::mouseRelease(reactionButton, Qt::LeftButton);
        QCOMPARE(clicked.count(), 1);
        QTRY_COMPARE(quickSlot->maximumWidth(), 0);
        QTRY_VERIFY(hoverActions->width() < expandedToolbarWidth);
    }

    void pinnedCollectionKeepsSnapshotAliveDuringRefresh()
    {
        SingleAccountTestSession fixture(QStringLiteral("pinned-post-lifetime"));
        auto& [manager, account, session, backend] = fixture;
        auto& storage = backend.getStorage();
        storage.addUser(QJsonObject{{"id", "user"}, {"username", "tester"}}, true);
        auto* channel = storage.addGroupChannel(
            QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        const QString id = QStringLiteral("pinned-post");
        const QJsonObject raw{{"id", id}, {"channel_id", channel->id},
                              {"user_id", "user"}, {"message", "Pinned"},
                              {"create_at", 1000}, {"is_pinned", true}};
        channel->addPinnedPosts(QJsonArray{id}, QJsonObject{{id, raw}});
        QCOMPARE(channel->pinnedPosts.size(), std::size_t(1));
        std::weak_ptr<BackendPost> weak = channel->pinnedPosts.front();

        PostCollectionView collection(account, PostCollectionView::Mode::Pinned);
        collection.resize(640, 480);
        collection.show();
        collection.activatePinned(*channel);
        QTRY_VERIFY(collection.findChild<PostWidget*>());
        QPointer<PostWidget> row(collection.findChild<PostWidget*>());
        QCOMPARE(&row->post, channel->pinnedPosts.front().get());

        channel->addPinnedPosts({}, {});
        QVERIFY(!weak.expired());
        collection.activatePinned(*channel);
        QVERIFY(row);
        QVERIFY(!weak.expired());
        QVERIFY(!row->presentationActive());
        // A late account-scoped emoji event may run before DeferredDelete.
        emit account.emojiRegistry().customEmojiAdded(QStringLiteral("test_custom_emoji"));
        QCOMPARE(row->post.id, id);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!row);
        QVERIFY(weak.expired());
    }

    void widgetKeepsSnapshotLeaseUntilDeferredDelete()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto snapshot = std::make_shared<BackendPost>(makePost(
            backend.getStorage(),
            QStringLiteral("hhhhhhhhhhhhhhhhhhhhhhhhhh"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 9, 29), QTime(12, 30))));
        std::weak_ptr<BackendPost> weakSnapshot = snapshot;

        auto* widget = new PostWidget(
            account, *snapshot, nullptr, nullptr,
            PostWidget::PresentationMode::Interactive);
        widget->deleteLater();
        snapshot.reset();

        // This is the collection reset window that previously produced a UAF:
        // the logical snapshot owner is gone, but Qt has not delivered the
        // PostWidget's DeferredDelete event yet.
        QVERIFY(!weakSnapshot.expired());

        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(weakSnapshot.expired());
    }
};

QTEST_MAIN(PostAuthorGroupingTest)
#include "PostAuthorGroupingTest.moc"
