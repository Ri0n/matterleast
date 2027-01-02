#include "navigation/AppNavigationService.h"
#include "backend/LocalMessageCrypto.h"
#include <algorithm>
#include <QElapsedTimer>
#include <QFile>
#include <QStandardPaths>
#include <QMenu>
#include <QTimer>
#include "ui/ContextMenus.h"
#include <QtTest>

#include <QFrame>
#include <QHBoxLayout>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QJsonArray>
#include <QLocale>
#include <QPalette>
#include <QPushButton>
#include <QSizePolicy>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QImage>
#include <QTextBrowser>
#include "ui/FocusColor.h"
#include <QToolButton>
#include "chat-area/QuotedPostPreview.h"
#include "chat-area/post/UserMentionLinkifier.h"
#include <QTextCursor>
#include "backend/AttachmentService.h"
#include "backend/types/BackendFile.h"
#include "chat-area/post/attachments/AttachedImageFile.h"

#include "Settings.h"
#include "graphics/AppearancePalette.h"
#include "options/MLOptions.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendChannel.h"
#include "backend/Account.h"
#include "backend/emoji/EmojiRegistry.h"
#include "channel-tree/SidebarTreeView.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/ThreadPostSource.h"
#include "chat-area/outgoing-post/MessageTextEditWidget.h"
#include "post-collection/PostCollectionView.h"
#include "backend/DraftService.h"
#include "navigation/ThreadNavigationOptions.h"
#include "ui/ThemeIconWidgets.h"
#include "chat-area/post/PostAuthorRunPolicy.h"
#include "chat-area/post/PostTimestampPresentation.h"
#include "chat-area/post/PostDateBoundaryPresentation.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/post/reactions/PostReaction.h"
#include "chat-area/post/attachments/PostPoll.h"
#include "backend/types/BackendPoll.h"
#include "chat-area/PostListWidget.h"
#include "AccountTestSession.h"
#include "FakeMattermostServer.h"
#include "backend/ReadReceiptService.h"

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

    void editMarkerTracksAuthoritativePostEdits()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        const auto timestamp = localMs(QDate(2026, 11, 4), QTime(9, 45));
        auto postOwner = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("eeeeeeeeeeeeeeeeeeeeeeeeee"), QStringLiteral("user"), timestamp));
        auto& post = *postOwner;
        PostWidget widget(account, post, nullptr, nullptr);
        QVERIFY(!widget.findChild<QLabel*>(QStringLiteral("postEditedIndicator")));
        post.update_at = timestamp + 1000;
        widget.setEdited(post.message);
        QVERIFY(!widget.findChild<QLabel*>(QStringLiteral("postEditedIndicator")));
        post.edit_at = timestamp + 2000;
        widget.setEdited(post.message);
        auto* marker = widget.findChild<QLabel*>(QStringLiteral("postEditedIndicator"));
        QVERIFY(marker);
        QVERIFY(!marker->isHidden());
        QVERIFY(marker->toolTip().contains(PostTimestampPresentation::fullTimestamp(post.edit_at)));
        PostWidget reopened(account, post, nullptr, nullptr);
        auto* restored = reopened.findChild<QLabel*>(QStringLiteral("postEditedIndicator"));
        QVERIFY(restored);
        QVERIFY(!restored->isHidden());
        widget.markAsDeleted();
        QVERIFY(marker->isHidden());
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

    void unreadDividerIsOutsideBubbleAndIndependentOfDate()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = theme->value();
        const auto restore = qScopeGuard([&] { theme->setValue(saved); });
        theme->setValue(QStringLiteral("bubble"));
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto owner = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("dddddddddddddddddddddddddd"), QStringLiteral("user"),
            localMs(QDate(2026, 11, 4), QTime(12, 0))));
        PostWidget widget(account, *owner, nullptr, nullptr);
        auto* body = widget.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(body);
        QVERIFY(!widget.findChild<QWidget*>(QStringLiteral("postUnreadBoundary")));
        widget.setDayBoundary(QDate(2026, 11, 4));
        const int originalHeight = widget.sizeHint().height();
        QSignalSpy changed(&widget, &PostWidget::dimensionsChanged);
        widget.setUnreadBoundary(true);
        auto* divider = widget.findChild<QWidget*>(QStringLiteral("postUnreadBoundary"));
        auto* day = widget.findChild<QWidget*>(QStringLiteral("postDayBoundary"));
        auto* caption = widget.findChild<QLabel*>(QStringLiteral("postUnreadBoundaryLabel"));
        auto* root = widget.layout();
        QVERIFY(divider && day && caption && root);
        QCOMPARE(divider->parentWidget(), &widget);
        QVERIFY(!body->isAncestorOf(divider));
        QCOMPARE(root->indexOf(day), 0);
        QCOMPARE(root->indexOf(divider), 1);
        QVERIFY(!caption->text().isEmpty());
        QVERIFY(!divider->isHidden());
        QVERIFY(widget.sizeHint().height() > originalHeight);
        QCOMPARE(changed.count(), 1);
        widget.setUnreadBoundary(true);
        QCOMPARE(changed.count(), 1);
        widget.setUnreadBoundary(false);
        QVERIFY(divider->isHidden());
        QCOMPARE(widget.sizeHint().height(), originalHeight);
        QCOMPARE(changed.count(), 2);
        widget.setUnreadBoundary(true);
        theme->setValue(QStringLiteral("modern"));
        QVERIFY(!divider->isHidden());
        QCOMPARE(root->indexOf(divider), 1);
        QVERIFY(!widget.containsDefaultClick(QPoint(2, 1)));
    }

    void existingReactionCountFollowsPalette()
    {
        Storage storage;
        EmojiRegistry registry;
        QWidget parent;
        QWidget replacementParent;
        auto colors = parent.palette();
        colors.setColor(QPalette::WindowText, QColor("#eeeeee"));
        parent.setPalette(colors);
        PostReaction reaction(storage, registry, QStringLiteral("thumbsup"),
            QStringLiteral("+"), {QStringLiteral("Alex"), QStringLiteral("Maria")}, &parent);
        parent.show();
        reaction.show();
        auto* count = reaction.findChild<QLabel*>(QStringLiteral("count"));
        QVERIFY(count);
        QCOMPARE(count->text(), QStringLiteral("2"));
        QTRY_COMPARE(count->palette().color(count->foregroundRole()).rgb(), QColor("#eeeeee").rgb());
        colors.setColor(QPalette::WindowText, QColor("#222222"));
        parent.setPalette(colors);
        QTRY_COMPARE(count->palette().color(count->foregroundRole()).rgb(), QColor("#222222").rgb());
        colors.setColor(QPalette::WindowText, QColor("#eeeeee"));
        parent.setPalette(colors);
        QTRY_COMPARE(count->palette().color(count->foregroundRole()).rgb(), QColor("#eeeeee").rgb());
        QCOMPARE(reaction.findChild<QLabel*>(QStringLiteral("count")), count);

        replacementParent.setPalette(colors);
        reaction.setParent(&replacementParent);
        replacementParent.show();
        reaction.show();
        colors.setColor(QPalette::WindowText, QColor("#222222"));
        replacementParent.setPalette(colors);
        QTRY_COMPARE(count->palette().color(count->foregroundRole()).rgb(), QColor("#222222").rgb());
        QCOMPARE(reaction.findChild<QLabel*>(QStringLiteral("count")), count);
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
        const auto originalInk = selectionColors();
        const auto restoreInk = qScopeGuard([originalInk] { selectionColors() = originalInk; });
        selectionColors() = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish")).selection;
        PostWidget widget(account, post, nullptr, nullptr);
        auto* author = widget.findChild<QLabel*>(QStringLiteral("authorName"));
        QVERIFY(author);
        QCOMPARE(author->palette().color(QPalette::WindowText), selectionColors().messageText);
        auto* clockLabel = widget.findChild<QLabel*>(QStringLiteral("time"));
        QVERIFY(clockLabel);
        QCOMPARE(clockLabel->palette().color(QPalette::WindowText), selectionColors().chatMuted);

        const QString configured = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString())->value().toString();
        QFont expected;
        if (configured.isEmpty() || !expected.fromString(configured)) {
            expected = QApplication::font();
        }
        QCOMPARE(author->font().pointSizeF(), expected.pointSizeF());
        QVERIFY(author->font().bold());

        auto* header = widget.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout"));
        QVERIFY(header);
        auto* fontOption = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        const auto savedFont = fontOption->value();
        const auto restoreFont = qScopeGuard([&] { fontOption->setValue(savedFont); });
        auto font = expected;
        font.setPointSize(9);
        fontOption->setValue(font.toString());
        const int smallGap = header->contentsMargins().bottom();
        QVERIFY(smallGap > 0);
        font.setPointSize(18);
        fontOption->setValue(font.toString());
        QVERIFY(header->contentsMargins().bottom() > smallGap);
    }

    void bubbleWidthSettingUpdatesExistingPost()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        auto* columns = MLOptions::instance()->optionObject<int>(
            CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT);
        const auto savedTheme = theme->value();
        const auto savedColumns = columns->value();
        const auto restore = qScopeGuard([&] {
            theme->setValue(savedTheme);
            columns->setValue(savedColumns);
        });
        theme->setValue(QStringLiteral("bubble"));
        columns->setValue(40);
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto post = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("wide-post"), QStringLiteral("author"), 1000));
        post->message = QStringLiteral("A sufficiently long ordinary message for testing the width setting. ").repeated(12);
        PostWidget widget(account, *post, nullptr, nullptr);
        widget.resize(1600, 300);
        widget.show();
        auto* body = widget.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(body);
        QCoreApplication::processEvents();
        const int narrow = body->maximumWidth();
        columns->setValue(100);
        QTRY_VERIFY(body->maximumWidth() > narrow);
        QCOMPARE(widget.findChild<QWidget*>(QStringLiteral("postBody")), body);
        theme->setValue(QStringLiteral("modern"));
        QCOMPARE(body->maximumWidth(), QWIDGETSIZE_MAX);
    }

    void bubbleWithPortraitAttachmentUsesActualPreviewWidth()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        auto* columns = MLOptions::instance()->optionObject<int>(
            CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT);
        const auto savedTheme = theme->value();
        const auto savedColumns = columns->value();
        const auto restore = qScopeGuard([&] {
            theme->setValue(savedTheme);
            columns->setValue(savedColumns);
        });
        theme->setValue(QStringLiteral("bubble"));
        columns->setValue(100);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("portrait.png"));
        QImage raster(180, 360, QImage::Format_RGB32);
        raster.fill(Qt::red);
        QVERIFY(raster.save(path));
        SingleAccountTestSession fixture(QStringLiteral("portrait-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto post = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("portrait-post"), QStringLiteral("author"), 1000));
        post->message = QStringLiteral("Image");
        post->files.emplace_back(QJsonObject{
            {"id", "portrait-attachment"}, {"name", "portrait.png"},
            {"mime_type", "image/png"}, {"width", 180}, {"height", 360},
            {"size", int(QFileInfo(path).size())}});
        account.attachments().rememberLocalFile(post->files.front().id, path);
        PostWidget widget(account, *post, nullptr, nullptr);
        widget.resize(1200, 600);
        widget.show();
        auto* body = widget.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* image = widget.findChild<AttachedImageFile*>();
        QVERIFY(body && image);
        QTRY_VERIFY(!image->displayedImage().isNull());
        // Header/text can be wider than the image, but a portrait must not
        // force the bubble to the reading-width cap.
        QTRY_VERIFY(body->maximumWidth() < 350);
        QTRY_VERIFY(body->width() >= image->width());
        const int natural = body->maximumWidth();
        widget.resize(200, 600);
        QTRY_VERIFY(body->maximumWidth() < natural);
        widget.resize(1200, 600);
        QTRY_COMPARE(body->maximumWidth(), natural);
        theme->setValue(QStringLiteral("modern"));
        QCOMPARE(body->maximumWidth(), QWIDGETSIZE_MAX);
    }

    void bubbleOppositeSideSettingMirrorsLayoutDirection()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        auto* columns = MLOptions::instance()->optionObject<int>(
            CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT);
        auto* allow = MLOptions::instance()->optionObject<bool>(
            CHAT_BUBBLE_ALLOW_TRAILING, CHAT_BUBBLE_ALLOW_TRAILING_DEFAULT);
        const auto savedTheme = theme->value();
        const auto savedColumns = columns->value();
        const auto savedAllow = allow->value();
        const auto restore = qScopeGuard([&] {
            theme->setValue(savedTheme);
            columns->setValue(savedColumns);
            allow->setValue(savedAllow);
        });
        theme->setValue(QStringLiteral("bubble"));
        columns->setValue(CHAT_BUBBLE_COLUMNS_MAX);
        allow->setValue(true);
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QString ownId = QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu");
        backend.getStorage().addUser(QJsonObject{
            {QStringLiteral("id"), ownId},
            {QStringLiteral("username"), QStringLiteral("me")}}, true);
        auto own = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"), ownId, 1000));
        auto other = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb"),
            QStringLiteral("vvvvvvvvvvvvvvvvvvvvvvvvvv"), 2000));
        PostWidget outgoing(account, *own, nullptr, nullptr);
        PostWidget incoming(account, *other, nullptr, nullptr);
        auto* outBody = outgoing.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* inBody = incoming.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(outBody && inBody);
        const auto aligned = [](PostWidget& widget, bool trailing) {
            auto* row = widget.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout_2"));
            auto* avatar = widget.findChild<QWidget*>(QStringLiteral("authorAvatar"));
            auto* body = widget.findChild<QWidget*>(QStringLiteral("postBody"));
            if (!row || !avatar || !body || row->indexOf(avatar) < 0 || row->indexOf(body) < 0)
                return false;
            const bool logicalTrailing = row->indexOf(avatar) > row->indexOf(body);
            const bool avatarOnRight = avatar->geometry().center().x() > body->geometry().center().x();
            return logicalTrailing == trailing
                && avatarOnRight == (trailing != (widget.layoutDirection() == Qt::RightToLeft));
        };
        outgoing.resize(400, 300);
        incoming.resize(400, 300);
        outgoing.show();
        incoming.show();
        for (const auto direction : {Qt::LeftToRight, Qt::RightToLeft}) {
            outgoing.setLayoutDirection(direction);
            incoming.setLayoutDirection(direction);
            QTRY_VERIFY(aligned(outgoing, true));
            QTRY_VERIFY(aligned(incoming, false));
            allow->setValue(false);
            QTRY_VERIFY(aligned(outgoing, false));
            QTRY_VERIFY(aligned(incoming, false));
            QCOMPARE(outgoing.findChild<QWidget*>(QStringLiteral("postBody")), outBody);
            QCOMPARE(incoming.findChild<QWidget*>(QStringLiteral("postBody")), inBody);
            theme->setValue(QStringLiteral("modern"));
            QTRY_VERIFY(aligned(outgoing, false));
            theme->setValue(QStringLiteral("bubble"));
            QTRY_VERIFY(aligned(outgoing, false));
            allow->setValue(true);
            QTRY_VERIFY(aligned(outgoing, true));
        }
        // Allowing the opposite edge must not remove the existing wide-row rule.
        columns->setValue(CHAT_BUBBLE_COLUMNS_MIN);
        outgoing.resize(1800, 300);
        QTRY_VERIFY(aligned(outgoing, false));
    }

    void bubblePollRetainsCompleteOptionText()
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
        QCOMPARE(buttons.at(0)->text(), QStringLiteral("Short answer"));
    }

    void receiptColorsContrastWithBubbleSurfaces()
    {
        for (const auto& scheme : {"default", "twilight", "nordic", "forest",
                                   "lagoon", "sandstone", "lavender", "light"}) {
            const auto palette = AppearancePalette::forScheme(QString::fromLatin1(scheme));
            for (const auto& background : {palette.window, palette.chat.incoming, palette.chat.outgoing}) {
                for (const auto& preferred : {palette.link, palette.text, palette.muted}) {
                    const auto color = AppearancePalette::receiptColor(preferred, background);
                    QVERIFY(AppearancePalette::contrastRatio(color, background) >= 4.5);
                    QCOMPARE(color.alpha(), 255);
                }
            }
        }
        const auto twilight = AppearancePalette::forScheme(QStringLiteral("twilight"));
        QCOMPARE(AppearancePalette::receiptColor(twilight.link, twilight.chat.outgoing), twilight.link);
        QVERIFY(AppearancePalette::receiptColor(twilight.accent, twilight.chat.outgoing) != twilight.accent);
    }

    void bubbleDeliveryUsesOnlyFreeCornerSpace()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = theme->value();
        const auto restore = qScopeGuard([&] { theme->setValue(saved); });
        theme->setValue(QStringLiteral("bubble"));
        SingleAccountTestSession fixture(QStringLiteral("corner-space"));
        auto& [manager, account, session, backend] = fixture;
        const QString ownId = QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu");
        const QString otherId = QStringLiteral("vvvvvvvvvvvvvvvvvvvvvvvvvv");
        backend.getStorage().addUser(QJsonObject{{"id", ownId}, {"username", "user-a"}}, true);
        backend.getStorage().addUser(QJsonObject{{"id", otherId}, {"username", "user-b"}});
        // The final line leaves ample space, even though the first line
        // determines the bubble width.
        for (bool shortTail : {true, false}) {
            auto own = std::make_shared<BackendPost>(makePost(
                backend.getStorage(), QStringLiteral("own"), ownId, 1000));
            auto other = std::make_shared<BackendPost>(makePost(
                backend.getStorage(), QStringLiteral("other"), otherId, 1000));
            own->message = QStringLiteral("Example message with a reasonably wide first line");
            own->message += QStringLiteral("\n\n");
            own->message += shortTail ? QStringLiteral("End")
                                      : QStringLiteral("Example message with a reasonably wide first line");
            other->message = own->message;
            PostWidget outgoing(account, *own, nullptr, nullptr);
            PostWidget incoming(account, *other, nullptr, nullptr);
            outgoing.resize(1200, 200);
            incoming.resize(1200, 200);
            outgoing.show();
            incoming.show();
            auto* ownBody = outgoing.findChild<QWidget*>("postBody");
            auto* otherBody = incoming.findChild<QWidget*>("postBody");
            auto* receipt = outgoing.findChild<QLabel*>("postReceiptIndicator");
            QVERIFY(ownBody && otherBody && receipt);
            QTRY_VERIFY(receipt->isVisible());
            QTRY_COMPARE(ownBody->maximumWidth(), otherBody->maximumWidth());
            outgoing.resize(outgoing.width(), outgoing.sizeHint().height());
            incoming.resize(incoming.width(), incoming.sizeHint().height());
            QTRY_COMPARE(ownBody->width(), otherBody->width());
            const auto padding = [&] { return ownBody->layout()->contentsMargins(); };
            if (shortTail)
                QTRY_COMPARE(padding().bottom(), padding().top());

            // Depending on the native font and layout, even the long tail
            // can wrap or leave room vertically. Check the actual rendered
            // last line instead of requiring an extra footer in every case.
            const auto browsers = outgoing.findChildren<QTextBrowser*>("messageRichText");
            QVERIFY(!browsers.isEmpty());
            auto* browser = browsers.last();
            const auto clearOfReceipt = [&] {
                // A standalone post has no LongList to apply delayed size
                // changes. Settle the row at its current size hint first.
                const int height = outgoing.sizeHint().height();
                if (outgoing.height() != height) {
                    outgoing.resize(outgoing.width(), height);
                    return false;
                }
                QTextCursor end(browser->document());
                end.movePosition(QTextCursor::End);
                QTextCursor start = end;
                start.movePosition(QTextCursor::StartOfLine);
                const auto lastLine = browser->cursorRect(start).united(browser->cursorRect(end))
                    .translated(browser->viewport()->mapTo(ownBody, QPoint()));
                return !lastLine.intersects(receipt->geometry());
            };
            QTRY_VERIFY(clearOfReceipt());
        }
    }

    void desktopChatThemePreservesExistingMessage()
    {
        auto* option = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(saved); });
        option->setValue(QStringLiteral("modern"));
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
        outgoing.setAuthorRunContinuation(true);
        auto* outBody = outgoing.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* inBody = incoming.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(outBody && inBody);
        QVERIFY(outgoing.authorRunContinuation());
        auto* header = outgoing.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout"));
        QVERIFY(header);
        QVERIFY(!outgoing.findChild<QLabel*>(QStringLiteral("postReceiptIndicator")));
        QVERIFY(!incoming.findChild<QLabel*>(QStringLiteral("postReceiptIndicator")));
        QCOMPARE(header->contentsMargins().bottom(), 0);

        option->setValue(QStringLiteral("bubble"));
        QVERIFY(header->contentsMargins().bottom() > 0);
        auto* receipt = outgoing.findChild<QLabel*>(QStringLiteral("postReceiptIndicator"));
        QVERIFY(receipt && !receipt->isHidden());
        QCOMPARE(receipt->property("receiptState").toInt(), 1);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QVERIFY(!receipt->pixmap().isNull());
#else
        QVERIFY(!receipt->pixmap(Qt::ReturnByValue).isNull());
#endif
        QVERIFY(!outgoing.authorRunContinuation());
        QCOMPARE(receipt->parentWidget(), outBody);
        QCOMPARE(header->indexOf(receipt), -1);
        QVERIFY(receipt->alignment().testFlag(Qt::AlignRight));
        QCOMPARE(outBody->layout()->contentsMargins().right(),
                 inBody->layout()->contentsMargins().right());
        QCOMPARE(outgoing.findChild<QWidget*>(QStringLiteral("postBody")), outBody);
        QCOMPARE(incoming.findChild<QWidget*>(QStringLiteral("postBody")), inBody);

        option->setValue(QStringLiteral("modern"));
        QVERIFY(outgoing.authorRunContinuation());
        QCOMPARE(header->contentsMargins().bottom(), 0);
        QVERIFY(receipt->isHidden());
        QCOMPARE(header->indexOf(receipt), -1);
        QCOMPARE(outgoing.findChild<QWidget*>(QStringLiteral("postBody")), outBody);
        QCOMPARE(incoming.findChild<QWidget*>(QStringLiteral("postBody")), inBody);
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
            QJsonObject{{QStringLiteral("color"), QStringLiteral("#245196")},
                        {QStringLiteral("text"), QStringLiteral("[A :wave:](https://example.invalid/a) :custom_a:")}}
        }}};
        const auto savedInk = selectionColors();
        const auto restoreInk = qScopeGuard([savedInk] { selectionColors() = savedInk; });
        selectionColors().messageText = QColor("#124578");
        selectionColors().messageSelectedText = QColor("#456789");
        PostWidget botWidget(account, *bot, nullptr, nullptr);
        botWidget.resize(1000, 200);
        botWidget.show();
        auto* botBody = botWidget.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(botBody);
        const auto cardName = QStringLiteral("mattermostStructuredPostContent");
        QTRY_COMPARE(botWidget.findChildren<QWidget*>(cardName).size(), 1);
        auto* card = botWidget.findChild<QWidget*>(QStringLiteral("attachmentCard"));
        QVERIFY(card);
        const auto pixels = card->grab().toImage();
        QCOMPARE(pixels.pixelColor(0, 0), pixels.pixelColor(0, pixels.height() - 1));
        QCOMPARE(pixels.pixelColor(0, 0), pixels.pixelColor(2, pixels.height() / 2));
        QCOMPARE(pixels.pixelColor(pixels.width() - 1, pixels.height() / 2).rgba(),
                 card->palette().color(QPalette::Mid).rgba());
        auto* browser = card->findChild<QTextBrowser*>();
        QVERIFY(browser);
        botWidget.setWholeMessageSelected(true);
        QCOMPARE(browser->palette().color(QPalette::Text), selectionColors().messageSelectedText);
        botWidget.setWholeMessageSelected(false);
        QCOMPARE(browser->palette().color(QPalette::Text), selectionColors().messageText);
        QVERIFY(!browser->toPlainText().contains(QStringLiteral(":wave:")));
        account.emojiRegistry().addCustomEmoji(QStringLiteral("custom_a"), QStringLiteral("/tmp/custom-emoji/a.png"));
        QTRY_VERIFY(card->findChild<QTextBrowser*>()->toPlainText().contains(QChar::ObjectReplacementCharacter));
        QSignalSpy opened(&account.navigation(), &AppNavigationService::externalUrlRequested);
        auto* refreshed = card->findChild<QTextBrowser*>();
        QTRY_VERIFY(refreshed->isVisible() && refreshed->viewport()->height() > 0);
        const auto linkPoint = refreshed->cursorRect(QTextCursor(refreshed->document())).center() + QPoint(2, 0);
        QCOMPARE(refreshed->anchorAt(linkPoint), QStringLiteral("https://example.invalid/a"));
        QTest::mouseClick(refreshed->viewport(), Qt::LeftButton, Qt::NoModifier, linkPoint);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toUrl(), QUrl(QStringLiteral("https://example.invalid/a")));
        QPointer<QWidget> originalCard(card);
        QPalette palette = botWidget.palette();
        palette.setColor(QPalette::Window, QColor("#334455"));
        botWidget.setPalette(palette);
        QCoreApplication::processEvents();
        QVERIFY(originalCard);
        QCOMPARE(botWidget.findChild<QWidget*>(QStringLiteral("attachmentCard")), originalCard.data());
        QTRY_COMPARE(botWidget.findChildren<QWidget*>(cardName).size(), 1);
    }

    void desktopBackgroundsFollowPaletteChanges()
    {
        auto* options = MLOptions::instance();
        auto* scheme = options->optionObject<QString>(APPEARANCE_SCHEME, QStringLiteral("default"));
        auto* catalog = options->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        auto* mode = options->optionObject<QString>(CHAT_BUBBLE_WALLPAPER_MODE, QStringLiteral("pattern"));
        const auto savedScheme = scheme->value(), savedCatalog = catalog->value(), savedMode = mode->value();
        const auto restore = qScopeGuard([&] {
            scheme->setValue(savedScheme);
            catalog->setValue(savedCatalog);
            mode->setValue(savedMode);
        });
        catalog->setValue(QString());
        mode->setValue(QStringLiteral("solid"));
        SidebarTreeView sidebar;
        MessageTextEditWidget composer;
        ChatLogWidget chat;
        sidebar.show();
        chat.show();
        const auto center = [](QWidget* viewport) {
            const auto image = viewport->grab().toImage();
            return image.pixelColor(image.rect().center());
        };
        const auto mixed = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish"));
        scheme->setValue(QStringLiteral("mattermostish"));
        chat.setPalette(mixed.widgetPalette());
        QLabel title(QStringLiteral("Channel A"), chat.viewport());
        QCOMPARE(title.palette().color(QPalette::WindowText), mixed.selection.messageText);
        QCOMPARE(chat.viewport()->palette().color(QPalette::PlaceholderText), QColor("#686c77"));
        QCOMPARE(chat.viewport()->palette().color(QPalette::Base), mixed.chat.background);
        QCOMPARE(center(chat.viewport()), mixed.chat.background);
        {
            QTextBrowser body(chat.viewport());
            body.setPlainText(QStringLiteral("@all @user_a"));
            UserMentionLinkifier::linkify(*body.document());
            QTextCursor cursor(body.document());
            cursor.setPosition(2);
            QCOMPARE(cursor.charFormat().foreground().color(), mixed.selection.messageText);
            cursor.setPosition(8);
            QCOMPARE(cursor.charFormat().foreground().color(), mixed.link);
            QuotedPostPreview quote(chat.viewport());
            quote.setPreview(QStringLiteral("User A"), QStringLiteral("Message A"));
            auto* author = quote.findChild<QLabel*>();
            QVERIFY(author);
            QCOMPARE(author->palette().color(QPalette::WindowText), QColor("#686c77"));
            QCOMPARE(quote.textBrowser()->palette().color(QPalette::Text), QColor("#686c77"));
        }
        for (const auto* name : {"light", "default", "twilight", "dark"}) {
            const auto id = QString::fromLatin1(name);
            scheme->setValue(id);
            const auto colors = AppearancePalette::builtinForScheme(id);
            const auto palette = colors.widgetPalette();
            sidebar.setPalette(palette);
            chat.setPalette(palette);
            QCOMPARE(title.palette().color(QPalette::WindowText), palette.color(QPalette::WindowText));
            QCOMPARE(center(sidebar.viewport()), palette.color(QPalette::Base));
            QCOMPARE(composer.viewport()->backgroundRole(), QPalette::Window);
            QCOMPARE(center(chat.viewport()), id == QLatin1String("twilight")
                ? colors.chat.background : palette.color(QPalette::Base));
        }
        auto edited = AppearancePalette::builtinForScheme(QStringLiteral("dark"));
        edited.chat.background = QColor("#563412");
        AppearanceCatalog overrides;
        QVERIFY(overrides.setEntry(QStringLiteral("dark"), edited.toEntry(QStringLiteral("Test"), true)));
        catalog->setValue(overrides.toJson());
        QCOMPARE(center(chat.viewport()), edited.chat.background);
        catalog->setValue(QString());
        QCOMPARE(center(chat.viewport()), edited.surface);
    }

    void bubbleWallpaperChangesLiveAndFallsBack()
    {
        auto* options = MLOptions::instance();
        auto* scheme = options->optionObject<QString>(APPEARANCE_SCHEME, QStringLiteral("default"));
        const auto savedScheme = scheme->value();
        const auto theme = QString::fromLatin1(CHAT_THEME);
        const auto mode = QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE);
        const auto path = QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_FILE);
        const auto savedTheme = options->value<QString>(theme, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto savedMode = options->value<QString>(mode, QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE_DEFAULT));
        const auto savedPath = options->value<QString>(path);
        const auto restore = qScopeGuard([&] {
            scheme->setValue(savedScheme);
            options->setValue(theme, savedTheme);
            options->setValue(mode, savedMode);
            options->setValue(path, savedPath);
        });
        scheme->setValue(QStringLiteral("mattermostish"));
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const auto file = folder.filePath(QStringLiteral("test-wallpaper.png"));
        // A landscape image with distinct margins: center-cropping into a
        // portrait viewport must show only the central color, not side stripes.
        const QColor middle("#f13da4");
        QImage wallpaper(300, 100, QImage::Format_RGB32);
        wallpaper.fill(Qt::green);
        for (int y = 0; y < wallpaper.height(); ++y)
            for (int x = 100; x < 200; ++x)
                wallpaper.setPixelColor(x, y, middle);
        QVERIFY(wallpaper.save(file));
        options->setValue(theme, QStringLiteral("bubble"));
        options->setValue(mode, QStringLiteral("pattern"));
        class WallpaperProbe : public PostListWidget {
        protected:
            QWidget* createItemWidget(int) override { return nullptr; }
        } list;
        list.resize(180, 320);
        list.show();
        QCoreApplication::processEvents();
        const auto capture = [&] { return list.viewport()->grab().toImage(); };
        const QImage pattern = capture();
        QVERIFY(!pattern.isNull());
        options->setValue(path, file);
        options->setValue(mode, QStringLiteral("image"));
        const auto custom = capture();
        QCOMPARE(custom.pixelColor(custom.rect().center()), middle);
        QCOMPARE(custom.pixelColor(custom.width() / 8, custom.height() / 2), middle);
        options->setValue(mode, QStringLiteral("solid"));
        const auto solid = capture();
        QVERIFY(solid != pattern);
        QVERIFY(solid != custom);
        options->setValue(mode, QStringLiteral("pattern"));
        QCOMPARE(capture(), pattern);
        options->setValue(mode, QStringLiteral("image"));
        QCOMPARE(capture(), custom);
        options->setValue(path, folder.filePath(QStringLiteral("missing.png")));
        QCOMPARE(capture(), pattern);
        options->setValue(path, file);
        options->setValue(theme, QStringLiteral("modern"));
        QCOMPARE(capture(), solid);
        options->setValue(theme, QStringLiteral("bubble"));
        QCOMPARE(capture(), custom);
    }

    void bubblePendingUsesSameReceiptSlot()
    {
        auto* option = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(saved); });
        option->setValue(QStringLiteral("bubble"));
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QString ownId = QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu");
        backend.getStorage().addUser(QJsonObject{
            {QStringLiteral("id"), ownId},
            {QStringLiteral("username"), QStringLiteral("me")}}, true);
        const auto time = localMs(QDate(2026, 11, 4), QTime(13, 0));
        auto local = std::make_shared<BackendPost>(makePost(
            backend.getStorage(), QString(), ownId, time));
        auto confirmed = std::make_shared<BackendPost>(makePost(backend.getStorage(),
            QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa"), ownId, time));
        PostWidget pending(account, *local, nullptr, nullptr,
                           PostWidget::PresentationMode::Pending);
        PostWidget delivered(account, *confirmed, nullptr, nullptr);
        auto* spinner = pending.findChild<QWidget*>(QStringLiteral("pendingDeliveryIndicator"));
        auto* receipt = delivered.findChild<QLabel*>(QStringLiteral("postReceiptIndicator"));
        auto* pendingBody = pending.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* deliveredBody = delivered.findChild<QWidget*>(QStringLiteral("postBody"));
        auto* pendingHeader = pending.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout"));
        auto* deliveredHeader = delivered.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout"));
        auto* pendingContent = pending.findChild<MessageContentWidget*>();
        QVERIFY(spinner && receipt && pendingBody && deliveredBody && pendingHeader && deliveredHeader && pendingContent);
        const auto verifyBubbleSlot = [&] {
            QCOMPARE(spinner->parentWidget(), pendingBody);
            QCOMPARE(pendingHeader->indexOf(spinner), -1);
            QCOMPARE(pendingHeader->count(), deliveredHeader->count());
            QCOMPARE(spinner->size(), receipt->size());
            QCOMPARE(pendingBody->layout()->contentsMargins(),
                     deliveredBody->layout()->contentsMargins());
            QCOMPARE(pendingHeader->sizeHint(), deliveredHeader->sizeHint());
            QCOMPARE(pending.sizeHint(), delivered.sizeHint());
        };
        pending.setPendingDeliveryPresentation(QStringLiteral("Sending"), false, {}, {});
        verifyBubbleSlot();
        option->setValue(QStringLiteral("modern"));
        QVERIFY(spinner->isHidden());
        QVERIFY(pendingContent->graphicsEffect());
        pending.setAuthorRunContinuation(true);
        QCOMPARE(pendingHeader->indexOf(spinner), -1);
        option->setValue(QStringLiteral("bubble"));
        QVERIFY(!pendingContent->graphicsEffect());
        verifyBubbleSlot();
        pending.setPendingDeliveryPresentation(QStringLiteral("Failed"), true, {}, {});
        QVERIFY(spinner->isHidden());
        QCOMPARE(pendingBody->layout()->contentsMargins(),
                 deliveredBody->layout()->contentsMargins());
        pending.setPendingDeliveryPresentation(QStringLiteral("Sending"), false, {}, {});
        QVERIFY(!spinner->isHidden());
    }

    void modernReadReceiptAndHoverClockShareGutter()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        auto* font = MLOptions::instance()->optionObject<QString>(CHAT_FONT, QApplication::font().toString());
        const auto savedTheme = theme->value();
        const auto savedFont = font->value();
        const auto restore = qScopeGuard([&] {
            theme->setValue(savedTheme);
            font->setValue(savedFont);
        });
        theme->setValue(QStringLiteral("modern"));
        QFont compact = QApplication::font();
        compact.setPixelSize(12);
        font->setValue(compact.toString());
        const QString me(26, QLatin1Char('a')), peer(26, QLatin1Char('b'));
        const QString channelId(26, QLatin1Char('c'));
        Test::FakeMattermostServer server(me.toUtf8());
        server.receiptFixture = true;
        server.receiptPeer = peer;
        server.receiptViewedAt = 1000;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("receipt-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        bool ready = false;
        backend.login(Test::credentials(server, QStringLiteral("receipt-token")),
            [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto& storage = backend.getStorage();
        QVERIFY(storage.addUser(QJsonObject{{"id", peer}, {"username", "peer"}}));
        auto* channel = storage.addDirectChannel(QJsonObject{
            {"id", channelId}, {"type", "D"}, {"name", me + "__" + peer}});
        QVERIFY(channel);
        auto owner = std::make_shared<BackendPost>(makePost(storage,
            QString(26, QLatin1Char('d')), me, 2000));
        PostWidget row(account, *owner, nullptr, nullptr);
        row.setAuthorRunContinuation(true);
        row.resize(560, 150);
        row.show();
        QApplication::processEvents();
        row.setHovered(false, true);
        auto* clock = row.findChild<QLabel*>(QStringLiteral("continuationTime"));
        auto* avatar = row.findChild<QWidget*>(QStringLiteral("authorAvatar"));
        auto* header = row.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout"));
        auto* body = row.findChild<QWidget*>(QStringLiteral("postBody"));
        QVERIFY(clock && avatar && header && body);
        QVERIFY(clock->isHidden());
        QCOMPARE(backend.readReceipts().status(*owner), 1);
        QVERIFY(!row.findChild<QLabel*>(QStringLiteral("postReceiptIndicator")));
        const QSize sizeBefore = row.sizeHint();

        emit backend.serverCustomEvent("custom_io.github.686f6c61.read-receipts_read",
            QJsonObject{{"channel_id", channelId}, {"reader_id", peer}, {"last_viewed_at", 3000}},
            QJsonObject{{"user_id", me}});
        QCOMPARE(backend.readReceipts().status(*owner), 2);
        row.setHovered(false, true);
        auto* receipt = row.findChild<QLabel*>(QStringLiteral("postReceiptIndicator"));
        QVERIFY(receipt && !receipt->isHidden());
        QCOMPARE(receipt->property("receiptState").toInt(), 2);
        QCOMPARE(receipt->parentWidget(), &row);
        QCOMPARE(header->indexOf(receipt), -1);
        QVERIFY(receipt->height() <= 9);
        QVERIFY(receipt->width() <= 15);
        QVERIFY(!receipt->toolTip().isEmpty());
        QCOMPARE(row.sizeHint(), sizeBefore);
        const int avatarLeft = avatar->mapTo(&row, QPoint()).x();
        QVERIFY(receipt->x() >= avatarLeft);
        QVERIFY(receipt->geometry().right() < avatarLeft + avatar->width());
        const int bodyTop = body->mapTo(&row, QPoint()).y();
        const int center = receipt->geometry().center().y();
        QVERIFY(center >= bodyTop && center < bodyTop + QFontMetrics(compact, &row).height());

        row.setHovered(true, true);
        QVERIFY(!clock->isHidden());
        QVERIFY(receipt->isHidden());
        QCOMPARE(clock->width(), avatar->width());
        QCOMPARE(clock->toolTip(), receipt->toolTip());
        QCOMPARE(row.sizeHint(), sizeBefore);
        row.setHovered(false, true);
        QVERIFY(clock->isHidden());
        QVERIFY(!receipt->isHidden());

        row.setAuthorRunContinuation(false);
        QCOMPARE(receipt->parentWidget(), body);
        QVERIFY(header->indexOf(receipt) >= 0);
        row.setHovered(true, true);
        QVERIFY(!receipt->isHidden());
        QVERIFY(clock->isHidden());
        theme->setValue(QStringLiteral("bubble"));
        QVERIFY(!receipt->isHidden());
        QCOMPARE(header->indexOf(receipt), -1);
        QCOMPARE(receipt->parentWidget(), body);
        theme->setValue(QStringLiteral("modern"));
        QVERIFY(header->indexOf(receipt) >= 0);

        row.setAuthorRunContinuation(true);
        row.setHovered(true, true);
        QVERIFY(receipt->isHidden() && !clock->isHidden());
        // A receipt invalidated by reconnect must not be resurrected when
        // the pointer leaves the timestamp overlay.
        emit backend.onRealtimeRecovered();
        QCOMPARE(backend.readReceipts().status(*owner), 1);
        row.setHovered(false, true);
        QVERIFY(receipt->isHidden() && clock->isHidden());
    }

    void modernPendingDimmingDoesNotChangeRowHeight()
    {
        auto* option = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto saved = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(saved); });
        option->setValue(QStringLiteral("modern"));
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(
            backend.getStorage(), QStringLiteral("pppppppppppppppppppppppppp"),
            QStringLiteral("uuuuuuuuuuuuuuuuuuuuuuuuuu"),
            localMs(QDate(2026, 9, 29), QTime(12, 5))));
        PostWidget pending(account, *postOwner, nullptr, nullptr,
                           PostWidget::PresentationMode::Pending);
        PostWidget delivered(account, *postOwner, nullptr, nullptr);
        auto* indicator = pending.findChild<QWidget*>(QStringLiteral("pendingDeliveryIndicator"));
        auto* header = pending.findChild<QHBoxLayout*>(QStringLiteral("horizontalLayout"));
        auto* pendingContent = pending.findChild<MessageContentWidget*>();
        auto* deliveredContent = delivered.findChild<MessageContentWidget*>();
        QVERIFY(indicator && header && pendingContent && deliveredContent);
        QVERIFY(indicator->isHidden());
        QCOMPARE(header->indexOf(indicator), -1);
        const auto verifyDimmed = [&] {
            auto* effect = qobject_cast<QGraphicsOpacityEffect*>(pendingContent->graphicsEffect());
            QVERIFY(effect);
            QCOMPARE(effect->opacity(), 0.5);
            QVERIFY(!deliveredContent->graphicsEffect());
            QVERIFY(indicator->isHidden());
        };
        verifyDimmed();
        pending.setAuthorRunContinuation(true);
        delivered.setAuthorRunContinuation(true);
        pending.resize(560, 150);
        delivered.resize(560, 150);
        pending.show();
        delivered.show();
        QApplication::processEvents();
        QCOMPARE(pending.sizeHint().height(), delivered.sizeHint().height());
        verifyDimmed();
        pending.setAuthorRunContinuation(false);
        delivered.setAuthorRunContinuation(false);
        QCOMPARE(header->indexOf(indicator), -1);
        verifyDimmed();

        pending.setPendingDeliveryPresentation(QStringLiteral("Failed"), true, {}, {});
        QVERIFY(!pendingContent->graphicsEffect());
        QVERIFY(indicator->isHidden());
        bool foundFailure = false;
        for (auto* label : pending.findChildren<QLabel*>())
            foundFailure |= !label->isHidden() && label->text() == QStringLiteral("! Failed");
        QVERIFY(foundFailure);
        pending.setPendingDeliveryPresentation(QStringLiteral("Sending"), false, {}, {});
        verifyDimmed();
        QTRY_COMPARE(pending.sizeHint().height(), delivered.sizeHint().height());
    }

    void avatarSpacingUsesLayoutInset()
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

        // Check the declared layout policy, not platform-dependent coordinates.
        widget.setDayBoundary(QDate(2026, 11, 4));
        QCOMPARE(row->spacing(), leftInset);
        widget.setAuthorRunContinuation(true);
        QCOMPARE(row->spacing(), leftInset);
        widget.setAuthorRunContinuation(false);
        QCOMPARE(row->spacing(), leftInset);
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
        auto* prefs = ContextMenus::preferences();
        const auto initial = prefs->value();
        const auto restorePrefs = qScopeGuard([&] { prefs->setValue(initial); });
        QVariantMap hidden;
        for (auto id : {"reaction", "openThread", "reply", "follow", "save", "more"})
            hidden.insert(QStringLiteral("hover/%1/hidden").arg(QString::fromLatin1(id)), true);
        prefs->setValue(hidden);
        widget.setHovered(true, true);
        QVERIFY(hoverActions->isHidden());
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

        auto* prefs = ContextMenus::preferences();
        const auto restore = qScopeGuard([prefs, old = prefs->value()] { prefs->setValue(old); });
        prefs->setValue(QVariantMap{{"hover/order", QStringList{"save", "more", "reaction"}}});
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

        const auto origin = reactionButton->mapToGlobal(QPoint());
        QEvent enterReaction(QEvent::Enter);
        QCoreApplication::sendEvent(reactionButton, &enterReaction);
        QTRY_VERIFY(quickSlot->maximumWidth() > 0);
        QTest::qWait(140);
        QCOMPARE(reactionButton->mapToGlobal(QPoint()), origin);
        QCOMPARE(quickSlot->mapToGlobal(QPoint(quickSlot->width(), 0)).x(), origin.x());
        const int expandedSlotWidth = quickSlot->maximumWidth();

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
    }

    void collectionTitleOpensThreadDraft_data()
    {
        QTest::addColumn<bool>("recovered");
        QTest::newRow("ordinary") << false;
        QTest::newRow("recovered") << true;
    }

    void collectionTitleOpensThreadDraft()
    {
        QFETCH(bool, recovered);
        const bool testMode = QStandardPaths::isTestModeEnabled();
        QStandardPaths::setTestModeEnabled(true);
        const auto reset = qScopeGuard([testMode] { QStandardPaths::setTestModeEnabled(testMode); });
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("draft-title"));
        if (recovered)
            AccountTestSession::installDraftStore(account, [](QObject*, LocalContentKeyStore::Callback ready) {
                ready(QByteArray(LocalMessageCrypto::KeyBytes, 'd'));
            });
        auto session = AccountTestSession::create(account);
        session->networkSession().setHost(QStringLiteral("https://draft-title.invalid"));
        auto& storage = session->getStorage();
        storage.addUser(QJsonObject{{"id", "user"}, {"username", "user_a"}}, true);
        auto* channel = storage.addGroupChannel(
            QJsonObject{{"id", "channel"}, {"type", "G"}, {"display_name", "Channel A"}});
        QVERIFY(channel);
        const QString starter = QStringLiteral("Starter line\n") + QStringLiteral("word ").repeated(60)
            + QStringLiteral("final line");
        QVERIFY(channel->addPost(QJsonObject{{"id", "root"}, {"channel_id", channel->id},
            {"user_id", "user"}, {"message", starter}, {"create_at", 10000}, {"update_at", 10000}}));
        DraftEntry draft;
        QString key;
        if (recovered) {
            key = account.drafts().addRecoveredDraft(channel->id, "root", "Draft A", {}, {}, "recovery-a");
            QVERIFY(!key.isEmpty());
        } else {
            account.drafts().updateDraft(channel->id, "root", "Draft A", {});
            QVERIFY(account.drafts().findDraft(channel->id, "root", draft));
            key = draft.key();
        }
        PostCollectionView view(account, PostCollectionView::Mode::Drafts);
        view.resize(640, 480);
        view.show();
        view.activateDrafts();
        QTRY_VERIFY(view.findChild<QAbstractButton*>("collectionTitle"));
        auto* title = view.findChild<QAbstractButton*>("collectionTitle");
        QCOMPARE(title->text(), QStringLiteral("Channel A"));
        QCOMPARE(title->cursor().shape(), Qt::PointingHandCursor);
        title->clearFocus();
        title->setAttribute(Qt::WA_UnderMouse, false);
        const auto normal = title->grab().toImage();
        title->setAttribute(Qt::WA_UnderMouse, true);
        QVERIFY(normal != title->grab().toImage());
        auto* row = title->parentWidget();
        auto* preview = row->findChild<QuotedPostPreview*>();
        QVERIFY(preview);
        QCOMPARE(preview->findChild<QLabel*>()->text(), QStringLiteral("Thread starter"));
        auto* toggle = preview->findChild<QToolButton*>("quotedPostShowMore");
        QTRY_VERIFY(toggle && toggle->isVisible());
        auto* browser = preview->textBrowser();
        const int collapsed = browser->height();
        const int collapsedRow = row->height();
        QTest::mouseClick(toggle, Qt::LeftButton);
        QTRY_VERIFY(browser->height() > collapsed && row->height() > collapsedRow);
        QCOMPARE(toggle->text(), QStringLiteral("Show less"));
        QVERIFY(browser->toPlainText().contains(QStringLiteral("final line")));
        const int expanded = browser->height();
        view.resize(400, 600);
        QTRY_VERIFY(browser->height() > expanded);
        QTest::mouseClick(toggle, Qt::LeftButton);
        QTRY_VERIFY(browser->height() < expanded);
        view.resize(640, 480);
        auto* root = channel->postIdToPost.value(QStringLiteral("root"));
        QVERIFY(root);
        root->message = QStringLiteral("Edited");
        emit channel->onPostEdited(*root);
        QTRY_VERIFY(toggle->isHidden());
        QCOMPARE(browser->toPlainText(), root->message);
        auto* balloon = row->findChild<QPushButton*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(balloon);
        QCOMPARE(balloon->property(ThemeIconResourceProperty).toString(),
                 QStringLiteral(":/icons/message-balloon"));
        QVERIFY(balloon->x() > title->geometry().right());
        QSignalSpy activated(&view, &PostCollectionView::draftActivated);
        auto* message = row->findChild<PostWidget*>();
        QVERIFY(message);
        auto* click = MLOptions::instance()->optionObject<bool>(ThreadNavigation::messageClickKey, true);
        const auto original = click->value();
        const auto restore = qScopeGuard([&] { click->setValue(original); });
        click->setValue(false);
        message->activateDefault();
        QCOMPARE(activated.size(), 0);
        QTest::mouseClick(title, Qt::LeftButton, {}, QPoint(8, title->height() / 2));
        QTest::mouseClick(title, Qt::LeftButton, {}, QPoint(30, title->height() / 2));
        QTest::keyClick(title, Qt::Key_Space);
        QCOMPARE(activated.size(), 3);
        click->setValue(true);
        message->activateDefault();
        QCOMPARE(activated.size(), 4);
        for (const auto& args : activated) {
            QCOMPARE(args.at(0).toString(), channel->id);
            QCOMPARE(args.at(1).toString(), QStringLiteral("root"));
            QCOMPARE(args.at(2).toString(), key);
        }
        view.openVimHints(true);
        QTest::keyClick(&view, Qt::Key_A);
        QCOMPARE(activated.size(), 5);
        QCOMPARE(activated.last().at(2).toString(), key);
        QVERIFY(activated.last().at(3).toBool());
        for (auto* button : row->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly))
            QVERIFY(button->property(ThemeIconResourceProperty).toString() != QStringLiteral(":/icons/trash"));

        message->setHovered(true, true);
        auto* toolbar = view.findChild<QWidget*>("postHoverActions");
        QVERIFY(toolbar && toolbar->isVisible());
        auto* remove = toolbar->findChild<QPushButton*>("deleteDraftButton");
        QVERIFY(remove && remove->isVisible() && remove->isEnabled());
        QCOMPARE(remove->accessibleName(), QStringLiteral("Delete draft"));
        QCOMPARE(remove->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/trash"));
        for (auto* button : toolbar->findChildren<QAbstractButton*>())
            if (button != remove) QVERIFY(!button->isVisible());
        if (recovered) {
            QTest::mouseClick(remove, Qt::LeftButton);
            QVERIFY(!account.drafts().findDraftByKey(key, draft));
            QTRY_VERIFY(!toolbar->isVisible());
            return;
        }
        message->setHovered(false, true);
        QVERIFY(!toolbar->isVisible());

        bool removed = false;
        QTimer::singleShot(0, &view, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            for (auto* action : menu->actions()) {
                if (action->property("contextEntry").toString() == QStringLiteral("deleteDraft")) {
                    menu->close();
                    action->trigger();
                    removed = true;
                    return;
                }
            }
            menu->close();
        });
        view.openVimHints(false);
        QTest::keyClick(&view, Qt::Key_D);
        QVERIFY(removed);
        QVERIFY(!account.drafts().findDraftByKey(key, draft));
    }

    void repeatedHistoryAndCollectionRelease()
    {
        const bool profile = qEnvironmentVariableIsSet("MATTERLEAST_PROFILE_POSTS");
        const int cycles = profile ? 12 : 2;
        const int count = profile ? 2048 : 128;
        constexpr int replies = 64;
        AccountManager manager;
        auto* account = manager.createAccount();
        auto& storage = *account->storage();
        QVERIFY(storage.addUser({{"id", "author"}, {"username", "author"}}, true));
        auto* channel = storage.addGroupChannel({{"id", "room"}, {"type", "G"}});
        QVERIFY(channel);
        PostCollectionView collection(*account, PostCollectionView::Mode::Pinned);
        collection.resize(640, 480);
        collection.show();
        QVector<std::weak_ptr<BackendPost>> bodies;
        bodies.reserve(count + 1);
        QElapsedTimer clock;
        clock.start();
        const auto sample = [&](int cycle, const char* phase) {
            const auto live = std::count_if(bodies.cbegin(), bodies.cend(),
                [](const auto& body) { return !body.expired(); });
            if (profile) {
                QFile status(QStringLiteral("/proc/self/status"));
                qint64 rssKiB = -1;
                if (status.open(QIODevice::ReadOnly)) {
                    for (const auto& line : status.readAll().split('\n'))
                        if (line.startsWith("VmRSS:"))
                            rssKiB = line.simplified().split(' ').value(1).toLongLong();
                }
                qInfo() << "POST_MEMORY" << cycle << phase << "live" << live
                        << "rssKiB" << rssKiB << "elapsedMs" << clock.elapsed();
            }
            return int(live);
        };
        const auto id = [](int i) { return QStringLiteral("post-%1").arg(i); };
        // Reuse identities so growth from new logical rows cannot mask body retention.
        for (int cycle = 1; cycle <= cycles; ++cycle) {
            QCOMPARE(sample(cycle, "before"), 0);
            QJsonObject pinned;
            for (int i = 0; i < count; ++i) {
                const QJsonObject raw{{"id", id(i)}, {"channel_id", channel->id},
                    {"user_id", "author"}, {"create_at", 1000 + i},
                    {"root_id", i > 0 && i <= replies ? id(0) : QString()},
                    {"reply_count", i == 0 ? replies : 0},
                    {"last_reply_at", i == 0 ? 1000 + replies : 0},
                    {"message", QString(512, QLatin1Char('x')) + QString::number(i)}};
                auto* body = channel->addPost(raw);
                QVERIFY(body);
                bodies.append(body->weak_from_this());
                if (i == 0) pinned = raw;
            }
            auto* root = channel->postIdToPost.value(id(0));
            QVERIFY(root);
            auto lease = account->posts().leasePost(*root);
            QVERIFY(lease);
            {
                ThreadPostSource thread(account->posts(), *channel, root->id);
                QCOMPARE(thread.itemCount(), replies + 1);
                QCOMPARE(thread.postIdAt(replies), id(replies));
                channel->addPinnedPosts(QJsonArray{root->id}, QJsonObject{{root->id, pinned}});
                bodies.append(channel->pinnedPosts.front());
                collection.activatePinned(*channel);
                QTRY_VERIFY(collection.findChild<PostWidget*>());
                QCOMPARE(sample(cycle, "loaded"), count + 1);
                channel->addPinnedPosts({}, {});
                collection.activatePinned(*channel);
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                QVERIFY(bodies.last().expired());
            }
            for (int i = 1; i < count; ++i)
                QVERIFY(channel->evictPostBody(id(i)));
            QVERIFY(!channel->evictPostBody(id(0)));
            QCOMPARE(sample(cycle, "leased"), 1);
            lease.reset();
            QVERIFY(channel->evictPostBody(id(0)));
            QVERIFY(channel->postIdToPost.isEmpty());
            QCOMPARE(sample(cycle, "evicted"), 0);
            // weak_ptr keeps make_shared's allocation until the observer is gone.
            bodies.clear();
            QCoreApplication::processEvents();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCOMPARE(sample(cycle, "released"), 0);
        }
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
        auto* title = collection.findChild<QAbstractButton*>("collectionTitle");
        QVERIFY(title && title->isVisible());
        QSignalSpy activated(&collection, &PostCollectionView::postActivated);
        title->click();
        QCOMPARE(activated.count(), 1);
        QCOMPARE(activated.first().first().toString(), id);
        QVERIFY(row->parentWidget()->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly).isEmpty());
        row->setHovered(true, true);
        auto* unpin = collection.findChild<QPushButton*>("postUnpinButton");
        QVERIFY(unpin && !unpin->isHidden());
        QCOMPARE(unpin->toolTip(), PostWidget::tr("Unpin message"));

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
