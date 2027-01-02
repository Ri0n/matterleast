#include <QtTest>

#include <QHash>
#include <QAction>
#include <QScrollArea>
#include <QScopeGuard>
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QJsonArray>
#include <QComboBox>
#include <QPushButton>
#include <QToolButton>
#include <QStyle>
#include <QLocale>
#include <QWidget>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "AvatarTestData.h"
#include "backend/HTTPConnector.h"
#include "backend/CustomStatusValidation.h"
#include "backend/CustomStatusPresets.h"
#include "backend/NetworkRequest.h"
#include "backend/NetworkSessionContext.h"
#include "backend/Storage.h"
#include "ui/EmojiPresentation.h"
#include "ui/CustomStatusEditorDialog.h"
#include "ui/UserStatusEmoji.h"
#include "ui/HoverEmoji.h"
#include "AnimatedEmojiFixture.h"
#include <QTemporaryDir>
#include <QImageReader>
#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"

using namespace Mattermost;

class OwnStatusTest final : public QObject
{
    Q_OBJECT
private slots:
    void hoverStatusEmojiSharesSchedulerAndReleasesOnHide_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("none") << 0;
        QTest::newRow("except-status") << 1;
        QTest::newRow("all") << 2;
    }

    void hoverStatusEmojiSharesSchedulerAndReleasesOnHide()
    {
        QFETCH(int, mode);
        auto* option = MLOptions::instance()->optionObject<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT);
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(mode);
        if (!QImageReader::supportedImageFormats().contains("gif"))
            QSKIP("Qt GIF plugin unavailable");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("animated.png"));
        QVERIFY(AnimatedEmojiFixture::write(path));
        EmojiRegistry registry;
        registry.addCustomEmoji(QStringLiteral("animated_test"), path);
        QLabel label;
        label.resize(32, 32);
        label.setAlignment(Qt::AlignCenter);
        QString source;
        const auto still = UserStatusEmoji::pixmap(registry, QStringLiteral("animated_test"),
                                                  20, label.font(), &source);
        QVERIFY(!still.isNull());
        QVERIFY(!source.isEmpty());
        auto& scheduler = ITEAnimationScheduler::instance();
        const int before = scheduler.subscriptionCount();
        HoverEmoji::setLabel(&label, still, source);
        QCOMPARE(scheduler.subscriptionCount(), before);
        label.show();
        QCoreApplication::processEvents();
        QMouseEvent move(QEvent::MouseMove, QPointF(16, 16), QPointF(16, 16),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(&label, &leave);
        QCOMPARE(scheduler.subscriptionCount(), before + (mode == 2 ? 1 : 0));
        QCoreApplication::sendEvent(&label, &move);
        QCOMPARE(scheduler.subscriptionCount(), before + 1);
        QCoreApplication::sendEvent(&label, &leave);
        QCOMPARE(scheduler.subscriptionCount(), before + (mode == 2 ? 1 : 0));
        QCoreApplication::sendEvent(&label, &move);
        QCOMPARE(scheduler.subscriptionCount(), before + 1);
        label.hide();
        QCOMPARE(scheduler.subscriptionCount(), before);

        QImage staticImage(16, 16, QImage::Format_ARGB32);
        staticImage.fill(Qt::green);
        const auto stillPath = directory.filePath(QStringLiteral("static.gif"));
        QVERIFY(staticImage.save(stillPath, "PNG"));
        label.show();
        HoverEmoji::setLabel(&label, still, stillPath);
        QCoreApplication::sendEvent(&label, &move);
        QCOMPARE(scheduler.subscriptionCount(), before);
        HoverEmoji::setLabel(&label, still, source);
        QCoreApplication::sendEvent(&label, &move);
        QCOMPARE(scheduler.subscriptionCount(), before + 1);
        QCoreApplication::sendEvent(&label, &leave);
        option->setValue(0);
        QCOMPARE(scheduler.subscriptionCount(), before);
        option->setValue(2);
        QCOMPARE(scheduler.subscriptionCount(), before + 1);
        HoverEmoji::clear(&label);
        QCOMPARE(scheduler.subscriptionCount(), before);
    }

    void autoplayStatusEmojiResubscribesWhenParentRowScrollsBack()
    {
        if (!QImageReader::supportedImageFormats().contains("gif"))
            QSKIP("Qt GIF plugin unavailable");
        auto* option = MLOptions::instance()->optionObject<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT);
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(2);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath(QStringLiteral("animated.gif"));
        QVERIFY(AnimatedEmojiFixture::write(source));
        QImageReader reader(source);
        const auto still = QPixmap::fromImage(reader.read());
        QVERIFY(!still.isNull());

        // Just as in the long list, scrolling changes row geometry, not
        // that of the child label. Both rows share the same source/size.
        QWidget viewport;
        viewport.resize(200, 100);
        QWidget rowA(&viewport), rowB(&viewport);
        rowA.setGeometry(0, 0, 200, 40);
        rowB.setGeometry(0, 40, 200, 40);
        QLabel first(&rowA), second(&rowB);
        first.setGeometry(8, 8, 24, 24);
        second.setGeometry(8, 8, 24, 24);
        first.setAlignment(Qt::AlignCenter);
        second.setAlignment(Qt::AlignCenter);
        const auto initialGeometry = first.geometry();
        auto& scheduler = ITEAnimationScheduler::instance();
        const int before = scheduler.subscriptionCount();
        const int sourcesBefore = scheduler.activeAnimationCount();
        HoverEmoji::setLabel(&first, still, source);
        HoverEmoji::setLabel(&second, still, source);
        viewport.show();
        // Keep the pointer away from both status icons: this is autoplay,
        // not a synthetic hover restart.
        QTest::mouseMove(&viewport, QPoint(150, 90));
        QTRY_COMPARE(scheduler.subscriptionCount(), before + 2);
        QCOMPARE(scheduler.activeAnimationCount(), sourcesBefore + 1);

        rowA.move(0, -40);
        rowB.move(0, 0);
        QVERIFY(first.isVisible());
        QVERIFY(first.visibleRegion().isEmpty());
        QVERIFY(!second.visibleRegion().isEmpty());
        QTRY_COMPARE(scheduler.subscriptionCount(), before + 1);
        QCOMPARE(scheduler.activeAnimationCount(), sourcesBefore + 1);

        rowA.move(0, 0);
        rowB.move(0, 40);
        QCOMPARE(first.geometry(), initialGeometry);
        QVERIFY(!first.visibleRegion().isEmpty());
        // No hover, direct move, or show event on the label is needed.
        QTRY_COMPARE(scheduler.subscriptionCount(), before + 2);
        QCOMPARE(scheduler.activeAnimationCount(), sourcesBefore + 1);
        const auto frame = first.grab().toImage();
        QTRY_VERIFY(first.grab().toImage() != frame);

        viewport.hide();
        QTRY_COMPARE(scheduler.subscriptionCount(), before);
        QCOMPARE(scheduler.activeAnimationCount(), sourcesBefore);
    }

    void emojiOnlyAndEmptyStatusContent()
    {
        QVERIFY(hasCustomStatusContent(QStringLiteral("coffee"), QString()));
        QVERIFY(hasCustomStatusContent(QString(), QStringLiteral("Working")));
        QVERIFY(hasCustomStatusContent(QStringLiteral("coffee"), QStringLiteral("Working")));
        QVERIFY(!hasCustomStatusContent(QString(), QString()));
        QVERIFY(!hasCustomStatusContent(QStringLiteral("  "), QStringLiteral("  ")));
        QVERIFY(isEmojiOnlyCustomStatus(QStringLiteral("coffee"), QString()));
        QVERIFY(isEmojiOnlyCustomStatus(QStringLiteral("coffee"), QStringLiteral("  ")));
        QVERIFY(!isEmojiOnlyCustomStatus(QStringLiteral("coffee"),
                                         QStringLiteral("Working")));
        QVERIFY(!isEmojiOnlyCustomStatus(QString(), QStringLiteral("Working")));
        QVERIFY(!isEmojiOnlyCustomStatus(QStringLiteral("  "), QString()));
    }

    void presetHistoryDeduplicationIsByText()
    {
        const auto presets = customStatusPresets();
        QCOMPARE(presets.size(), 5);
        auto recent = presets.first().status;
        recent.emoji = QStringLiteral("different-emoji");
        recent.duration = QStringLiteral("today");
        QVERIFY(isRecentCustomStatusPreset(presets.first().status, {recent}));
        QVERIFY(!isRecentCustomStatusPreset(presets.at(1).status, {recent}));
    }

    void cachedCustomStatusEmojiAndExpiration()
    {
        const auto profile = [](const QString& expiresAt) {
            const QJsonObject status {
                {QStringLiteral("emoji"), QStringLiteral("coffee")},
                {QStringLiteral("text"), QStringLiteral("In a meeting")},
                {QStringLiteral("expires_at"), expiresAt}
            };
            return QJsonObject {
                {QStringLiteral("id"), QStringLiteral("user-1")},
                {QStringLiteral("username"), QStringLiteral("test-user")},
                {QStringLiteral("props"), QJsonObject {
                    {QStringLiteral("customStatus"), QString::fromUtf8(
                        QJsonDocument(status).toJson(QJsonDocument::Compact))}
                }}
            };
        };

        BackendUser active(profile(QDateTime::currentDateTimeUtc()
                                       .addSecs(3600).toString(Qt::ISODate)));
        QCOMPARE(UserStatusEmoji::name(active), QStringLiteral("coffee"));
        QCOMPARE(UserStatusEmoji::text(active), QStringLiteral("In a meeting"));

        // A decoded customStatus object with no text is also a valid status.
        const QJsonObject emojiOnly {
            {QStringLiteral("emoji"), QStringLiteral("coffee")},
            {QStringLiteral("text"), QString()}
        };
        BackendUser ownUser(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("me")},
            {QStringLiteral("props"), QJsonObject {
                {QStringLiteral("customStatus"), emojiOnly}
            }}
        });
        QCOMPARE(UserStatusEmoji::name(ownUser), QStringLiteral("coffee"));
        QVERIFY(UserStatusEmoji::text(ownUser).isEmpty());

        // Go time.Time's zero value is serialized for "Don't clear" statuses.
        // It is a valid ISO date, but must not count as an expired status.
        BackendUser neverExpires(profile(QStringLiteral("0001-01-01T00:00:00Z")));
        QCOMPARE(UserStatusEmoji::name(neverExpires), QStringLiteral("coffee"));
        QCOMPARE(UserStatusEmoji::text(neverExpires),
                 QStringLiteral("In a meeting"));
        const QJsonObject zeroTimeStatus {
            {QStringLiteral("emoji"), QStringLiteral("coffee")},
            {QStringLiteral("text"), QString()},
            {QStringLiteral("expires_at"), QStringLiteral("0001-01-01T00:00:00Z")}
        };
        BackendUser emojiOnlyNeverExpires(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("my-user")},
            {QStringLiteral("props"), QJsonObject {
                {QStringLiteral("customStatus"), zeroTimeStatus}
            }}
        });
        QCOMPARE(UserStatusEmoji::name(emojiOnlyNeverExpires),
                 QStringLiteral("coffee"));
        QVERIFY(UserStatusEmoji::text(emojiOnlyNeverExpires).isEmpty());
        EmojiRegistry emojiRegistry;
        QVERIFY(!UserStatusEmoji::pixmap(emojiRegistry, emojiOnlyNeverExpires,
                                         20, QFont()).isNull());

        BackendUser expired(profile(QDateTime::currentDateTimeUtc()
                                        .addSecs(-60).toString(Qt::ISODate)));
        QVERIFY(UserStatusEmoji::name(expired).isEmpty());
        QVERIFY(UserStatusEmoji::text(expired).isEmpty());

        QSignalSpy changed(&active, &BackendUser::onCustomStatusChanged);
        QString details;
        active.updateFrom(expired, details);
        QCOMPARE(changed.count(), 1);
        QVERIFY(UserStatusEmoji::name(active).isEmpty());
    }

    void profileDisplaysCustomStatusAndTracksEdits()
    {
        SingleAccountTestSession fixture(QStringLiteral("profile"));
        auto& [manager, account, session, backend] = fixture;
        const QJsonObject customStatus {
            {QStringLiteral("emoji"), QStringLiteral("coffee")},
            {QStringLiteral("text"), QStringLiteral("<focus & work>")},
            {QStringLiteral("expires_at"), QStringLiteral("0001-01-01T00:00:00Z")}
        };
        BackendUser* user = backend.getStorage().addUser(
            QJsonObject {{QStringLiteral("id"), QStringLiteral("profile-user")},
                         {QStringLiteral("username"), QStringLiteral("test-user")},
                         {QStringLiteral("props"), QJsonObject {
                             {QStringLiteral("customStatus"), customStatus}
                         }}},
            true);
        QVERIFY(user);
        QCOMPARE(backend.getStorage().loginUser, user);
        // Prevent unrelated avatar HTTP work from the profile dialog.
        user->avatar = makeAvatarTestData(Qt::red, 16);
        QVERIFY(!user->avatar.isNull());
        user->avatar_picture_update = user->last_picture_update;
        user->status = QStringLiteral("away");

        UserProfileDialog dialog(account, *user);
        auto* customRow = dialog.findChild<QWidget*>(QStringLiteral("customStatusRow"));
        auto* customText = dialog.findChild<QLabel*>(QStringLiteral("customStatusText"));
        auto* customEmoji = dialog.findChild<QLabel*>(QStringLiteral("customStatusEmoji"));
        auto* presence = dialog.findChild<QLabel*>(QStringLiteral("statusValue"));
        QVERIFY(customRow);
        QVERIFY(customText);
        QVERIFY(customEmoji);
        QVERIFY(presence);
        dialog.setModal(true);
        dialog.show();
        QCoreApplication::processEvents();
        QVERIFY(customRow->isVisible());
        QVERIFY(customEmoji->isVisible());
        QVERIFY(!customEmoji->pixmap(Qt::ReturnByValue).isNull());
        QCOMPARE(customText->text(), QStringLiteral("<focus & work>"));
        QCOMPARE(customText->textFormat(), Qt::PlainText);
        QCOMPARE(presence->text(), QStringLiteral("away"));

        user->props.customStatus.text = QStringLiteral("Meeting");
        emit user->onCustomStatusChanged();
        QCOMPARE(customText->text(), QStringLiteral("Meeting"));

        user->props.customStatus.text.clear();
        emit user->onCustomStatusChanged();
        QVERIFY(customRow->isVisible()); // Emoji-only status remains visible.
        QVERIFY(customEmoji->isVisible());
        QVERIFY(customText->isHidden());
        QVERIFY(!customEmoji->pixmap(Qt::ReturnByValue).isNull());

        // Opening a fresh profile while the saved status has only an emoji
        // must work too, not just updates to a dialog that showed text first.
        UserProfileDialog emojiOnlyDialog(account, *user);
        emojiOnlyDialog.setModal(true);
        emojiOnlyDialog.show();
        QCoreApplication::processEvents();
        auto* freshRow = emojiOnlyDialog.findChild<QWidget*>(
            QStringLiteral("customStatusRow"));
        auto* freshEmoji = emojiOnlyDialog.findChild<QLabel*>(
            QStringLiteral("customStatusEmoji"));
        QVERIFY(freshRow && freshRow->isVisible());
        QVERIFY(freshEmoji && freshEmoji->isVisible());
        QVERIFY(!freshEmoji->pixmap(Qt::ReturnByValue).isNull());

        user->props.customStatus = {};
        emit user->onCustomStatusChanged();
        QVERIFY(customRow->isHidden());
        QCOMPARE(presence->text(), QStringLiteral("away"));
    }

    void statusEmojiPresentationSizes()
    {
        QFont standard;
        standard.setPointSize(10);
        const QFont large = EmojiPresentation::fontForMode(
            standard, EmojiPresentation::Mode::StatusJumbo);
        QCOMPARE(large.pointSizeF(), 3.0 * standard.pointSizeF());
        const QFont inlineFont = EmojiPresentation::fontForMode(
            standard, EmojiPresentation::Mode::StatusInline);
        QCOMPARE(inlineFont.pointSizeF(), 15.0);
        QCOMPARE(EmojiPresentation::extent(
                     standard, EmojiPresentation::Mode::StatusInline), 24);
        QFont pixelFont = standard;
        pixelFont.setPixelSize(18);
        QCOMPARE(EmojiPresentation::fontForMode(
                     pixelFont, EmojiPresentation::Mode::StatusInline).pixelSize(), 27);
        QCOMPARE(EmojiPresentation::extent(
                     pixelFont, EmojiPresentation::Mode::StatusInline), 27);
        QCOMPARE(EmojiPresentation::extent(
                     standard, EmojiPresentation::Mode::Reaction), 16);
        QCOMPARE(EmojiPresentation::extent(
                     standard, EmojiPresentation::Mode::StatusJumbo), 48);
    }

    void presetStatusPopulatesEditor_data()
    {
        QTest::addColumn<QString>("button");
        QTest::addColumn<QString>("emoji");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("duration");
        QTest::newRow("meeting") << QStringLiteral("customStatusPresetMeeting")
            << QStringLiteral("calendar") << QStringLiteral("In a meeting")
            << QStringLiteral("one_hour");
        QTest::newRow("lunch") << QStringLiteral("customStatusPresetLunch")
            << QStringLiteral("hamburger") << QStringLiteral("Out for lunch")
            << QStringLiteral("thirty_minutes");
        QTest::newRow("sick") << QStringLiteral("customStatusPresetSick")
            << QStringLiteral("sneezing_face") << QStringLiteral("Out sick")
            << QStringLiteral("today");
        QTest::newRow("home") << QStringLiteral("customStatusPresetHome")
            << QStringLiteral("house") << QStringLiteral("Working from home")
            << QStringLiteral("today");
        QTest::newRow("vacation") << QStringLiteral("customStatusPresetVacation")
            << QStringLiteral("palm_tree") << QStringLiteral("On a vacation")
            << QStringLiteral("this_week");
    }

    void presetStatusPopulatesEditor()
    {
        QFETCH(QString, button);
        QFETCH(QString, emoji);
        QFETCH(QString, text);
        QFETCH(QString, duration);
        EmojiRegistry registry;
        CustomStatusEditorDialog editor(registry, nullptr, {});
        editor.show();
        QCoreApplication::processEvents();

        auto* choice = editor.findChild<QPushButton*>(button);
        QVERIFY(choice);
        QVERIFY(choice->isVisible());
        QTest::mouseClick(choice, Qt::LeftButton);
        QCOMPARE(editor.statusEmoji(), emoji);
        QCOMPARE(editor.statusText(), text);
        QCOMPARE(editor.statusDuration(), duration);
        QVERIFY(editor.statusExpiresAt().isEmpty());
        QVERIFY(editor.findChild<QWidget*>(
            QStringLiteral("customStatusSuggestionsScroll"))->isVisible());
        // A suggestion only fills the editor: it does not submit or close it.
        QVERIFY(editor.isVisible());
    }

    void recentStatusesAreSelectableAndRemovable()
    {
        EmojiRegistry registry;
        CustomStatusEditorDialog editor(registry, nullptr, {});
        BackendUserCustomStatus recent;
        recent.emoji = QStringLiteral("calendar");
        recent.text = QStringLiteral("In a meeting");
        recent.duration = QStringLiteral("one_hour");
        int removed = 0;
        editor.setRemoveRecentCallback(
            [&](const BackendUserCustomStatus& status, std::function<void(bool)> done) {
                QCOMPARE(status.text, recent.text);
                ++removed;
                // HTTP remove is asynchronous; model that here to avoid
                // deleting the clicked button within its signal delivery.
                QTimer::singleShot(0, &editor, [done] { done(true); });
            });
        editor.setRecentStatuses({recent});
        editor.show();
        QCoreApplication::processEvents();

        auto* recentChoice = editor.findChild<QPushButton*>(
            QStringLiteral("customStatusRecent0"));
        auto* preset = editor.findChild<QPushButton*>(
            QStringLiteral("customStatusPresetMeeting"));
        QVERIFY(recentChoice && recentChoice->isVisible());
        QVERIFY(preset && !preset->isVisible()); // No duplicate suggestions.
        QTest::mouseClick(recentChoice, Qt::LeftButton);
        QCOMPARE(editor.statusEmoji(), recent.emoji);
        QCOMPARE(editor.statusText(), recent.text);
        QCOMPARE(editor.statusDuration(), recent.duration);

        auto* text = editor.findChild<QLineEdit*>(QStringLiteral("customStatusText"));
        QVERIFY(text);
        text->clear();
        text->setFocus();
        text->setCursorPosition(0);
        QTest::keyClick(text, Qt::Key_Backspace);
        QCOMPARE(editor.statusEmoji(), QString());
        auto* remove = editor.findChild<QToolButton*>(
            QStringLiteral("customStatusRemoveRecent0"));
        QVERIFY(remove && remove->isVisible());
        QTest::mouseClick(remove, Qt::LeftButton);
        QCOMPARE(removed, 1);
        QTRY_VERIFY(!editor.findChild<QPushButton*>(
            QStringLiteral("customStatusRecent0")));
        QVERIFY(preset->isVisible()); // Removed recent returns to suggestions.
    }

    void inlineEmojiActionAndCompactScrollLayout()
    {
        EmojiRegistry registry;
        BackendUserCustomStatus initial;
        initial.emoji = QStringLiteral("calendar");
        initial.text = QStringLiteral("Working");
        CustomStatusEditorDialog editor(registry, nullptr, initial);
        editor.show();
        QCoreApplication::processEvents();

        auto* text = editor.findChild<QLineEdit*>(
            QStringLiteral("customStatusText"));
        auto* emojiAction = editor.findChild<QAction*>(
            QStringLiteral("customStatusEmojiAction"));
        auto* scroll = editor.findChild<QScrollArea*>(
            QStringLiteral("customStatusSuggestionsScroll"));
        auto* expirationLabel = editor.findChild<QLabel*>(
            QStringLiteral("customStatusExpiresAtLabel"));
        auto* duration = editor.findChild<QComboBox*>(
            QStringLiteral("customStatusDuration"));
        QVERIFY(text && emojiAction && scroll && expirationLabel && duration);
        auto* emojiButton = text->findChild<QToolButton*>(
            QStringLiteral("customStatusEmojiButton"));
        QVERIFY(emojiButton);
        QCOMPARE(emojiButton->cursor().shape(), Qt::PointingHandCursor);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QCOMPARE(text->style()->pixelMetric(QStyle::PM_LineEditIconSize, nullptr, text), 30);
#else
        QCOMPARE(text->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, text), 30);
#endif
        QVERIFY(emojiButton->width() >= 30);
        QVERIFY(emojiButton->height() >= 30);
        QVERIFY(scroll->isVisible());
        QVERIFY(!editor.findChild<QLineEdit*>(QStringLiteral("customStatusEmoji")));
        QVERIFY(!emojiAction->icon().isNull());
        QCOMPARE(scroll->property("mattermostOverlayEdgeButtonsEnabled").toBool(),
                 false);
        const QMargins padding = scroll->widget()->layout()->contentsMargins();
        QVERIFY(padding.left() > 0 && padding.right() > 0);
        QVERIFY(!expirationLabel->isVisible());

        const int explicitDate = duration->findData(QStringLiteral("date_and_time"));
        QVERIFY(explicitDate >= 0);
        duration->setCurrentIndex(explicitDate);
        QVERIFY(expirationLabel->isVisible());
        duration->setCurrentIndex(0);
        QVERIFY(!expirationLabel->isVisible());

        text->setFocus();
        text->setCursorPosition(text->text().size());
        QTest::keyClick(text, Qt::Key_Backspace);
        QCOMPARE(text->text(), QStringLiteral("Workin"));
        QCOMPARE(editor.statusEmoji(), QStringLiteral("calendar"));

        text->setCursorPosition(0);
        QTest::keyClick(text, Qt::Key_Backspace);
        QCOMPARE(editor.statusEmoji(), QString()); // Backspace at the start removes emoji.
        QCOMPARE(text->text(), QStringLiteral("Workin")); // Does not eat text.
        const QImage emptyIcon = emojiAction->icon().pixmap(24, 24).toImage();
        QVERIFY(!emptyIcon.isNull());
        QTest::keyClick(text, Qt::Key_Backspace);
        QCOMPARE(text->text(), QStringLiteral("Workin"));

        text->clear();
        auto* preset = editor.findChild<QPushButton*>(
            QStringLiteral("customStatusPresetVacation"));
        QVERIFY(preset && preset->isVisible());
        QTest::mouseClick(preset, Qt::LeftButton);
        QCOMPARE(editor.statusEmoji(), QStringLiteral("palm_tree"));
        QCOMPARE(editor.statusText(), QStringLiteral("On a vacation"));
        QVERIFY(emojiAction->icon().pixmap(24, 24).toImage() != emptyIcon);
        QVERIFY(editor.isVisible()); // Action and suggestion do not submit.
        // Presets and recent statuses remain accessible while emoji or text
        // changes. In particular, picking an emoji must not hide the list.
        QVERIFY(scroll->isVisible());
        auto* message = editor.findChild<QLineEdit*>(
            QStringLiteral("customStatusText"));
        QVERIFY(message);
        message->setText(QStringLiteral("Edited status"));
        QVERIFY(scroll->isVisible());
        duration->setCurrentIndex(duration->findData(QStringLiteral("one_hour")));
        QVERIFY(scroll->isVisible());
    }

    void recentStatusesUseMattermostPreferences()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        const QString expiresAt = QStringLiteral("2027-01-01T12:00:00Z");
        const QJsonObject saved {
            {QStringLiteral("emoji"), QStringLiteral("palm_tree")},
            {QStringLiteral("text"), QStringLiteral("On a vacation")},
            {QStringLiteral("duration"), QStringLiteral("this_week")},
            {QStringLiteral("expires_at"), expiresAt}
        };
        const QJsonObject preference {
            {QStringLiteral("category"), QStringLiteral("custom_status")},
            {QStringLiteral("name"), QStringLiteral("recent_custom_statuses")},
            {QStringLiteral("value"), QString::fromUtf8(
                QJsonDocument(QJsonArray {saved}).toJson(QJsonDocument::Compact))}
        };
        const QByteArray recentResponse =
            QJsonDocument(QJsonArray {preference}).toJson(QJsonDocument::Compact);
        QByteArray lastMethod, lastPath, lastBody;
        int requests = 0;

        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                connect(socket, &QTcpSocket::readyRead, socket,
                        [&, socket, buffer] {
                    buffer->append(socket->readAll());
                    const int headerEnd = buffer->indexOf("\r\n\r\n");
                    if (headerEnd < 0)
                        return;
                    const QByteArray headers = buffer->left(headerEnd);
                    int bodyLength = 0;
                    for (const QByteArray& line : headers.split('\n')) {
                        if (line.trimmed().toLower().startsWith("content-length:"))
                            bodyLength = line.mid(line.indexOf(':') + 1)
                                             .trimmed().toInt();
                    }
                    if (buffer->size() < headerEnd + 4 + bodyLength)
                        return;
                    const QByteArrayList requestLine =
                        headers.left(headers.indexOf("\r\n")).split(' ');
                    lastMethod = requestLine.at(0);
                    lastPath = requestLine.at(1);
                    lastBody = buffer->mid(headerEnd + 4, bodyLength);
                    ++requests;

                    const QByteArray response = lastMethod == "GET"
                        ? recentResponse : QByteArrayLiteral("{}");
                    socket->write(QByteArrayLiteral(
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                        "Content-Length: ") + QByteArray::number(response.size())
                        + QByteArrayLiteral("\r\nConnection: close\r\n\r\n")
                        + response);
                    socket->flush();
                    socket->disconnectFromHost();
                });
            }
        });

        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        QVERIFY(backend.getStorage().addUser(
            QJsonObject {{QStringLiteral("id"), QStringLiteral("user-1")}},
            true));

        bool fetched = false;
        QVector<BackendUserCustomStatus> recent;
        backend.retrieveRecentCustomStatuses(
            [&](QVector<BackendUserCustomStatus> statuses) {
                recent = std::move(statuses);
                fetched = true;
            });
        QTRY_VERIFY(fetched);
        QCOMPARE(requests, 1);
        QCOMPARE(lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(lastPath, QByteArrayLiteral(
            "/api/v4/users/user-1/preferences/custom_status"));
        QCOMPARE(recent.size(), 1);
        QCOMPARE(recent.first().emoji, QStringLiteral("palm_tree"));
        QCOMPARE(recent.first().text, QStringLiteral("On a vacation"));
        QCOMPARE(recent.first().duration, QStringLiteral("this_week"));
        QCOMPARE(recent.first().expiresAt, expiresAt);

        bool removed = false, succeeded = false;
        backend.removeRecentCustomStatus(recent.first(),
            [&](bool ok, const QString&) { succeeded = ok; removed = true; });
        QTRY_VERIFY(removed);
        QVERIFY(succeeded);
        QCOMPARE(requests, 2);
        QCOMPARE(lastMethod, QByteArrayLiteral("POST"));
        QCOMPARE(lastPath, QByteArrayLiteral(
            "/api/v4/users/user-1/status/custom/recent/delete"));
        QCOMPARE(QJsonDocument::fromJson(lastBody).object(), saved);
    }

    void reconnectWithMultiplePendingReplies()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        QHash<QByteArray, int> attempts;
        bool restarting = false;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                connect(socket, &QTcpSocket::readyRead, socket,
                        [&, socket, buffer] {
                    buffer->append(socket->readAll());
                    const int end = buffer->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const QByteArray line = buffer->left(
                        buffer->indexOf("\r\n"));
                    const QByteArrayList parts = line.split(' ');
                    if (parts.size() < 2 || parts.at(0) != "GET") return;
                    ++attempts[parts.at(1)];

                    if (!restarting) {
                        return;
                    }

                    const QByteArray body = QByteArrayLiteral("{\"ok\":true}");
                    socket->write(QByteArrayLiteral(
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                        "Content-Length: ") + QByteArray::number(body.size())
                        + QByteArrayLiteral("\r\nConnection: close\r\n\r\n") + body);
                    socket->flush();
                    socket->disconnectFromHost();
                });
            }
        });

        NetworkSessionContext session;
        session.setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        HTTPConnector first(&session), second(&session);
        int completed = 0;
        bool allSucceeded = true;
        for (int i = 0; i < 4; ++i) {
            NetworkRequest request(session, QStringLiteral("probe/%1").arg(i));
            auto callback = HttpResponseCallback(
                [&](const QJsonDocument& doc, const QNetworkReply& reply) {
                    allSucceeded = allSucceeded
                        && reply.error() == QNetworkReply::NoError
                        && doc.object().value(QStringLiteral("ok")).toBool();
                    ++completed;
                });
            if (i % 2 == 0) {
                first.get(request, callback);
            } else {
                second.get(request, callback);
            }
        }

        // All four QNetworkReply objects exist already, even when Qt has
        // not yet dispatched all of their HTTP/1.1 requests to the server.
        // Do not couple the restart trigger to the server's arrival order.
        QTimer::singleShot(200, &server, [&] {
            restarting = true;
            HTTPConnector::restartSessionTransports(&session);
        });

        QTRY_COMPARE_WITH_TIMEOUT(completed, 4, 10000);
        QVERIFY(allSucceeded);
        QCOMPARE(attempts.size(), 4);
        for (int i = 0; i < 4; ++i) {
            // Qt can queue requests behind an HTTP/1.1 connection, so only
            // requests that reached the mock server before restart are seen
            // twice. Every logical GET must still finish exactly once.
            const int count = attempts.value(
                QByteArrayLiteral("/api/v4/probe/")
                    + QByteArray::number(i));
            QVERIFY(count >= 1 && count <= 2);
        }
    }

    void canceledStatusMutationIsSilent_data()
    {
        QTest::addColumn<QString>("action");
        QTest::newRow("availability") << QStringLiteral("availability");
        QTest::newRow("custom-set") << QStringLiteral("set");
        QTest::newRow("custom-clear") << QStringLiteral("clear");
    }

    void canceledStatusMutationIsSilent()
    {
        QFETCH(QString, action);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        Backend backend;
        int incomingMutations = 0;
        bool restartScheduled = false;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                connect(socket, &QTcpSocket::readyRead, socket,
                        [&, socket, buffer] {
                    buffer->append(socket->readAll());
                    const int headersEnd = buffer->indexOf("\r\n\r\n");
                    if (headersEnd < 0 || restartScheduled) return;
                    const QByteArray headers = buffer->left(headersEnd);
                    int contentLength = 0;
                    for (const QByteArray& header : headers.split('\n')) {
                        if (header.trimmed().toLower().startsWith("content-length:")) {
                            contentLength = header.mid(header.indexOf(':') + 1)
                                                .trimmed().toInt();
                        }
                    }
                    if (buffer->size() < headersEnd + 4 + contentLength) return;

                    ++incomingMutations;
                    restartScheduled = true;
                    // Mimic a route change after the server received a
                    // mutation but before any HTTP response. No success or
                    // failure can be inferred from the canceled reply.
                    QTimer::singleShot(0, &backend, [&backend] {
                        HTTPConnector::restartSessionTransports(&backend.networkSession());
                    });
                });
            }
        });

        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendUser* user = backend.getStorage().addUser(
            QJsonObject {{QStringLiteral("id"), QStringLiteral("user-1")},
                         {QStringLiteral("username"), QStringLiteral("user")}},
            true);
        QVERIFY(user);
        user->status = QStringLiteral("offline");
        QSignalSpy availabilitySpy(user, &BackendUser::onStatusChanged);
        QSignalSpy customSpy(&backend, &Backend::onOwnCustomStatusChanged);

        bool finished = false;
        bool succeeded = true;
        QString reason;
        auto callback = [&](bool ok, const QString& error) {
            succeeded = ok;
            reason = error;
            finished = true;
        };
        if (action == QLatin1String("availability")) {
            backend.setOwnAvailability(QStringLiteral("online"), callback);
        } else if (action == QLatin1String("set")) {
            backend.setOwnCustomStatus(QStringLiteral("coffee"),
                QStringLiteral("Busy"), QString(), QString(), callback);
        } else {
            backend.clearOwnCustomStatus(callback);
        }

        QTRY_VERIFY_WITH_TIMEOUT(finished, 10000);
        QVERIFY(!succeeded);
        QVERIFY2(reason.isEmpty(), qPrintable(reason));
        QCOMPARE(incomingMutations, 1);
        QCOMPARE(user->status, QStringLiteral("offline"));
        QCOMPARE(availabilitySpy.size(), 0);
        QCOMPARE(customSpy.size(), 0);
    }

    void statusEndpointsAndFailedUpdate()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        int statusCode = 200;
        QByteArray lastMethod, lastPath, lastBody;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                connect(socket, &QTcpSocket::readyRead, socket,
                        [&, socket, buffer] {
                    buffer->append(socket->readAll());
                    const int end = buffer->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const QByteArray headers = buffer->left(end);
                    int contentLength = 0;
                    for (const QByteArray& header : headers.split('\n')) {
                        if (header.trimmed().toLower().startsWith("content-length:")) {
                            contentLength = header.mid(header.indexOf(':') + 1)
                                                .trimmed().toInt();
                        }
                    }
                    if (buffer->size() < end + 4 + contentLength) return;
                    const QList<QByteArray> requestParts = headers.split(' ');
                    if (requestParts.size() >= 2) {
                        lastMethod = requestParts.at(0);
                        lastPath = requestParts.at(1);
                    }
                    lastBody = buffer->mid(end + 4, contentLength);
                    socket->write(
                        QByteArray("HTTP/1.1 ") + QByteArray::number(statusCode)
                        + (statusCode == 200 ? " OK\r\n" : " Internal Server Error\r\n")
                        + "Content-Type: application/json\r\n"
                          "Content-Length: 2\r\nConnection: close\r\n\r\n{}");
                    socket->flush();
                    socket->disconnectFromHost();
                });
            }
        });

        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendUser* user = backend.getStorage().addUser(
            QJsonObject {{QStringLiteral("id"), QStringLiteral("user-1")},
                         {QStringLiteral("username"), QStringLiteral("user")}},
            true);
        QVERIFY(user);
        user->status = QStringLiteral("online");
        QSignalSpy availabilitySignal(user, &BackendUser::onStatusChanged);
        QSignalSpy customSignal(&backend, &Backend::onOwnCustomStatusChanged);

        bool finished = false, succeeded = false;
        backend.setOwnAvailability(QStringLiteral("away"),
            [&](bool ok, const QString&) { succeeded = ok; finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(succeeded);
        QCOMPARE(lastMethod, QByteArray("PUT"));
        QVERIFY(lastPath.endsWith("/users/user-1/status"));
        QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                     .value(QStringLiteral("status")).toString(),
                 QStringLiteral("away"));
        QCOMPARE(user->status, QStringLiteral("away"));
        QCOMPARE(availabilitySignal.size(), 1);

        finished = false;
        backend.setOwnCustomStatus(QStringLiteral("coffee"),
            QStringLiteral("Concentrating"), QStringLiteral("one_hour"), {},
            [&](bool ok, const QString&) { succeeded = ok; finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(succeeded);
        QCOMPARE(lastMethod, QByteArray("PUT"));
        QVERIFY(lastPath.endsWith("/users/user-1/status/custom"));
        QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                     .value(QStringLiteral("duration")).toString(),
                 QStringLiteral("one_hour"));
        QCOMPARE(user->props.customStatus.text, QStringLiteral("Concentrating"));
        QCOMPARE(customSignal.size(), 1);

        // Mattermost allows a status with just an emoji and no text.
        finished = false;
        backend.setOwnCustomStatus(QStringLiteral("coffee"), QString(),
            QStringLiteral("one_hour"), {},
            [&](bool ok, const QString&) { succeeded = ok; finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(succeeded);
        QCOMPARE(lastMethod, QByteArray("PUT"));
        QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                     .value(QStringLiteral("emoji")).toString(),
                 QStringLiteral("coffee"));
        QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                     .value(QStringLiteral("text")).toString(), QString());
        QCOMPARE(user->props.customStatus.emoji, QStringLiteral("coffee"));
        QVERIFY(user->props.customStatus.text.isEmpty());
        QCOMPARE(customSignal.size(), 2);

        // The Mattermost server rejects a duration without expires_at.
        // Exercise the actual PUT payload rather than only checking the UI.
        const auto expiryFromLastRequest = [&] {
            const QJsonObject body = QJsonDocument::fromJson(lastBody).object();
            return QDateTime::fromString(
                body.value(QStringLiteral("expires_at")).toString(),
                Qt::ISODateWithMs);
        };
        // Both mixed and emoji-only custom statuses use the same wire format.
        QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                     .value(QStringLiteral("duration")).toString(),
                 QStringLiteral("one_hour"));
        const QDateTime firstExpiry = expiryFromLastRequest();
        QVERIFY(firstExpiry.isValid());
        QCOMPARE(firstExpiry.timeSpec(), Qt::UTC);
        QCOMPARE(user->props.customStatus.expiresAt,
                 firstExpiry.toString(Qt::ISODateWithMs));
        QVERIFY(firstExpiry > QDateTime::currentDateTimeUtc());

        const struct { const char* duration; int seconds; } fixedDurations[] = {
            {"thirty_minutes", 30 * 60},
            {"four_hours", 4 * 60 * 60}
        };
        for (const auto& option : fixedDurations) {
            const QDateTime before = QDateTime::currentDateTimeUtc();
            finished = false;
            backend.setOwnCustomStatus(QStringLiteral("coffee"), QStringLiteral("Busy"),
                QString::fromLatin1(option.duration), {},
                [&](bool ok, const QString&) { succeeded = ok; finished = true; });
            QTRY_VERIFY(finished);
            QVERIFY(succeeded);
            QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                         .value(QStringLiteral("duration")).toString(),
                     QString::fromLatin1(option.duration));
            const QDateTime expiry = expiryFromLastRequest();
            QVERIFY(expiry.isValid());
            QCOMPARE(expiry.timeSpec(), Qt::UTC);
            QCOMPARE(user->props.customStatus.expiresAt,
                     expiry.toString(Qt::ISODateWithMs));
            // Like the official web app, fixed durations round to a full minute.
            QVERIFY(expiry >= before.addSecs(option.seconds - 60));
            QVERIFY(expiry <= QDateTime::currentDateTimeUtc().addSecs(option.seconds));
            QCOMPARE(expiry.time().second(), 0);
            QCOMPARE(expiry.time().msec(), 0);
        }

        const QString calendarDurations[] = {
            QStringLiteral("today"), QStringLiteral("this_week")
        };
        for (const QString& value : calendarDurations) {
            const QDate today = QDate::currentDate();
            finished = false;
            backend.setOwnCustomStatus(QStringLiteral("coffee"), QStringLiteral("Busy"),
                value, {},
                [&](bool ok, const QString&) { succeeded = ok; finished = true; });
            QTRY_VERIFY(finished);
            QVERIFY(succeeded);
            const QDateTime expiry = expiryFromLastRequest();
            QVERIFY(expiry.isValid());
            QCOMPARE(expiry.timeSpec(), Qt::UTC);
            QCOMPARE(user->props.customStatus.expiresAt,
                     expiry.toString(Qt::ISODateWithMs));
            if (value == QLatin1String("today")) {
                QCOMPARE(expiry, QDateTime(today.addDays(1), QTime(0, 0)).toUTC());
            } else {
                const int firstDay = int(QLocale().firstDayOfWeek());
                const int daysUntilLastDay =
                    (firstDay + 6 - today.dayOfWeek() + 7) % 7;
                QCOMPARE(expiry, QDateTime(today.addDays(daysUntilLastDay),
                                           QTime(23, 59, 59, 999)).toUTC());
            }
        }

        const QString selectedExpiry = QDateTime::currentDateTimeUtc()
                                           .addDays(2).toString(Qt::ISODateWithMs);
        finished = false;
        backend.setOwnCustomStatus(QStringLiteral("coffee"), QStringLiteral("Busy"),
            QStringLiteral("date_and_time"), selectedExpiry,
            [&](bool ok, const QString&) { succeeded = ok; finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(succeeded);
        QCOMPARE(QJsonDocument::fromJson(lastBody).object()
                     .value(QStringLiteral("duration")).toString(),
                 QStringLiteral("date_and_time"));
        const QDateTime explicitResult = expiryFromLastRequest();
        QVERIFY(explicitResult.isValid());
        QCOMPARE(explicitResult.toString(Qt::ISODateWithMs), selectedExpiry);
        QCOMPARE(user->props.customStatus.expiresAt, selectedExpiry);

        // A status without automatic clearing must not gain an expiry.
        finished = false;
        backend.setOwnCustomStatus(QStringLiteral("coffee"), QStringLiteral("Busy"),
            QString(), QString(),
            [&](bool ok, const QString&) { succeeded = ok; finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(succeeded);
        const QJsonObject indefiniteBody = QJsonDocument::fromJson(lastBody).object();
        QVERIFY(!indefiniteBody.contains(QStringLiteral("duration")));
        QVERIFY(!indefiniteBody.contains(QStringLiteral("expires_at")));
        QVERIFY(user->props.customStatus.expiresAt.isEmpty());
        const int successfulCustomUpdates = customSignal.size();

        statusCode = 500;
        finished = false;
        QString failureReason;
        backend.setOwnAvailability(QStringLiteral("dnd"),
            [&](bool ok, const QString& error) {
                succeeded = ok;
                failureReason = error;
                finished = true;
            });
        QTRY_VERIFY(finished);
        QVERIFY(!succeeded);
        QVERIFY(!failureReason.isEmpty()); // Real server errors are reportable.
        QCOMPARE(user->status, QStringLiteral("away"));
        QCOMPARE(availabilitySignal.size(), 1);

        statusCode = 200;
        finished = false;
        backend.clearOwnCustomStatus(
            [&](bool ok, const QString&) { succeeded = ok; finished = true; });
        QTRY_VERIFY(finished);
        QVERIFY(succeeded);
        QCOMPARE(lastMethod, QByteArray("DELETE"));
        QVERIFY(lastPath.endsWith("/users/user-1/status/custom"));
        QVERIFY(user->props.customStatus.text.isEmpty());
        QCOMPARE(customSignal.size(), successfulCustomUpdates + 1);
        QVERIFY(user->props.customStatus.emoji.isEmpty());
    }
};

QTEST_MAIN(OwnStatusTest)
#include "OwnStatusTest.moc"
