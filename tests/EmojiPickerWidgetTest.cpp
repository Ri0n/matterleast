#include <optional>
#include <memory>

#include <QApplication>
#include <QImage>
#include <QLineEdit>
#include <QScopeGuard>
#include "ui/ButtonFeedback.h"
#include "graphics/AppearancePalette.h"
#include <QPointer>
#include <QTemporaryDir>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "PreviewHttpServer.h"
#include "backend/CustomEmojiService.h"
#include "backend/NetworkSessionContext.h"
#include <QStackedWidget>
#include <QtTest>

#include "Settings.h"
#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/emoji/EmojiInfo.h"
#include "backend/emoji/EmojiRegistry.h"
#include "choose-emoji-dialog/EmojiPickerWidget.h"
#include "choose-emoji-dialog/ChooseEmojiDialog.h"
#include "options/MLOptions.h"
#include "reactions/ReactionUsageTracker.h"
#include <QUuid>

using namespace Mattermost;

class EmojiPickerWidgetTest : public QObject
{
    Q_OBJECT

private slots:
    void dialogRequestsRetainTheirOwnAccountAndRequester()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("first"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("second"));
        auto firstSession = AccountTestSession::create(first);
        auto secondSession = AccountTestSession::create(second);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        first.emojiRegistry().addCustomEmoji("server_one", dir.filePath("one.png"));
        second.emojiRegistry().addCustomEmoji("server_two", dir.filePath("two.png"));
        QWidget owner;
        QWidget otherOwner;
        QWidget firstRequester(&owner);
        QWidget secondRequester(&otherOwner);
        owner.show();
        otherOwner.show();
        int firstCalls = 0;
        int secondCalls = 0;
        const auto chooser = [] {
            for (auto* widget : QApplication::topLevelWidgets())
                if (auto* dialog = qobject_cast<ChooseEmojiDialog*>(widget))
                    return dialog;
            return static_cast<ChooseEmojiDialog*>(nullptr);
        };
        const auto customPage = [](EmojiPickerWidget* picker) {
            return picker->findChild<QWidget*>(
                QStringLiteral("tab") + QString::number(EmojiCategory::custom));
        };
        const auto hasEmoji = [](QWidget* page, const QString& name) {
            if (!page) return false;
            for (auto* button : page->findChildren<QPushButton*>())
                if (button->property("mattermostEmojiName").toString() == name)
                    return true;
            return false;
        };
        const auto savedColors = selectionColors();
        const auto restoreColors = qScopeGuard([savedColors] { selectionColors() = savedColors; });
        selectionColors() = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish")).selection;
        ChooseEmojiDialog::showFor(first.emojiRegistry(), firstSession.get(), firstRequester,
                                    [&firstCalls](Emoji) { ++firstCalls; });
        auto* dialog = chooser();
        QVERIFY(dialog);
        auto* picker = dialog->findChild<EmojiPickerWidget*>();
        QVERIFY(picker);
        auto* search = picker->findChild<QLineEdit*>();
        QVERIFY(search);
        QCOMPARE(search->palette().color(QPalette::Base), selectionColors().menuBackground);
        QCOMPARE(search->palette().color(QPalette::PlaceholderText), selectionColors().menuMuted);
        QCOMPARE(dialog->palette().color(QPalette::WindowText), selectionColors().menuNormalText);
        auto* smileys = picker->findChild<QWidget*>("tab0");
        QVERIFY(smileys);
        auto* stack = picker->findChild<QStackedWidget*>();
        QVERIFY(stack);
        QVERIFY(!hasEmoji(customPage(picker), "server_one"));
        stack->setCurrentWidget(customPage(picker));
        QVERIFY(hasEmoji(customPage(picker), "server_one"));
        QVERIFY(!hasEmoji(customPage(picker), "server_two"));
        emit picker->emojiChosen({QStringLiteral("eyes"), QStringLiteral("eyes")});
        QCOMPARE(firstCalls, 1);
        ChooseEmojiDialog::showFor(second.emojiRegistry(), secondSession.get(), secondRequester,
                                    [&secondCalls](Emoji) { ++secondCalls; });
        QCOMPARE(chooser(), dialog);
        QCOMPARE(dialog->findChild<EmojiPickerWidget*>(), picker);
        QCOMPARE(picker->findChild<QWidget*>("tab0"), smileys);
        // Equal-sized custom catalogs must still be updated on account switch.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!hasEmoji(customPage(picker), "server_one"));
        QVERIFY(hasEmoji(customPage(picker), "server_two"));
        emit picker->emojiChosen({QStringLiteral("eyes"), QStringLiteral("eyes")});
        QCOMPARE(firstCalls, 1);
        QCOMPARE(secondCalls, 1);
        auto* temporaryRequester = new QWidget(&otherOwner);
        ChooseEmojiDialog::showFor(second.emojiRegistry(), secondSession.get(), *temporaryRequester,
                                    [&secondCalls](Emoji) { ++secondCalls; });
        delete temporaryRequester;
        QVERIFY(!dialog->isVisible());
        emit picker->emojiChosen({QStringLiteral("eyes"), QStringLiteral("eyes")});
        QCOMPARE(secondCalls, 1);
    }

    void retainedCatalogSurvivesTransportReplacement()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("retained"));
        auto& registry = account.emojiRegistry();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // A replacement resolver correctly drops missing cache files. The
        // retained-catalog test needs a real cached image, not a dangling path.
        const QString imagePath = dir.filePath("retained.png");
        QImage image(16, 16, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(imagePath));
        registry.addCustomEmoji("retained_emoji", imagePath);
        EmojiPickerWidget picker;
        auto first = AccountTestSession::create(account);
        picker.setContext(&registry, first.get());
        picker.prepare();
        const auto pageName = QStringLiteral("tab") + QString::number(EmojiCategory::custom);
        auto* page = picker.findChild<QWidget*>(pageName);
        QVERIFY(page);
        picker.findChild<QStackedWidget*>()->setCurrentWidget(page);
        const auto hasRetained = [page] {
            for (auto* button : page->findChildren<QPushButton*>())
                if (button->property("mattermostEmojiName").toString() == QStringLiteral("retained_emoji"))
                    return true;
            return false;
        };
        QVERIFY(hasRetained());
        first.reset();
        QCOMPARE(picker.findChild<QWidget*>(pageName), page);
        QVERIFY(hasRetained());
        auto replacement = AccountTestSession::create(account);
        picker.setContext(&registry, replacement.get());
        QCOMPARE(picker.findChild<QWidget*>(pageName), page);
        QVERIFY(hasRetained());
    }

    void customPagesFollowScrollAndKeepSelection()
    {
        Test::PreviewHttpServer server;
        QVERIFY(server.isListening());
        SingleAccountTestSession fixture(QStringLiteral("catalog"));
        fixture.backend.networkSession().setHost(server.host());
        auto& registry = fixture.account.emojiRegistry();
        auto& service = CustomEmojiService::instance(fixture.backend);
        QSignalSpy pages(&service, &CustomEmojiService::browsePageReady);
        EmojiPickerWidget picker;
        picker.setContext(&registry, &fixture.backend);
        picker.prepare();
        picker.resize(340, 180);
        picker.show();
        auto* stack = picker.findChild<QStackedWidget*>();
        QVERIFY(stack);
        auto* page = stack->widget(stack->count() - 1);
        auto* area = page->findChild<QScrollArea*>();
        QVERIFY(area);
        auto* bar = area->verticalScrollBar();
        const auto path = [](int page) {
            return QStringLiteral("/api/v4/emoji?page=%1&per_page=60&sort=name").arg(page);
        };
        const auto reply = [&server](int start, int count) {
            QJsonArray entries;
            for (int i = start; i < start + count; ++i) {
                entries.append(QJsonObject{{"id", QStringLiteral("id%1").arg(i)},
                                           {"name", QStringLiteral("item_%1").arg(i)}});
            }
            const auto data = QJsonDocument(entries).toJson(QJsonDocument::Compact);
            server.held->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                               "Connection: close\r\nContent-Length: " + QByteArray::number(data.size())
                               + "\r\n\r\n" + data);
            server.held->disconnectFromHost();
            server.held.clear();
        };
        server.holdPath = path(0);
        stack->setCurrentWidget(page);
        QTRY_VERIFY(server.held);
        reply(0, 60);
        server.holdPath = path(1);
        QTRY_COMPARE(pages.size(), 1);
        QTRY_VERIFY(bar->maximum() > 0);
        QCOMPARE(stack->currentWidget(), page);
        QCOMPARE(server.requests.count(path(1)), 0);
        const int previous = bar->maximum();
        bar->setValue(previous);
        QTRY_VERIFY(server.held);
        reply(60, 25);
        QTRY_COMPARE(pages.size(), 2);
        QTRY_VERIFY(bar->maximum() > previous);
        QCOMPARE(bar->value(), previous);
        bar->setValue(bar->maximum());
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        registry.addCustomEmoji("item_84", dir.filePath("last.png"));
        const auto hasLast = [page] {
            for (auto* button : page->findChildren<QPushButton*>())
                if (button->isVisible() && button->toolTip() == QStringLiteral("item_84"))
                    return true;
            return false;
        };
        QTRY_VERIFY(hasLast());
        QCOMPARE(stack->currentWidget(), page);
        QCOMPARE(server.requests.count(path(1)), 1);
        QCOMPARE(server.requests.count(path(2)), 0);
        bar->setValue(0);
        QVERIFY(!hasLast());
    }

    void reactionRankingIsIndependentPerServer()
    {
        const QString base = QStringLiteral("https://") + QUuid::createUuid().toString(QUuid::WithoutBraces)
            + QStringLiteral(".example.invalid/");
        auto& first = ReactionUsageTracker::instance(base + QStringLiteral("a"));
        auto& second = ReactionUsageTracker::instance(base + QStringLiteral("b"));
        QVERIFY(&first != &second);
        QCOMPARE(&first, &ReactionUsageTracker::instance(base + QStringLiteral("a/")));
        const auto before = second.topNames();
        first.recordUse(QStringLiteral("server_specific_emoji"));
        QCOMPARE(first.topNames(1), QStringList{QStringLiteral("server_specific_emoji")});
        QCOMPARE(second.topNames(), before);
        second.recordUse(QStringLiteral("different_custom_emoji"));
        QCOMPARE(second.topNames(1), QStringList{QStringLiteral("different_custom_emoji")});
        QCOMPARE(first.topNames(1), QStringList{QStringLiteral("server_specific_emoji")});
    }

    void skinToneModelIsStrict()
    {
        const auto variants =
            EmojiInfo::skinToneVariantsByName(QStringLiteral("+1"));
        QCOMPARE(static_cast<int>(variants.size()),
                 static_cast<int>(EmojiSkinTone::COUNT));
        QCOMPARE(variants.at(EmojiSkinTone::medium).name,
                 QStringLiteral("+1_medium_skin_tone"));
        QCOMPARE(variants.at(EmojiSkinTone::medium).unicodeString,
                 QString::fromUtf8("👍🏽"));

        QVERIFY(EmojiInfo::skinToneVariantsByName(
                    QStringLiteral("eyes")).isEmpty());
        QVERIFY(!EmojiInfo::resolveBuiltInByName(
            QStringLiteral("eyes_medium_skin_tone")));
    }

    void genderPreferenceUsesRealWireVariants()
    {
        const QStringList expected{QStringLiteral("shrug"), QStringLiteral("man-shrugging"),
            QStringLiteral("woman-shrugging")};
        QCOMPARE(EmojiInfo::genderFamily(QStringLiteral("shrug")), expected);
        QCOMPARE(EmojiInfo::genderFamily(QStringLiteral("woman-shrugging")), expected);
        QCOMPARE(EmojiInfo::preferredGenderName(QStringLiteral("technologist"), EmojiGender::male),
                 QStringLiteral("male-technologist"));
        QCOMPARE(EmojiInfo::preferredGenderName(QStringLiteral("shrug"), EmojiGender::female),
                 QStringLiteral("woman-shrugging"));
        QCOMPARE(EmojiInfo::preferredGenderName(QStringLiteral("man-shrugging"), EmojiGender::female),
                 QStringLiteral("man-shrugging"));
        QVERIFY(EmojiInfo::genderFamily(QStringLiteral("+1")).isEmpty());

        auto* options = MLOptions::instance();
        const int previous = options->value<int>(EMOJI_DEFAULT_GENDER, EMOJI_DEFAULT_GENDER_DEFAULT);
        options->setValue<int>(EMOJI_DEFAULT_GENDER, EmojiGender::female);
        EmojiPickerWidget picker;
        picker.prepare();
        auto* stack = picker.findChild<QStackedWidget*>();
        QVERIFY(stack);
        auto* people = stack->widget(1);
        QVERIFY(people);
        QVERIFY(people->findChildren<QPushButton*>().isEmpty());
        stack->setCurrentWidget(people);
        QPushButton* shrug = nullptr;
        for (auto* button : people->findChildren<QPushButton*>()) {
            const auto base = button->property("mattermostEmojiBaseName").toString();
            QVERIFY(base != QStringLiteral("man-shrugging") && base != QStringLiteral("woman-shrugging"));
            if (base == QStringLiteral("shrug"))
                shrug = button;
        }
        QVERIFY(shrug);
        QVERIFY(shrug->property("mattermostEmojiName").toString().startsWith(QStringLiteral("woman-shrugging")));
        options->setValue<int>(EMOJI_DEFAULT_GENDER, previous);
    }

    void appliesDefaultToneAndOffersLongPressOverride()
    {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
            QSKIP("Qt Windows offscreen does not reliably synthesize popup mouse interaction");
        }
#endif
        auto* options = MLOptions::instance();
        const int previousTone = options->value<int>(
            EMOJI_DEFAULT_SKIN_TONE,
            EMOJI_DEFAULT_SKIN_TONE_DEFAULT);
        options->setValue<int>(
            EMOJI_DEFAULT_SKIN_TONE,
            EmojiSkinTone::medium);

        EmojiRegistry registry;
        EmojiPickerWidget picker;
        picker.setContext(&registry, nullptr);
        picker.prepare();
        picker.resize(560, 420);
        picker.show();
        QApplication::processEvents();

        auto* stack = picker.findChild<QStackedWidget*>();
        QVERIFY(stack);
        // People is the second visible emoji category (Component has no tab).
        stack->setCurrentIndex(1);
        QApplication::processEvents();

        QPushButton* thumb = nullptr;
        const auto buttons = picker.findChildren<QPushButton*>();
        for (QPushButton* button : buttons) {
            if (button->property("mattermostEmojiBaseName").toString()
                == QStringLiteral("+1")) {
                thumb = button;
                break;
            }
        }
        QVERIFY(thumb);
        QCOMPARE(thumb->text(), QString::fromUtf8("👍🏽"));

        std::optional<Emoji> chosen;
        connect(&picker, &EmojiPickerWidget::emojiChosen,
                this, [&chosen](const Emoji& emoji) {
            chosen = emoji;
        });

        thumb->click();
        QVERIFY(chosen);
        QCOMPARE(chosen->name, QStringLiteral("+1_medium_skin_tone"));
        QCOMPARE(chosen->unicodeString, QString::fromUtf8("👍🏽"));

        QScrollArea* peopleScroll = nullptr;
        const auto scrollAreas = picker.findChildren<QScrollArea*>();
        for (QScrollArea* area : scrollAreas) {
            if (area && area->widget()
                && area->widget()->isAncestorOf(thumb)) {
                peopleScroll = area;
                break;
            }
        }
        QVERIFY(peopleScroll);
        peopleScroll->ensureWidgetVisible(thumb, 0, 0);
        QApplication::processEvents();
        QVERIFY(thumb->isVisible());

        chosen.reset();
        QTest::mousePress(thumb, Qt::LeftButton);

        const auto findSkinTonePopup = []() -> QWidget* {
            const auto topLevels = QApplication::topLevelWidgets();
            for (QWidget* widget : topLevels) {
                if (widget
                    && widget->objectName()
                        == QStringLiteral("emojiSkinTonePopup")) {
                    return widget;
                }
            }
            return nullptr;
        };

        QTRY_VERIFY_WITH_TIMEOUT(
            findSkinTonePopup() != nullptr,
            QApplication::startDragTime() + 1000);
        QWidget* popup = findSkinTonePopup();
        QVERIFY(popup);

        const auto toneButtons =
            popup->findChildren<QPushButton*>(
                QStringLiteral("emojiSkinToneOption"));
        QCOMPARE(static_cast<int>(toneButtons.size()),
                 static_cast<int>(EmojiSkinTone::COUNT));

        QPushButton* dark = nullptr;
        for (QPushButton* button : toneButtons) {
            if (button->text() == QString::fromUtf8("👍🏿")) {
                dark = button;
                break;
            }
        }
        QVERIFY(dark);
        QTest::mouseClick(dark, Qt::LeftButton);
        QVERIFY(chosen);
        QCOMPARE(chosen->name, QStringLiteral("+1_dark_skin_tone"));
        QCOMPARE(chosen->unicodeString, QString::fromUtf8("👍🏿"));

        QCOMPARE(options->value<int>(
                     EMOJI_DEFAULT_SKIN_TONE,
                     EMOJI_DEFAULT_SKIN_TONE_DEFAULT),
                 static_cast<int>(EmojiSkinTone::medium));

        options->setValue<int>(EMOJI_DEFAULT_SKIN_TONE, previousTone);
    }
};

QTEST_MAIN(EmojiPickerWidgetTest)
#include "EmojiPickerWidgetTest.moc"
