#include <QtTest>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QStyleOptionMenuItem>
#include "ui/FocusColor.h"
#include <QProxyStyle>
#include <QPixmap>
#include <QGroupBox>
#include <QComboBox>
#include <QLineEdit>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QPushButton>
#include <QCheckBox>
#include <QRadioButton>
#include <QTextDocument>
#include <QStyle>
#include <QScrollArea>
#include <QScrollBar>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QSpinBox>
#include <QFontComboBox>
#include <QUuid>
#include <QSlider>
#include <QPaintEvent>
#include <QTabBar>
#include <QTabWidget>
#include "settings-form/SettingsForm.h"
#include "graphics/AppearancePalette.h"
#include "options/AppearanceCatalog.h"
#include "settings-form/WidgetsRenderer.h"
#include "options/ApplicationSettings.h"
#include <memory>

#include "Settings.h"
#include "options/MLOptions.h"
#include "notifications/RootNotificationPolicy.h"
#include "ui/ApplicationFont.h"
#include "ui/ApplicationAppearance.h"

using namespace Mattermost;

class ApplicationFontTest final : public QObject
{
    Q_OBJECT
    QFont systemFont;

private slots:
    void activityTable()
    {
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        // Preserve sparse legacy ranks, including ties across the divider.
        QVariantMap saved;
        for (const auto& rule : ActivitySettings) {
            saved.insert(rule.enabled, rule.enabledDefault);
            saved.insert(rule.priority, rule.priorityDefault == 4 ? 99 : rule.priorityDefault);
        }
        saved[ActivitySettings[7].priority] = 99;
        // Keep an explicitly saved personal-mention group even after its default changes.
        saved[ActivitySettings[12].enabled] = false;
        saved[ActivitySettings[12].priority] = 1;
        int writes = 0;
        SettingsForm::Form session(form->fields(), [&](const QVariantMap& field) {
            return saved.value(field.value("key").toString(), field.value("default"));
        }, [&](const QVariantMap& changes) {
            ++writes;
            for (auto it = changes.cbegin(); it != changes.cend(); ++it) saved.insert(it.key(), it.value());
            return true;
        });
        const auto original = session.values();
        QScrollArea scroll;
        scroll.setWidgetResizable(true);
        auto* page = SettingsForm::renderWidgets(session, QStringLiteral("sidebar"));
        scroll.setWidget(page);
        auto* tabs = qobject_cast<QTabWidget*>(page);
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(tabs->tabText(0), QStringLiteral("General"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("Activity"));
        QVERIFY(tabs->widget(0)->findChild<QCheckBox*>(SIDEBAR_COMPACT));
        QVERIFY(tabs->widget(0)->findChild<QCheckBox*>(SHOW_UNREAD_IN_COLLAPSED));
        QVERIFY(tabs->widget(0)->findChild<QSpinBox*>(CHANNEL_TREE_DAYS));
        QVERIFY(tabs->widget(0)->findChild<QCheckBox*>(UNREAD_MODE_IGNORE_WHILE_FILTERING));
        auto* compact = tabs->widget(1)->findChild<QCheckBox*>(ACTIVITY_COMPACT);
        QVERIFY(compact);
        tabs->setCurrentIndex(1);
        scroll.resize(582, 530);
        scroll.show();
        QCoreApplication::processEvents();
        auto* list = tabs->widget(1)->findChild<QTreeWidget*>("rankedList");
        auto* split = page->findChild<QToolButton*>("splitRankedGroup");
        auto* reset = page->findChild<QToolButton*>("resetRankedOrder");
        auto* divider = page->findChild<QToolButton*>("toggleRankedDivider");
        QVERIFY(list && list->isVisible() && split && reset && divider);
        QCOMPARE(split->y(), divider->y());
        QCOMPARE(reset->y(), divider->y());
        QVERIFY(reset->geometry().bottom() < list->y());
        QCOMPARE(scroll.horizontalScrollBar()->maximum(), 0);
        QCOMPARE(list->frameShape(), QFrame::NoFrame);
        QVERIFY(!tabs->widget(1)->findChild<QGroupBox*>());
        QCOMPARE(scroll.verticalScrollBar()->maximum(), 0);
        const int initialHeight = list->height();
        scroll.resize(582, 800);
        QCoreApplication::processEvents();
        QVERIFY(list->height() > initialHeight);
        QCOMPARE(list->topLevelItemCount(), 6);
        QCOMPARE(list->topLevelItem(0)->childCount(), 5);
        QCOMPARE(list->topLevelItem(3)->childCount(), 0);
        QCOMPARE(list->topLevelItem(5)->childCount(), 5);
        QCOMPARE(list->topLevelItem(5)->child(4)->text(0), QStringLiteral("Unread personal mentions"));
        QCOMPARE(session.values(), original);
        QVERIFY(session.apply());
        QCOMPARE(writes, 0);
        const auto move = [list](QTreeWidgetItem* item, Qt::Key key) {
            list->setCurrentItem(item);
            QTest::keyClick(list, key, Qt::AltModifier);
        };
        const auto rank = [&](int index) { return session.values().value(ActivitySettings[index].priority).toInt(); };
        const auto first = [&](int index) { return session.values().value(ActivitySettings[index].enabled).toBool(); };
        QSignalSpy edits(&session, &SettingsForm::Form::valuesChanged);
        auto* viewport = list->viewport();
        const auto movePointer = [viewport](QPoint point) {
            QMouseEvent motion(QEvent::MouseMove, QPointF(point), QPointF(viewport->mapToGlobal(point)),
                               Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(viewport, &motion);
        };
        const auto drag = [&](QTreeWidgetItem* source, QTreeWidgetItem* target) {
            const auto start = list->visualItemRect(source).center();
            const auto finish = list->visualItemRect(target).center();
            QTest::mousePress(viewport, Qt::LeftButton, {}, start);
            movePointer(finish);
            QTest::mouseRelease(viewport, Qt::LeftButton, {}, finish);
        };
        auto* draggedGroup = list->topLevelItem(0);
        auto* neighbour = list->topLevelItem(1);
        const auto start = list->visualItemRect(draggedGroup).center();
        const auto originalRect = list->visualItemRect(neighbour);
        const int height = list->visualItemRect(neighbour->child(0)).bottom() - originalRect.top() + 1;
        const auto finish = start + QPoint(0, height);
        QTest::mousePress(viewport, Qt::LeftButton, {}, start);
        movePointer(finish);
        auto* preview = list->window()->findChild<QLabel*>("reorderPreview");
        QVERIFY(preview && preview->isVisible());
        QCOMPARE(preview->height(), originalRect.top());
        QCOMPARE(preview->mapToGlobal(preview->rect().topLeft()).y(),
                 viewport->mapToGlobal(QPoint(0, height)).y());
        QTRY_COMPARE(list->visualItemRect(neighbour).top(), 0);
        QVERIFY(edits.isEmpty());
        movePointer(start);
        movePointer(finish);
        QTest::keyClick(list, Qt::Key_Escape);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, finish);
        QVERIFY(!list->window()->findChild<QLabel*>("reorderPreview"));
        QCOMPARE(list->visualItemRect(neighbour), originalRect);
        QCOMPARE(session.values(), original);
        QTest::mousePress(viewport, Qt::LeftButton, {}, start);
        movePointer(finish);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, finish);
        QCOMPARE(edits.size(), 1);
        const auto reordered = session.values();
        tabs->setCurrentIndex(0);
        tabs->setCurrentIndex(1);
        QCOMPARE(session.values(), reordered);
        QVERIFY(rank(5) > rank(0));
        QCOMPARE(rank(0), rank(4));
        QCOMPARE(rank(7), 99);
        drag(list->topLevelItem(1)->child(0), list->topLevelItem(2)->child(0));
        QCOMPARE(rank(0), rank(6));
        QCOMPARE(list->currentItem()->parent()->childCount(), 2);
        QVERIFY(split->isEnabled());
        split->click();
        QVERIFY(rank(0) < rank(6));
        QVERIFY(first(0));
        move(list->currentItem(), Qt::Key_Down);
        QVERIFY(!first(0));
        QCOMPARE(rank(0), rank(7));
        QVERIFY(session.discard());
        QCOMPARE(writes, 0);
        QCOMPARE(session.values(), original);
        // Reordering a tie moves its neighbours before release, then changes
        // only the editor order, preserving sparse ranks and implicit lines.
        auto* tied = list->topLevelItem(0);
        const auto sourceRect = list->visualItemRect(tied->child(0));
        const auto destination = list->visualItemRect(tied->child(2)).center();
        const auto movedTitle = tied->child(0)->text(0);
        QTest::mousePress(viewport, Qt::LeftButton, {}, sourceRect.center());
        movePointer(destination);
        QTRY_COMPARE(list->visualItemRect(tied->child(1)).top(), sourceRect.top());
        QTRY_COMPARE(list->visualItemRect(tied->child(2)).height(), 2 * sourceRect.height());
        QCOMPARE(session.values(), original);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, destination);
        QCOMPARE(list->topLevelItem(0)->child(2)->text(0), movedTitle);
        auto withoutOrder = session.values();
        withoutOrder.insert(ACTIVITY_CATEGORY_ORDER, original.value(ACTIVITY_CATEGORY_ORDER));
        QCOMPARE(withoutOrder, original);
        drag(list->topLevelItem(0)->child(2), list->topLevelItem(0)->child(0));
        QCOMPARE(list->topLevelItem(0)->child(0)->text(0), movedTitle);
        QVERIFY(session.discard());
        QCOMPARE(session.values(), original);
        const auto checkLines = [&](int mask) {
            auto expected = original;
            expected.insert(ACTIVITY_DIVIDERS, mask);
            QCOMPARE(session.values(), expected);
        };
        move(list->topLevelItem(3), Qt::Key_Up);
        checkLines(2);
        list->setCurrentItem(list->topLevelItem(0));
        divider->click();
        checkLines(3);
        QCOMPARE(list->topLevelItemCount(), 7);
        QCOMPARE(list->currentItem(), list->topLevelItem(1));
        divider->click();
        checkLines(2);
        QTest::keyClick(list, Qt::Key_Delete);
        checkLines(2);
        list->setCurrentItem(list->topLevelItem(2));
        QTest::keyClick(list, Qt::Key_Delete);
        checkLines(0);
        QCOMPARE(list->topLevelItemCount(), 5);
        list->setCurrentItem(list->topLevelItem(0));
        divider->click();
        drag(list->topLevelItem(1), list->topLevelItem(2)->child(0));
        checkLines(2);
        list->setCurrentItem(list->topLevelItem(0));
        divider->click();
        checkLines(3);
        QVERIFY(session.apply());
        QCOMPARE(writes, 1);
        const auto edited = session.values();
        session.reload();
        QCOMPARE(session.values(), edited);
        QCOMPARE(list->topLevelItemCount(), 7);
        QCOMPARE(list->topLevelItem(1)->childCount(), 0);
        QCOMPARE(list->topLevelItem(3)->childCount(), 0);
        compact->click();
        reset->click();
        QCOMPARE(compact->isChecked(), !edited.value(ACTIVITY_COMPACT).toBool());
        QCOMPARE(list->topLevelItemCount(), 5);
        QCOMPARE(list->topLevelItem(0)->childCount(), 6);
        QCOMPARE(list->topLevelItem(0)->child(5)->text(0), QStringLiteral("Unread personal mentions"));
        QSet<QString> keys;
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            auto* group = list->topLevelItem(i);
            for (int j = 0; j < group->childCount(); ++j)
                keys.insert(group->child(j)->data(0, Qt::UserRole).toString());
        }
        QCOMPARE(int(keys.size()), int(std::size(ActivitySettings)));
        for (const auto& rule : ActivitySettings) {
            QVERIFY(keys.contains(rule.priority));
            QCOMPARE(session.values().value(rule.enabled).toBool(), rule.enabledDefault);
            QCOMPARE(session.values().value(rule.priority).toInt(), rule.priorityDefault);
        }
        QVERIFY(session.discard());
        QCOMPARE(session.values(), edited);
        drag(list->topLevelItem(0)->child(0), list->topLevelItem(0)->child(1));
        QVERIFY(session.apply());
        reset->click();
        QCOMPARE(list->topLevelItem(0)->child(0)->text(0), movedTitle);
        session.reload();
        QCOMPARE(list->topLevelItem(0)->child(1)->text(0), movedTitle);
    }

    void serverThemeUsesOnlyGlobalBackground()
    {
        QJsonObject preference{{"category", "theme"}, {"name", ""},
                               {"value", "{\"centerChannelBg\":\"#101820\"}"}};
        QCOMPARE(serverAppearanceMode({preference}), QStringLiteral("dark"));
        preference["value"] = QStringLiteral("{\"centerChannelBg\":\"#fafafa\"}");
        QCOMPARE(serverAppearanceMode({preference}), QStringLiteral("light"));
        preference["name"] = QStringLiteral("team");
        QCOMPARE(serverAppearanceMode({preference}), QStringLiteral("default"));
        preference["name"] = QString();
        preference["value"] = QStringLiteral("invalid");
        QCOMPARE(serverAppearanceMode({preference}), QStringLiteral("default"));
        QCOMPARE(serverAppearanceMode({}), QStringLiteral("default"));
    }

    void focusColorRoundTrip()
    {
        auto palette = AppearancePalette::builtinForScheme(QStringLiteral("light"));
        QVERIFY(!palette.advancedSelection);
        palette.initializeSelection();
        QVERIFY(palette.selection.automaticHover);
        QCOMPARE(palette.selection.hoverFill(31).alpha(), 31);
        QCOMPARE(palette.selection.hoverFill(36).alpha(), 36);
        QCOMPARE(palette.selection.message.alpha(), 34);
        QCOMPARE(palette.selection.messageHover.alpha(), 40);
        QCOMPARE(palette.selection.menu, palette.accent);
        QCOMPARE(palette.selection.buttonText, palette.accentText);
        QCOMPARE(palette.selection.vimFocus, palette.accent);
        palette.selection.vimFocus = QColor("#123456");
        palette.selection.automaticHover = false;
        palette.selection.hover = QColor("#00eefaff");
        palette.selection.message = QColor("#40654321");
        palette.selection.button = QColor("#30abcdef");
        palette.selection.menu = QColor("#80ddeeff");
        AppearanceCatalog catalog;
        for (bool enabled : {true, false}) {
            palette.advancedSelection = enabled;
            auto entry = palette.toEntry(QStringLiteral("Theme A"), false);
            QVERIFY(catalog.setEntry(QStringLiteral("custom-theme-a"), entry));
            const auto restored = AppearancePalette::fromEntry(
                AppearanceCatalog::fromJson(catalog.toJson()).entry(QStringLiteral("custom-theme-a")));
            QCOMPARE(restored.selection.vimFocus, palette.selection.vimFocus);
            QCOMPARE(restored.selection.hover, palette.selection.hover);
            QCOMPARE(restored.selection.menu, palette.selection.menu);
            QCOMPARE(restored.advancedSelection, enabled);
            QCOMPARE(restored.selection.button, palette.selection.button);
            QCOMPARE(restored.selection.message, palette.selection.message);
            auto colors = entry.value("colors").toObject();
            colors.insert("selectedMenuText", "#80000000");
            entry.insert("colors", colors);
            QVERIFY(!AppearanceCatalog::validEntry(entry));
            for (const auto* key : {"selectedMenuText", "activeButton", "activeButtonText",
                                    "selectedChatMessage", "hoveredChatMessage", "automaticHover"})
                colors.remove(key);
            entry.insert("colors", colors);
            const auto legacy = AppearancePalette::fromEntry(entry);
            QCOMPARE(legacy.selection.button, palette.selection.menu);
            QCOMPARE(legacy.selection.messageHover, palette.selection.hover);
            colors.insert("hover", "invalid");
            entry.insert("colors", colors);
            QVERIFY(!AppearanceCatalog::validEntry(entry));
        }
    }

    void advancedThemeModes()
    {
        auto old = AppearancePalette::builtinForScheme("light").toEntry("Scheme A", false);
        auto malformed = old;
        auto chat = old.value("chat").toObject();
        chat.insert("threadAccents", "invalid");
        malformed.insert("chat", chat);
        QVERIFY(!AppearanceCatalog::validEntry(malformed));
        auto roles = old.value("colors").toObject();
        roles.remove("advanced");
        roles.insert("unreadChannel", "#123456");
        old.insert("colors", roles);
        const auto legacy = AppearancePalette::fromEntry(old).desktopColors();
        QCOMPARE(legacy.unreadChannel, QColor("#123456"));
        QVERIFY(!legacy.selection.menu.isValid());
        QVERIFY(!legacy.toEntry("Scheme A", false).value("colors").toObject().contains("advanced"));

        auto colors = AppearancePalette::builtinForScheme(QStringLiteral("amber-dusk"));
        QVERIFY(colors.advancedSelection);
        colors.selection.sidebarHover = QColor("#40566778");
        colors.selection.composerTextSelection = QColor("#3056789a");
        colors.selection.chatTextSelection = QColor("#40456789");
        colors.sidebarHeader = QColor("#112233");
        colors.advancedSelection = false;
        colors.window = QColor("#556677");
        const auto entry = colors.toEntry(QStringLiteral("Theme A"), true);
        AppearanceCatalog catalog;
        QVERIFY(catalog.setEntry(QStringLiteral("custom-a"), entry));
        auto draft = AppearancePalette::fromEntry(catalog.entry(QStringLiteral("custom-a")));
        QCOMPARE(draft.desktopColors().sidebarHeader, colors.window);
        QCOMPARE(draft.desktopColors().headerText, colors.text);
        QCOMPARE(draft.desktopColors().unreadChannel, colors.text);
        draft.advancedSelection = true;
        QCOMPARE(draft.desktopColors().sidebarHeader, colors.sidebarHeader);
        QCOMPARE(draft.selection.sidebarHover, colors.selection.sidebarHover);
        QCOMPARE(draft.selection.composerTextSelection, colors.selection.composerTextSelection);
        QCOMPARE(draft.selection.chatTextSelection, colors.selection.chatTextSelection);
        draft.resetAdvanced();
        QCOMPARE(draft.sidebarHeader, colors.window);
        QCOMPARE(draft.selection.sidebarHover.alpha(), 31);
        QCOMPARE(draft.selection.buttonHover.alpha(), 36);
        QCOMPARE(draft.selection.messageText, colors.text);
        QCOMPARE(draft.selection.menuBackground, colors.window);
    }

    void appearancePaletteRoundTrip()
    {
        for (const auto& id : AppearanceCatalog::builtinIds()) {
            const auto palette = AppearancePalette::builtinForScheme(id);
            const auto entry = palette.toEntry(AppearanceCatalog::builtinName(id), AppearanceCatalog::builtinDark(id));
            QVERIFY(AppearanceCatalog::validEntry(entry));
            const bool amber = id == QLatin1String("amber-dusk");
            const bool mixed = id == QLatin1String("mattermostish");
            if (mixed) {
                QVERIFY(!AppearanceCatalog::builtinDark(id));
                QVERIFY(palette.advancedSelection);
                QCOMPARE(palette.sidebarBackground, QColor("#1e325c"));
                QCOMPARE(palette.sidebarHeader, palette.surface);
                QCOMPARE(palette.sidebarHeaderText, QColor(Qt::white));
                QCOMPARE(palette.sidebarText, QColor(Qt::white));
                QCOMPARE(palette.unreadChannel, palette.sidebarText);
                QCOMPARE(palette.selection.sidebarSelected, QColor("#28427b"));
                QCOMPARE(palette.selection.sidebarHoverText, palette.sidebarText);
                QCOMPARE(palette.accent, QColor("#5d89ea"));
                const auto ui = palette.widgetPalette();
                QVERIFY(AppearancePalette::contrastRatio(palette.placeholder, palette.surface) >= 7.0);
                QVERIFY(AppearancePalette::contrastRatio(palette.muted, palette.window) >= 4.5);
                QVERIFY(AppearancePalette::contrastRatio(palette.text, ui.color(QPalette::AlternateBase)) >= 4.5);
                QCOMPARE(palette.selection.composerPlaceholder, QColor("#686c77"));
                QCOMPARE(palette.selection.chatMuted, QColor("#686c77"));
                QCOMPARE(palette.selection.menuMuted, QColor("#686c77"));
                QCOMPARE(palette.selection.sidebarMuted, QColor("#b4c2dc"));
                for (const auto& background : {palette.chat.background, palette.chat.incoming, palette.chat.outgoing})
                    QVERIFY(AppearancePalette::contrastRatio(palette.selection.chatMuted, background) >= 4.5);
                auto legacy = entry;
                auto fields = legacy.value("colors").toObject();
                for (const auto* key : {"menuMuted", "sidebarMuted", "chatMuted"}) fields.remove(key);
                for (const auto& key : fields.keys())
                    if (key.startsWith("destination")) fields.remove(key);
                legacy.insert("colors", fields);
                const auto restored = AppearancePalette::fromEntry(legacy);
                QCOMPARE(palette.selection.destinationBackground, palette.surface);
                QCOMPARE(restored.selection.destinationBackground, palette.window);
                QVERIFY(!(restored.selection.destinationButtons != palette.selection.sidebarButtons));
                QCOMPARE(restored.selection.chatMuted, palette.selection.chatMuted);
                QCOMPARE(restored.selection.menuMuted, palette.selection.menuMuted);
                QCOMPARE(restored.selection.sidebarMuted, palette.selection.sidebarMuted);
                QCOMPARE(palette.selection.sidebarButtons.active, QColor("#314a78"));
                QCOMPARE(palette.selection.menu, QColor("#335d89ea"));
                QCOMPARE(palette.selection.menuText, QColor("#3f4350"));
                QCOMPARE(palette.selection.chatButtons.activeText, palette.selection.messageText);
                QCOMPARE(palette.header, QColor(Qt::white));
                QCOMPARE(palette.chat.patternOpacity, qreal(0.16));
                QCOMPARE(palette.chat.background, QColor(Qt::white));
            } else {
                QCOMPARE(palette.unreadChannel, amber ? QColor("#92bf8e") : palette.text);
                QCOMPARE(palette.sidebarBackground, amber ? palette.header : palette.chat.background);
                QCOMPARE(palette.sidebarHeader, palette.header);
                QCOMPARE(palette.sidebarText, palette.text);
                QCOMPARE(palette.sidebarHeaderText, palette.headerText);
            }
            if (!mixed && !amber) QCOMPARE(palette.header, palette.window);
            QCOMPARE(AppearancePalette::mobileForScheme(id).header == palette.header, amber || mixed);
            if (amber) {
                QCOMPARE(palette.window, QColor("#181b21"));
                QCOMPARE(palette.header, QColor("#1c1f26"));
                QCOMPARE(palette.selection.destinationBackground, palette.header);
                QCOMPARE(palette.chat.background, QColor("#242730"));
                QCOMPARE(palette.selection.composerBackground, palette.chat.background);
                QVERIFY(AppearanceCatalog::builtinDark(id));
                QCOMPARE(palette.accent, QColor("#d9b445"));
                QCOMPARE(palette.chat.patternOpacity, qreal(0.0));
                QVERIFY(palette.advancedSelection);
                QCOMPARE(palette.selection.hover, QColor("#1a9cadd6"));
                QCOMPARE(palette.selection.menu, QColor("#313542"));
                QVERIFY(!palette.threads.randomHues);
                QCOMPARE(palette.threads.accents.size(), 10);
                QCOMPARE(palette.threads.opacity, qreal(0.07));
            }
            auto legacy = entry;
            auto colors = legacy.value("colors").toObject();
            colors.remove("unreadChannel");
            colors.remove("sidebarBackground");
            colors.remove("sidebarHeader");
            colors.remove("sidebarText");
            colors.remove("sidebarHeaderText");
            colors.insert("header", "#123456");
            legacy.insert("colors", colors);
            QVERIFY(AppearanceCatalog::validEntry(legacy));
            const auto legacyPalette = AppearancePalette::fromEntry(legacy);
            QCOMPARE(legacyPalette.unreadChannel, legacyPalette.sidebarText);
            QCOMPARE(legacyPalette.sidebarBackground, palette.chat.background);
            QCOMPARE(legacyPalette.sidebarText, AppearancePalette::receiptColor(palette.text, palette.chat.background));
            QCOMPARE(legacyPalette.header, QColor("#123456"));
            QCOMPARE(legacyPalette.sidebarHeader, QColor("#123456"));
            colors.insert("sidebarBackground", palette.text.name());
            colors.insert("sidebarHeader", palette.headerText.name());
            legacy.insert("colors", colors);
            const auto adjusted = AppearancePalette::fromEntry(legacy);
            QVERIFY(AppearancePalette::contrastRatio(adjusted.sidebarText, adjusted.sidebarBackground) >= 4.5);
            QVERIFY(AppearancePalette::contrastRatio(adjusted.sidebarHeaderText, adjusted.sidebarHeader) >= 4.5);
            QCOMPARE(adjusted.unreadChannel, adjusted.sidebarText);
            colors.insert("sidebarBackground", "invalid");
            legacy.insert("colors", colors);
            QVERIFY(!AppearanceCatalog::validEntry(legacy));
            colors.insert("sidebarBackground", "#345678");
            colors.insert("unreadChannel", "#123456");
            colors.insert("sidebarText", "#234567");
            colors.insert("sidebarHeaderText", "#fedcba");
            legacy.insert("colors", colors);
            AppearanceCatalog catalog;
            QVERIFY(catalog.setEntry(id, legacy));
            const auto restored = AppearancePalette::fromEntry(AppearanceCatalog::fromJson(catalog.toJson()).entry(id));
            QCOMPARE(restored.unreadChannel, QColor("#123456"));
            QCOMPARE(restored.sidebarBackground, QColor("#345678"));
            QCOMPARE(restored.sidebarText, QColor("#234567"));
            QCOMPARE(restored.sidebarHeaderText, QColor("#fedcba"));
            QCOMPARE(restored.chat.background, palette.chat.background);
            QCOMPARE(AppearancePalette::fromEntry(entry).toEntry(
                AppearanceCatalog::builtinName(id), AppearanceCatalog::builtinDark(id)), entry);
        }
    }

    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("MatterLeast-Tests"));
        QCoreApplication::setApplicationName(QStringLiteral("ApplicationFontTest-")
            + QUuid::createUuid().toString(QUuid::WithoutBraces));
        systemFont = QApplication::font();
    }

    void storedOptionsUseRequestedTypeBeforeAndAfterBinding()
    {
        auto* options = MLOptions::instance();
        const QString key = QStringLiteral("test/storedFontSize");
        // INI storage can return a numeric setting as a string after restart.
        options->setValue(key, QStringLiteral("17"));
        const QVariant stored = options->value(key, QVariant(12));
        QCOMPARE(stored.userType(), qMetaTypeId<int>());
        QCOMPARE(stored.toInt(), 17);
        auto* bound = options->optionObject<int>(key, 12);
        QCOMPARE(bound->value().userType(), qMetaTypeId<int>());
        QCOMPARE(bound->value().toInt(), 17);
        bound->setValue(19);
        QCOMPARE(options->value<int>(key, 12), 19);

        const QString invalid = QStringLiteral("test/invalidFontSize");
        options->setValue(invalid, QStringLiteral("invalid"));
        QCOMPARE(options->value<int>(invalid, 12), 12);
        QCOMPARE(options->optionObject<int>(invalid, 12)->value().toInt(), 12);
    }

    void applicationSettingsPageOrderAndAppearanceTabs()
    {
        const QStringList expected{QStringLiteral("appearance"), QStringLiteral("notifications"),
            QStringLiteral("composer"), QStringLiteral("attachments"), QStringLiteral("sidebar")};
        for (bool desktop : {true, false}) {
            ApplicationSettingsFeatures features;
            features.desktop = desktop;
            features.androidDownloads = !desktop;
            std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
            QStringList ids;
            for (const auto& page : form->pages())
                ids.append(page.toMap().value("id").toString());
            QCOMPARE(ids.mid(0, expected.size()), expected);
            QVariantMap animation, smileys;
            for (const auto& entry : form->fields()) {
                const auto field = entry.toMap();
                if (field.value("key").toString() == QLatin1String(EMOJI_ANIMATION_MODE))
                    animation = field;
                if (field.value("key").toString() == QLatin1String(EMOJI_RENDER_CLASSIC))
                    smileys = field;
            }
            QVERIFY(!animation.isEmpty() && !smileys.isEmpty());
            QCOMPARE(animation.value("group").toString(), QStringLiteral("Emoji"));
            QCOMPARE(smileys.value("group"), animation.value("group"));
            if (!desktop) {
                QVERIFY(animation.value("tab").toString().isEmpty());
                continue;
            }
            std::unique_ptr<QWidget> editor(SettingsForm::renderWidgets(*form, QStringLiteral("appearance")));
            auto* tabs = qobject_cast<QTabWidget*>(editor.get());
            QVERIFY(tabs);
            QCOMPARE(tabs->count(), 3);
            QCOMPARE(tabs->currentIndex(), 0);
            QCOMPARE(tabs->tabText(0), QStringLiteral("General"));
            QCOMPARE(tabs->tabText(1), QStringLiteral("Fonts"));
            QCOMPARE(tabs->tabText(2), QStringLiteral("Themes"));
            QGroupBox* emoji = nullptr;
            QGroupBox* threads = nullptr;
            for (auto* group : tabs->widget(0)->findChildren<QGroupBox*>()) {
                if (group->title() == QStringLiteral("Emoji")) emoji = group;
                if (group->title() == QStringLiteral("Thread display")) threads = group;
            }
            QVERIFY(threads);
            QVERIFY(threads->findChild<QComboBox*>(QStringLiteral("threadTimestampFormat")));
            QVERIFY(threads->findChild<QCheckBox*>(QStringLiteral("showLastReplyTime")));
            auto* follow = threads->findChild<QCheckBox*>(QStringLiteral("showThreadFollowIcon"));
            QVERIFY(follow && follow->isChecked());
            QVERIFY(emoji);
            QVERIFY(emoji->findChild<QCheckBox*>(QStringLiteral("renderClassicSmileys")));
            QVERIFY(emoji->findChild<QComboBox*>(QString::fromLatin1(EMOJI_ANIMATION_MODE)));
            QVERIFY(tabs->widget(0)->findChild<QComboBox*>(QStringLiteral("interfaceLanguage")));
            QVERIFY(tabs->widget(1)->findChild<QFontComboBox*>(QStringLiteral("chatFontFamily")));
            QVERIFY(tabs->widget(1)->findChild<QFontComboBox*>(QStringLiteral("codeFontFamily")));
            QVERIFY(tabs->widget(2)->findChild<QWidget*>(QStringLiteral("appearanceMode")));
            QVERIFY(tabs->widget(2)->findChild<QComboBox*>(QStringLiteral("chatTheme")));
        }
    }

    void avatarSlidersFollowNumericValuesAndDiscard()
    {
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        std::unique_ptr<QWidget> page(SettingsForm::renderWidgets(*form, QStringLiteral("appearance")));
        for (const auto& name : {QStringLiteral("chatAvatarSize"), QStringLiteral("profileAvatarSize")}) {
            auto* slider = page->findChild<QSlider*>(name + QStringLiteral("Slider"));
            auto* number = page->findChild<QSpinBox*>(name + QStringLiteral("Value"));
            QVERIFY(slider && number);
            const auto key = QString::fromLatin1(name == QLatin1String("chatAvatarSize")
                                                ? CHAT_AVATAR_SIZE : PROFILE_AVATAR_SIZE);
            const int initial = form->values().value(key).toInt();
            QCOMPARE(slider->minimum(), name == QLatin1String("chatAvatarSize") ? 0 : 24);
            QCOMPARE(slider->maximum(), 48);
            slider->setValue(slider->minimum());
            QCOMPARE(number->value(), slider->minimum());
            QCOMPARE(form->values().value(key).toInt(), slider->minimum());
            number->setValue(36);
            QCOMPARE(slider->value(), 36);
            QVERIFY(form->discard());
            QCOMPARE(number->value(), initial);
            QCOMPARE(slider->value(), initial);
        }
    }

    void notificationDeliveryCheckboxColumnsAndTransaction()
    {
        const auto key = QString::fromLatin1(NOTIFY_DELIVERY_FOLLOWED);
        const auto threadTabsKey = QString::fromLatin1(NOTIFY_DELIVERY_THREAD_TABS);
        auto* options = MLOptions::instance();
        const int old = options->value<int>(key, 2);
        const int oldThreadTabs = options->value<int>(threadTabsKey, 0);
        const auto restore = qScopeGuard([&] {
            options->setValue(key, old);
            options->setValue(threadTabsKey, oldThreadTabs);
        });
        options->setValue(key, 2);
        options->setValue(threadTabsKey, 0);
        ApplicationSettingsFeatures features;
        features.desktop = true;
        features.messageNotificationSoundControl = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        std::unique_ptr<QWidget> editor(SettingsForm::renderWidgets(*form, QStringLiteral("notifications")));
        auto* popup = editor->findChild<QCheckBox*>(key + QStringLiteral("/first"));
        auto* sound = editor->findChild<QCheckBox*>(key + QStringLiteral("/second"));
        auto* threadTabsPopup = editor->findChild<QCheckBox*>(threadTabsKey + QStringLiteral("/first"));
        auto* threadTabsSound = editor->findChild<QCheckBox*>(threadTabsKey + QStringLiteral("/second"));
        QVERIFY(popup && sound && threadTabsPopup && threadTabsSound);
        QVERIFY(popup->isChecked() && sound->isChecked());
        QVERIFY(!threadTabsPopup->isChecked() && !threadTabsSound->isEnabled());
        editor->resize(editor->sizeHint());
        editor->show();
        QCoreApplication::processEvents();
        QCOMPARE(popup->mapTo(editor.get(), QPoint()).x(), threadTabsPopup->mapTo(editor.get(), QPoint()).x());
        QCOMPARE(sound->mapTo(editor.get(), QPoint()).x(), threadTabsSound->mapTo(editor.get(), QPoint()).x());

        sound->click();
        QCOMPARE(form->values().value(key).toInt(), 1);
        QVERIFY(popup->isChecked() && !sound->isChecked());
        threadTabsPopup->click();
        QVERIFY(threadTabsSound->isEnabled());
        threadTabsSound->click();
        QCOMPARE(form->values().value(threadTabsKey).toInt(), 2);
        QCOMPARE(options->value<int>(key), 2);
        QCOMPARE(options->value<int>(threadTabsKey), 0);
        QVERIFY(form->discard());
        QVERIFY(popup->isChecked() && sound->isChecked());
        QVERIFY(!threadTabsPopup->isChecked() && !threadTabsSound->isEnabled());
        popup->click();
        QVERIFY(!sound->isChecked() && !sound->isEnabled());
        popup->click();
        QCOMPARE(form->values().value(key).toInt(), 1);
        QVERIFY(form->apply());
        QCOMPARE(options->value<int>(key), 1);

        features.messageNotificationSoundControl = false;
        std::unique_ptr<SettingsForm::Form> unsupported(createApplicationSettings(nullptr, features));
        std::unique_ptr<QWidget> fallback(SettingsForm::renderWidgets(*unsupported, QStringLiteral("notifications")));
        auto* fallbackPopup = fallback->findChild<QCheckBox*>(threadTabsKey + QStringLiteral("/first"));
        auto* fallbackSound = fallback->findChild<QCheckBox*>(threadTabsKey + QStringLiteral("/second"));
        QVERIFY(fallbackPopup && fallbackSound);
        QVERIFY(!fallbackSound->isEnabled());
        fallbackPopup->click();
        QCOMPARE(unsupported->values().value(threadTabsKey).toInt(), 2);
        QVERIFY(!fallbackSound->isEnabled());

        features.desktop = false;
        std::unique_ptr<SettingsForm::Form> mobile(createApplicationSettings(nullptr, features));
        QVERIFY(mobile->values().contains(NOTIFY_FOLLOWED_THREADS));
        QVERIFY(!mobile->values().contains(key));
    }

    void bubbleWallpaperSettingsPreviewAndDiscard()
    {
        auto* options = MLOptions::instance();
        const auto theme = QString::fromLatin1(CHAT_THEME);
        const auto mode = QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE);
        const auto image = QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_FILE);
        const auto oldTheme = options->value<QString>(theme, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto oldMode = options->value<QString>(mode, QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE_DEFAULT));
        const auto oldImage = options->value<QString>(image);
        const auto restore = qScopeGuard([&] {
            options->setValue(theme, oldTheme);
            options->setValue(mode, oldMode);
            options->setValue(image, oldImage);
        });
        options->setValue(theme, QStringLiteral("modern"));
        options->setValue(mode, QStringLiteral("pattern"));
        options->setValue(image, QString());
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("wallpaper.png"));
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        std::unique_ptr<QWidget> editor(SettingsForm::renderWidgets(*form, QStringLiteral("appearance")));
        auto* tabs = qobject_cast<QTabWidget*>(editor.get());
        QVERIFY(tabs);
        tabs->setCurrentIndex(2);
        auto* modeCombo = tabs->widget(2)->findChild<QComboBox*>(QStringLiteral("bubbleWallpaperMode"));
        auto* imageEdit = tabs->widget(2)->findChild<QLineEdit*>(QStringLiteral("bubbleWallpaperFile"));
        auto* modern = tabs->widget(2)->findChild<QComboBox*>(QStringLiteral("modernWallpaperMode"));
        QVERIFY(modeCombo && imageEdit && modern);
        QVERIFY(modern->isVisibleTo(editor.get()));
        QVERIFY(imageEdit->isReadOnly());
        QVERIFY(!form->enabled(mode));
        QVERIFY(!modeCombo->isVisibleTo(editor.get()));
        QVERIFY(!imageEdit->isVisibleTo(editor.get()));
        QVERIFY(form->setValue(theme, QStringLiteral("bubble")));
        QVERIFY(modeCombo->isVisibleTo(editor.get()));
        QVERIFY(!imageEdit->isVisibleTo(editor.get()));
        modeCombo->setCurrentIndex(modeCombo->findData(QStringLiteral("image")));
        QVERIFY(imageEdit->isVisibleTo(editor.get()));
        QVERIFY(form->setValue(image, path));
        QCOMPARE(imageEdit->text(), path);
        QCOMPARE(options->value<QString>(image), path);
        QCOMPARE(options->value<QString>(mode), QStringLiteral("image"));
        QVERIFY(form->setValue(theme, QStringLiteral("modern")));
        QVERIFY(!imageEdit->isVisibleTo(editor.get()));
        QVERIFY(!form->setValue(image, QStringLiteral("/invalid")));
        QVERIFY(form->setValue(theme, QStringLiteral("bubble")));
        QVERIFY(imageEdit->isVisibleTo(editor.get()));
        modeCombo->setCurrentIndex(modeCombo->findData(QStringLiteral("solid")));
        QVERIFY(!imageEdit->isVisibleTo(editor.get()));
        QCOMPARE(options->value<QString>(mode), QStringLiteral("solid"));
        modeCombo->setCurrentIndex(modeCombo->findData(QStringLiteral("pattern")));
        QCOMPARE(options->value<QString>(mode), QStringLiteral("pattern"));
        QCOMPARE(options->value<QString>(image), path);
        QVERIFY(form->discard());
        QCOMPARE(options->value<QString>(theme), QStringLiteral("modern"));
        QCOMPARE(options->value<QString>(mode), QStringLiteral("pattern"));
        QVERIFY(options->value<QString>(image).isEmpty());
        std::unique_ptr<SettingsForm::Form> mobile(createApplicationSettings(nullptr, {}));
        QVERIFY(!mobile->values().contains(mode));
        QVERIFY(!mobile->values().contains(image));
    }

    void customSchemesRefreshExistingComboBoxes()
    {
        auto* options = MLOptions::instance();
        const auto savedCatalog = options->value<QString>(APPEARANCE_CUSTOM_SCHEMES);
        const auto savedScheme = options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME, QStringLiteral("default"));
        const auto savedMode = options->value<QString>(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        options->setValue(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, QString());
        options->setValue(APPEARANCE_SYSTEM_LIGHT_SCHEME, QStringLiteral(""));
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        std::unique_ptr<QWidget> page(SettingsForm::renderWidgets(*form, QStringLiteral("appearance")));
        auto* mode = page->findChild<QWidget*>(QStringLiteral("appearanceMode"));
        auto* light = page->findChild<QComboBox*>(QStringLiteral("systemLightScheme"));
        auto* dark = page->findChild<QComboBox*>(QStringLiteral("systemDarkScheme"));
        auto* rounded = page->findChild<QCheckBox*>(QStringLiteral("roundedCorners"));
        QVERIFY(rounded);
        const bool initialCorners = options->value<bool>(APPEARANCE_ROUNDED_CORNERS, false);
        auto* radius = page->findChild<QSpinBox*>(QStringLiteral("cornerRadius"));
        QVERIFY(radius);
        QCOMPARE(radius->isEnabled(), initialCorners);
        const int initialRadius = options->value<int>(APPEARANCE_CORNER_RADIUS, 5);
        QCOMPARE(radius->value(), initialRadius);
        auto* offset = page->findChild<QSpinBox*>(QStringLiteral("windowOffset"));
        QVERIFY(offset);
        QCOMPARE(offset->isEnabled(), initialCorners);
        const int initialOffset = options->value<int>(APPEARANCE_WINDOW_OFFSET, WINDOW_OFFSET_DEFAULT);
        QCOMPARE(offset->value(), initialOffset);
        rounded->click();
        QCOMPARE(options->value<bool>(APPEARANCE_ROUNDED_CORNERS, false), !initialCorners);
        rounded->setChecked(true);
        QVERIFY(radius->isEnabled());
        QVERIFY(offset->isEnabled());
        offset->setValue(initialOffset == 0 ? 8 : 0);
        QCOMPARE(options->value<int>(APPEARANCE_WINDOW_OFFSET, WINDOW_OFFSET_DEFAULT), offset->value());
        radius->setValue(initialRadius == 9 ? 8 : 9);
        QCOMPARE(options->value<int>(APPEARANCE_CORNER_RADIUS, 5), radius->value());
        QVERIFY(form->discard());
        QCOMPARE(radius->value(), initialRadius);
        QCOMPARE(options->value<int>(APPEARANCE_CORNER_RADIUS, 5), initialRadius);
        QCOMPARE(offset->value(), initialOffset);
        QCOMPARE(options->value<int>(APPEARANCE_WINDOW_OFFSET, WINDOW_OFFSET_DEFAULT), initialOffset);
        QCOMPARE(options->value<bool>(APPEARANCE_ROUNDED_CORNERS, false), initialCorners);
        auto* placement = page->findChild<QCheckBox*>(QStringLiteral("topRightToolbar"));
        QVERIFY(placement);
        const bool originalPosition = options->value<bool>(TOP_RIGHT_TOOLBAR, false);
        QCOMPARE(placement->isChecked(), originalPosition);
        placement->click();
        QCOMPARE(options->value<bool>(TOP_RIGHT_TOOLBAR, false), !originalPosition);
        QVERIFY(form->discard());
        QCOMPARE(options->value<bool>(TOP_RIGHT_TOOLBAR, false), originalPosition);
        QVERIFY(form->setValue(TOP_RIGHT_TOOLBAR, !originalPosition));
        QVERIFY(form->apply());
        std::unique_ptr<SettingsForm::Form> reopened(createApplicationSettings(nullptr, features));
        QCOMPARE(reopened->values().value(TOP_RIGHT_TOOLBAR).toBool(), !originalPosition);
        QVERIFY(form->setValue(TOP_RIGHT_TOOLBAR, originalPosition));
        QVERIFY(form->apply());
        QVERIFY(mode && light && dark);
        QCOMPARE(mode->findChildren<QRadioButton*>().size(), 4);
        QVERIFY(light->isEnabled());
        QVERIFY(light->currentData().toString().isEmpty());
        QVERIFY(!page->findChild<QComboBox*>(QStringLiteral("appearanceColorScheme")));
        QVERIFY(light->findData(QStringLiteral("mattermostish")) >= 0);
        QCOMPARE(dark->findData(QStringLiteral("mattermostish")), -1);
        QVERIFY(dark->findData(QStringLiteral("amber-dusk")) >= 0);
        QCOMPARE(light->findData(QStringLiteral("amber-dusk")), -1);
        const QString id = QStringLiteral("custom-preview-test");
        AppearanceCatalog catalog;
        QVERIFY(catalog.setEntry(id, AppearancePalette::builtinForScheme(QStringLiteral("light"))
            .toEntry(QStringLiteral("Preview test"), false)));
        QVERIFY(form->updateChoices(applicationSchemeChoices(catalog, true),
            {{APPEARANCE_CUSTOM_SCHEMES, catalog.toJson()}}));
        QVERIFY(light->findData(id) >= 0);
        QCOMPARE(dark->findData(id), -1);
        light->setCurrentIndex(light->findData(id));
        QCOMPARE(options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME), id);
        light->setCurrentIndex(light->findData(QStringLiteral("")));
        QVERIFY(options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME).isEmpty());
        light->setCurrentIndex(light->findData(id));
        QCOMPARE(options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME), id);
        catalog.remove(id);
        QVERIFY(form->updateChoices(applicationSchemeChoices(catalog, true),
            {{APPEARANCE_CUSTOM_SCHEMES, catalog.toJson()}}));
        QVERIFY(light->isEnabled());
        QVERIFY(light->currentData().toString().isEmpty());
        QVERIFY(options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME).isEmpty());
        QCOMPARE(light->findData(id), -1);
        QVERIFY(form->discard());
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, savedCatalog);
        options->setValue(APPEARANCE_SYSTEM_LIGHT_SCHEME, savedScheme);
        options->setValue(APPEARANCE_DESKTOP_MODE, savedMode);
    }

    void restoresSavedSizeAndUpdatesExistingAndNewWidgets()
    {
        auto* options = MLOptions::instance();
        QFont legacyChat = systemFont;
        legacyChat.setPointSize(13);
        legacyChat.setItalic(true);
        options->setValue<QString>(QStringLiteral("chat/font"), legacyChat.toString());
        options->setValue<int>(QStringLiteral("ui/fontPointSize"), 18);
        QLabel existing(QStringLiteral("Existing interface"));
        initializeApplicationFont(*qApp);
        QCoreApplication::processEvents();
        QCOMPARE(options->value<QString>(CHAT_FONT), legacyChat.toString());
        auto* size = options->optionObject<QString>(INTERFACE_FONT, QString());
        QFont changed = systemFont;
        QCOMPARE(QApplication::font().pointSize(), 18);
        QCOMPARE(existing.font().pointSize(), 18);
        QCOMPARE(QApplication::font().family(), systemFont.family());

        changed.setPointSize(24);
        changed.setItalic(true);
        size->setValue(changed.toString());
        QCoreApplication::processEvents();
        QCOMPARE(existing.font().pointSize(), 24);
        QVERIFY(existing.font().italic());
        QLabel createdLater;
        QCOMPARE(createdLater.font().pointSize(), 24);

        // Settings Cancel restores its snapshot via the same option signal.
        changed.setPointSize(18);
        size->setValue(changed.toString());
        QCoreApplication::processEvents();
        QCOMPARE(existing.font().pointSize(), 18);

        size->setValue(QString());
        QCoreApplication::processEvents();
        QFont defaultFont = systemFont;
        defaultFont.setPointSize(11);
        QCOMPARE(existing.font(), defaultFont);
        QCOMPARE(QApplication::font(), defaultFont);
    }
    void genericRowsKeepFontStateAndRestorePreview()
    {
        QFont initial = systemFont;
        initial.setPointSizeF(12.5);
        initial.setBold(true);
        const auto descriptor = [](const QString& key, const QString& serialized) {
            return QVariantMap{{"key", key}, {"title", key}, {"type", "font"},
                {"default", serialized}, {"preview", true}};
        };
        QVariantMap persisted;
        SettingsForm::Form form({descriptor("chat", initial.toString()),
                descriptor("interface", systemFont.toString()), descriptor("extra", initial.toString())},
            {}, [&persisted](const QVariantMap& changes) {
                for (auto it = changes.cbegin(); it != changes.cend(); ++it)
                    persisted.insert(it.key(), it.value());
                return true;
            });
        std::unique_ptr<QWidget> editor(SettingsForm::renderWidgets(form, QString()));
        auto* family = editor->findChild<QFontComboBox*>(QStringLiteral("chatFontFamily"));
        auto* size = editor->findChild<QSpinBox*>(QStringLiteral("chatFontSize"));
        auto* slider = editor->findChild<QSlider*>(QStringLiteral("chatFontSizeSlider"));
        auto* extra = editor->findChild<QSlider*>(QStringLiteral("extraFontSizeSlider"));
        QVERIFY(family && size && slider && extra);
        QCOMPARE(size->value(), 13);
        QVERIFY(persisted.isEmpty());
        slider->setValue(20);
        QCOMPARE(size->value(), 20);
        QFont result;
        QVERIFY(result.fromString(persisted.value("chat").toString()));
        QCOMPARE(result.pointSize(), 20);
        QVERIFY(result.bold());
        size->setValue(17);
        QCOMPARE(slider->value(), 17);
        extra->setValue(21);
        QVERIFY(result.fromString(persisted.value("extra").toString()));
        QCOMPARE(result.pointSize(), 21);
        QCOMPARE(size->value(), 17);
        QVERIFY(form.discard());
        QCOMPARE(persisted.value("chat").toString(), initial.toString());
        QCOMPARE(persisted.value("extra").toString(), initial.toString());
        QCOMPARE(size->value(), 13);
        size->setValue(19);
        QVERIFY(form.apply());
        QVERIFY(form.discard());
        QCOMPARE(size->value(), 19);
    }

    void systemPaletteMappingsAreIndependentPreviewSettings()
    {
        auto* options = MLOptions::instance();
        const QString system = QStringLiteral("default");
        options->setValue(APPEARANCE_DESKTOP_MODE, system);
        options->setValue(APPEARANCE_SYSTEM_LIGHT_SCHEME, QStringLiteral(""));
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, QStringLiteral(""));
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        const auto lightKey = QString::fromLatin1(APPEARANCE_SYSTEM_LIGHT_SCHEME);
        const auto darkKey = QString::fromLatin1(APPEARANCE_SYSTEM_DARK_SCHEME);
        const auto schemeKey = QString::fromLatin1(APPEARANCE_DESKTOP_MODE);
        std::unique_ptr<QWidget> editor(SettingsForm::renderWidgets(*form, QStringLiteral("appearance")));
        auto* tabs = qobject_cast<QTabWidget*>(editor.get());
        QVERIFY(tabs);
        tabs->setCurrentIndex(2);
        auto* lightCombo = editor->findChild<QComboBox*>(QStringLiteral("systemLightScheme"));
        auto* darkCombo = editor->findChild<QComboBox*>(QStringLiteral("systemDarkScheme"));
        QVERIFY(lightCombo && darkCombo);
        QVERIFY(lightCombo->isVisibleTo(editor.get()));
        QVERIFY(darkCombo->isVisibleTo(editor.get()));
        QVERIFY(form->enabled(lightKey));
        QVERIFY(form->enabled(darkKey));
        QVERIFY(form->setValue(lightKey, QStringLiteral("lavender")));
        QVERIFY(form->setValue(darkKey, QStringLiteral("twilight")));
        QCOMPARE(options->value<QString>(lightKey), QStringLiteral("lavender"));
        QCOMPARE(options->value<QString>(darkKey), QStringLiteral("twilight"));
        QCOMPARE(options->value<QString>(schemeKey), system);
        auto* mode = editor->findChild<QWidget*>(QStringLiteral("appearanceMode"));
        QVERIFY(mode);
        QRadioButton* darkMode = nullptr;
        for (auto* radio : mode->findChildren<QRadioButton*>()) {
            if (radio->property("choiceValue").toString() == QLatin1String("dark"))
                darkMode = radio;
        }
        QVERIFY(darkMode);
        darkMode->click();
        QCOMPARE(form->values().value(schemeKey).toString(), QStringLiteral("dark"));
        QVERIFY(!form->enabled(lightKey));
        QVERIFY(form->enabled(darkKey));
        QVERIFY(!lightCombo->isEnabled());
        QVERIFY(darkCombo->isEnabled());
        QCOMPARE(darkCombo->itemText(darkCombo->findData(QStringLiteral(""))), QStringLiteral("Built-in (automatic)"));
        QVERIFY(!form->setValue(lightKey, QStringLiteral("light")));
        QVERIFY(form->setValue(schemeKey, QStringLiteral("light")));
        QVERIFY(lightCombo->isEnabled());
        QVERIFY(!darkCombo->isEnabled());
        QVERIFY(lightCombo->isVisibleTo(editor.get()));
        QVERIFY(darkCombo->isVisibleTo(editor.get()));
        QVERIFY(form->setValue(schemeKey, QStringLiteral("server")));
        QVERIFY(lightCombo->isEnabled() && darkCombo->isEnabled());
        QVERIFY(form->setValue(schemeKey, system));
        QVERIFY(lightCombo->isEnabled());
        QVERIFY(darkCombo->isEnabled());
        QCOMPARE(lightCombo->itemText(lightCombo->findData(QStringLiteral(""))), QStringLiteral("Native"));
        QVERIFY(lightCombo->isVisibleTo(editor.get()));
        QVERIFY(darkCombo->isVisibleTo(editor.get()));
        QCOMPARE(form->values().value(lightKey).toString(), QStringLiteral("lavender"));
        QCOMPARE(form->values().value(darkKey).toString(), QStringLiteral("twilight"));
        QVERIFY(form->discard());
        QVERIFY(options->value<QString>(lightKey).isEmpty());
        QVERIFY(options->value<QString>(darkKey).isEmpty());
        QCOMPARE(options->value<QString>(schemeKey), system);
        std::unique_ptr<SettingsForm::Form> mobile(createApplicationSettings(nullptr, {}));
        QVERIFY(!mobile->values().contains(lightKey));
        QVERIFY(!mobile->values().contains(darkKey));
        QVERIFY(!mobile->values().contains(schemeKey));
        QVERIFY(mobile->values().contains(APPEARANCE_SCHEME));
    }

    void describedControlsHaveCompactHelpAndAlignedFields()
    {
        const QString firstHelp = QStringLiteral("Polling stops automatically when the live connection is restored.");
        const QString secondHelp = QStringLiteral("Only activity and membership counters are refreshed without downloading message history.");
        const auto field = [](const QString& key, const QString& title, const QString& help) {
            return QVariantMap{{"key", key}, {"title", title}, {"type", "integer"},
                {"default", 5}, {"minimum", 1}, {"maximum", 86400},
                {"group", "HTTP fallback"}, {"description", help}, {"suffix", " s"}};
        };
        SettingsForm::Form form({
            field(QStringLiteral("first"), QStringLiteral("Open conversations"), firstHelp),
            field(QStringLiteral("second"), QStringLiteral("Other channel unread counts"), secondHelp),
            field(QStringLiteral("third"), QStringLiteral("Other interval"), QString()),
            QVariantMap{{"key", "enabled"}, {"title", "Enabled"}, {"type", "boolean"},
                {"default", false}, {"group", "HTTP fallback"}, {"description", "Use <literal> syntax."}}
        }, {}, {});
        QScrollArea scroll;
        scroll.setWidgetResizable(true);
        auto* editor = SettingsForm::renderWidgets(form, QString());
        scroll.setWidget(editor);
        scroll.resize(560, 260);
        scroll.show();
        auto* first = editor->findChild<QSpinBox*>(QStringLiteral("first"));
        auto* second = editor->findChild<QSpinBox*>(QStringLiteral("second"));
        auto* third = editor->findChild<QSpinBox*>(QStringLiteral("third"));
        auto* help = editor->findChild<QLabel*>(QStringLiteral("firstHelp"));
        auto* help2 = editor->findChild<QLabel*>(QStringLiteral("secondHelp"));
        auto* checkbox = editor->findChild<QCheckBox*>(QStringLiteral("enabled"));
        auto* checkHelp = editor->findChild<QLabel*>(QStringLiteral("enabledHelp"));
        QVERIFY(first && second && third && help && help2 && checkbox && checkHelp);
        QVERIFY(!editor->findChild<QLabel*>(QStringLiteral("thirdHelp")));
        QVERIFY(editor->findChildren<QToolButton*>().isEmpty());
        QCOMPARE(help->buddy(), first);
        QCOMPARE(help2->buddy(), second);
        QVERIFY(!help->wordWrap());
        QVERIFY(!help2->wordWrap());
        QTextDocument title;
        title.setHtml(help->text());
        QCOMPARE(title.toPlainText(), QStringLiteral("Open conversations \u24d8"));
        title.setHtml(checkHelp->text());
        QCOMPARE(title.toPlainText(), QStringLiteral("\u24d8"));
        QTextDocument tooltip;
        tooltip.setHtml(help->toolTip());
        QCOMPARE(tooltip.toPlainText(), firstHelp);
        tooltip.setHtml(help2->toolTip());
        QCOMPARE(tooltip.toPlainText(), secondHelp);
        tooltip.setHtml(checkHelp->toolTip());
        QCOMPARE(tooltip.toPlainText(), QStringLiteral("Use <literal> syntax."));
        for (auto* label : editor->findChildren<QLabel*>()) {
            QVERIFY(label->text() != firstHelp);
            QVERIFY(label->text() != secondHelp);
        }
        const auto verify = [&] {
            QCoreApplication::processEvents();
            const auto origin = [editor](QWidget* widget) { return widget->mapTo(editor, QPoint()); };
            QCOMPARE(origin(first).x(), origin(second).x());
            QCOMPARE(origin(first).x(), origin(third).x());
            QCOMPARE(first->width(), second->width());
            QVERIFY(first->height() >= first->minimumSizeHint().height());
            QVERIFY(second->height() >= second->minimumSizeHint().height());
            const auto nearRow = [&](QWidget* field, QWidget* button) {
                return qAbs(origin(field).y() + field->height() / 2
                    - origin(button).y() - button->height() / 2) <= field->fontMetrics().height();
            };
            QVERIFY(nearRow(first, help));
            QVERIFY(nearRow(second, help2));
            QVERIFY(nearRow(checkbox, checkHelp));
            QVERIFY(origin(second).y() >= origin(first).y() + first->height());
            QVERIFY(origin(third).y() >= origin(second).y() + second->height());
            const int gap = qMax(0, editor->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing, nullptr, editor));
            const int maxGap = qMax(gap * 2, first->fontMetrics().height() * 2);
            QVERIFY(origin(second).y() - origin(first).y() - first->height() <= maxGap);
            QVERIFY(origin(third).y() - origin(second).y() - second->height() <= maxGap);
        };
        verify();
        scroll.resize(760, 620);
        verify();
        QTRY_VERIFY(help->width() >= help->sizeHint().width());
        QTRY_VERIFY(help2->width() >= help2->sizeHint().width());
        QVERIFY(checkbox->mapTo(editor, QPoint()).y() + checkbox->height() < editor->height() / 2);
        auto font = editor->font();
        font.setPointSize(18);
        editor->setFont(font);
        scroll.resize(470, 260);
        verify();
    }

    void inlineSettingsLayoutSettlesAfterChangingValue()
    {
        SettingsForm::Form form({QVariantMap{{"key", "rate"}, {"title", "Rate"},
            {"type", "integer"}, {"minimum", 15}, {"maximum", 30}, {"default", 30}}},
            {}, [](const QVariantMap&) { return true; }, true);
        QWidget window;
        auto* page = SettingsForm::renderWidgets(form, QString(), &window);
        auto* header = new QHBoxLayout;
        header->addWidget(page);
        header->addStretch();
        auto* layout = new QVBoxLayout(&window);
        layout->addLayout(header);
        layout->addStretch();

        class LayoutRequests final : public QObject
        {
        public:
            int count = 0;

        protected:
            bool eventFilter(QObject*, QEvent* event) override
            {
                if (event->type() == QEvent::LayoutRequest)
                    ++count;
                return false;
            }
        } requests;
        page->installEventFilter(&requests);
        auto* grid = page->findChild<QGridLayout*>();
        QVERIFY(grid && grid->parentWidget());
        grid->parentWidget()->installEventFilter(&requests);
        const auto layoutSettled = [&] {
            for (int pass = 0; pass < 4; ++pass)
                QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            QEvent settledRequest(QEvent::LayoutRequest);
            QCoreApplication::sendEvent(page, &settledRequest);
            const int previous = requests.count;
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            return requests.count == previous;
        };
        window.resize(650, 420);
        window.show();
        QVERIFY(layoutSettled());
        auto* editor = page->findChild<QSpinBox*>();
        QVERIFY(editor);
        editor->setValue(15);
        QCOMPARE(form.values().value("rate").toInt(), 15);
        QVERIFY(layoutSettled());
    }

    void soundVolumeUsesSliderWithLivePercentage()
    {
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        const auto key = QStringLiteral("sounds/volume");
        const auto original = form->values().value(key);
        QVERIFY(form->setValue(key, 45));
        std::unique_ptr<QWidget> page(SettingsForm::renderWidgets(*form, QStringLiteral("sounds")));
        auto* slider = page->findChild<QSlider*>(QStringLiteral("soundVolumeSlider"));
        auto* value = page->findChild<QLabel*>(QStringLiteral("soundVolumeValue"));
        auto* theme = page->findChild<QComboBox*>(QStringLiteral("sounds/theme"));
        QVERIFY(slider && value && theme);
        QCOMPARE(slider->orientation(), Qt::Horizontal);
        QCOMPARE(slider->minimum(), 0);
        QCOMPARE(slider->maximum(), 100);
        QCOMPARE(slider->singleStep(), 5);
        QCOMPARE(slider->value(), 45);
        QCOMPARE(value->text(), QStringLiteral("45 %"));
        page->resize(700, 600);
        page->show();
        QTRY_VERIFY(slider->width() > 100);
        QTRY_COMPARE(slider->mapTo(page.get(), QPoint()).x(), theme->mapTo(page.get(), QPoint()).x());
        const auto trackWidth = slider->width();
        slider->setValue(100);
        QCOMPARE(form->values().value(key).toInt(), 100);
        QCOMPARE(value->text(), QStringLiteral("100 %"));
        QVERIFY(form->setValue(key, 0));
        QCOMPARE(slider->value(), 0);
        QCOMPARE(value->text(), QStringLiteral("0 %"));
        QCoreApplication::processEvents();
        QCOMPARE(slider->width(), trackWidth);
        QVERIFY(form->discard());
        QCOMPARE(slider->value(), original.toInt());
    }

    void cacheSectionsShareEditorGeometry()
    {
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        QScrollArea scroll;
        scroll.setWidgetResizable(true);
        auto* page = SettingsForm::renderWidgets(*form, QStringLiteral("cache"));
        scroll.setWidget(page);
        scroll.resize(650, 700);
        scroll.show();
        const auto boxes = page->findChildren<QGroupBox*>();
        QCOMPARE(boxes.size(), 2);
        QCOMPARE(boxes.at(0)->title(), QStringLiteral("Post cache on disk"));
        QCOMPARE(boxes.at(1)->title(), QStringLiteral("Post cache in memory"));
        const auto edits = page->findChildren<QSpinBox*>();
        QCOMPARE(edits.size(), 11);
        const auto aligned = [&] {
            const int x = edits.first()->mapTo(page, QPoint()).x();
            const int width = edits.first()->width();
            for (auto* edit : edits) {
                if (edit->mapTo(page, QPoint()).x() != x || edit->width() != width
                    || width < edit->sizeHint().width())
                    return false;
            }
            return true;
        };
        QTRY_VERIFY(aligned());
        auto font = page->font();
        font.setPointSize(18);
        page->setFont(font);
        scroll.resize(530, 550);
        QTRY_VERIFY(aligned());

        SettingsForm::Form single({QVariantMap{{"key", "one"}, {"title", "One"},
            {"type", "boolean"}, {"group", "Single option"}, {"default", false}}}, {}, {});
        std::unique_ptr<QWidget> singlePage(SettingsForm::renderWidgets(single, QString()));
        QVERIFY(singlePage->findChildren<QGroupBox*>().isEmpty());
    }

    void fontGroupsUseIndependentColumnsAndStretch()
    {
        const auto choice = [](const QString& key, const QString& title, const QString& group) {
            return QVariantMap{{"key", key}, {"title", QStringLiteral("A much longer setting label")}, {"type", "choice"}, {"group", group},
                {"default", 1}, {"choices", QVariantList{QVariantMap{{"title", title}, {"value", 1}}}}};
        };
        SettingsForm::Form form({
            choice("first", "Short", ""),
            choice("second", "A longer choice", "Choices"),
            QVariantMap{{"key", "chat"}, {"title", "Chat"}, {"type", "font"}, {"group", "Fonts"}, {"default", systemFont.toString()}},
            QVariantMap{{"key", "interface"}, {"title", "Interface"}, {"type", "font"}, {"group", "Fonts"}, {"default", systemFont.toString()}},
            QVariantMap{{"key", "code"}, {"title", "Code"}, {"type", "fontFamily"}, {"group", "Fonts"}, {"default", systemFont.family()}}
        }, {}, {});
        QScrollArea scroll;
        scroll.setWidgetResizable(true);
        auto* page = SettingsForm::renderWidgets(form, QString());
        scroll.setWidget(page);
        scroll.resize(1100, 420);
        scroll.show();
        auto* first = page->findChild<QComboBox*>("first");
        auto* second = page->findChild<QComboBox*>("second");
        auto* family = page->findChild<QFontComboBox*>("chatFontFamily");
        auto* other = page->findChild<QFontComboBox*>("interfaceFontFamily");
        auto* code = page->findChild<QFontComboBox*>("code");
        auto* slider = page->findChild<QSlider*>("chatFontSizeSlider");
        auto* otherSlider = page->findChild<QSlider*>("interfaceFontSizeSlider");
        auto* size = page->findChild<QSpinBox*>("chatFontSize");
        auto* otherSize = page->findChild<QSpinBox*>("interfaceFontSize");
        QVERIFY(first && second && family && other && code && slider && otherSlider && size && otherSize);
        const auto boxes = page->findChildren<QGroupBox*>();
        QCOMPARE(boxes.size(), 1);
        QCOMPARE(boxes.first()->title(), QStringLiteral("Fonts"));
        const auto aligned = [&] {
            const int x = first->mapTo(page, QPoint()).x();
            const int digit = page->fontMetrics().horizontalAdvance(QLatin1Char('0'));
            return second->mapTo(page, QPoint()).x() == x
                && first->width() == second->width()
                && first->width() <= 48 * digit
                && scroll.horizontalScrollBar()->maximum() == 0
                && slider->mapTo(page, QPoint()).x() + slider->width() <= page->width()
                && family->mapTo(page, QPoint()).x() < x
                && family->mapTo(page, QPoint()).x() == other->mapTo(page, QPoint()).x()
                && family->mapTo(page, QPoint()).x() == code->mapTo(page, QPoint()).x()
                && family->width() == other->width()
                && code->width() > family->width()
                && size->width() == otherSize->width()
                && slider->width() > 0
                && otherSlider->width() == slider->width()
                && code->mapTo(page, QPoint()).x() + code->width()
                    == slider->mapTo(page, QPoint()).x() + slider->width()
                && slider->mapTo(page, QPoint()).x() == otherSlider->mapTo(page, QPoint()).x();
        };
        QTRY_VERIFY(aligned());
        const int wideWidth = first->width();
        const int wideFamily = family->width();
        const int wideSlider = slider->width();
        const int spinWidth = size->width();
        scroll.resize(520, 420);
        QTRY_VERIFY(aligned());
        QVERIFY(first->width() < wideWidth);
        QVERIFY(family->width() < wideFamily);
        QVERIFY(slider->width() < wideSlider);
        QCOMPARE(size->width(), spinWidth);
        auto font = page->font();
        font.setPointSize(18);
        page->setFont(font);
        scroll.resize(1100, 480);
        QTRY_VERIFY(aligned());
    }

    void importedSizesOutsideNormalRangeRemainEditable()
    {
        QFont small = systemFont;
        small.setPointSizeF(7.4);
        QFont large = systemFont;
        large.setPointSizeF(34.5);
        SettingsForm::Form form({
            QVariantMap{{"key", "small"}, {"title", "Small"}, {"type", "font"}, {"default", small.toString()}},
            QVariantMap{{"key", "large"}, {"title", "Large"}, {"type", "font"}, {"default", large.toString()}}
        }, {}, {});
        std::unique_ptr<QWidget> editor(SettingsForm::renderWidgets(form, QString()));
        auto* smallSize = editor->findChild<QSpinBox*>(QStringLiteral("smallFontSize"));
        auto* largeSize = editor->findChild<QSpinBox*>(QStringLiteral("largeFontSize"));
        QVERIFY(smallSize);
        QVERIFY(largeSize);
        QCOMPARE(smallSize->minimum(), 7);
        QCOMPARE(smallSize->value(), 7);
        QCOMPARE(largeSize->maximum(), 35);
        QCOMPARE(largeSize->value(), 35);

        smallSize->setValue(9);
        QFont saved;
        QVERIFY(saved.fromString(form.values().value("small").toString()));
        QCOMPARE(saved.pointSize(), 9);
        largeSize->setValue(30);
        QVERIFY(saved.fromString(form.values().value("large").toString()));
        QCOMPARE(saved.pointSize(), 30);
    }

    void forcedModesApplyActualPaletteAndRestoreNative()
    {
        auto* options = MLOptions::instance();
        const auto savedMode = options->value<QString>(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        const auto savedLight = options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME);
        const auto savedDark = options->value<QString>(APPEARANCE_SYSTEM_DARK_SCHEME);
        const auto savedCatalog = options->value<QString>(APPEARANCE_CUSTOM_SCHEMES);
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, QString());
        options->setValue(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        options->setValue(APPEARANCE_SYSTEM_LIGHT_SCHEME, QStringLiteral(""));
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, QStringLiteral(""));
#ifdef Q_OS_WIN
        // Offscreen runs can start with Fusion and miss the native transition.
        const auto startupStyle = QApplication::style()->objectName();
        const auto restoreStyle = qScopeGuard([&] {
            if (QApplication::style()->objectName() != startupStyle)
                QApplication::setStyle(startupStyle);
        });
        if (startupStyle == QLatin1String("fusion"))
            QVERIFY(QApplication::setStyle(QStringLiteral("windows")));
#endif
        const auto native = QApplication::palette();
        const auto originalStyle = QApplication::style()->objectName();
        initializeApplicationAppearance(*qApp);
        verifyMenuIconColumnFollowsFont();
        {
            QMenu popup;
            popup.ensurePolished();
            const QColor hover("#ddeeff"), selected("#aaccee");
            const QScopedValueRollback<SelectionColors> restoreSelection(selectionColors());
            selectionColors().hover = hover;
            selectionColors().menu = selected;
            QStyleOptionMenuItem item;
            item.initFrom(&popup);
            item.state |= QStyle::State_Selected;
            item.rect = QRect(0, 0, 200, 32);
            item.text = QStringLiteral("Action A");
            const auto sample = [&] {
                QImage image(item.rect.size(), QImage::Format_ARGB32);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                popup.style()->drawControl(QStyle::CE_MenuItem, &item, &painter, &popup);
                painter.end();
                return image.pixelColor(160, 16);
            };
            QCOMPARE(sample(), selected);
            QMouseEvent move(QEvent::MouseMove, QPointF(1, 1), QPointF(1, 1),
                             Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&popup, &move);
            QCOMPARE(sample(), hover);
            selectionColors().hover = QColor(10, 20, 30, 0);
            QCOMPARE(sample(), item.palette.color(QPalette::Window));
            item.state |= QStyle::State_Sunken;
            QCOMPARE(sample(), selected);
            item.state &= ~QStyle::State_Sunken;
            QTest::keyClick(&popup, Qt::Key_Down);
            QCOMPARE(sample(), selected);
            item.checked = true;
            item.checkType = QStyleOptionMenuItem::NonExclusive;
            const auto render = [&](bool active) {
                item.state.setFlag(QStyle::State_Selected, active);
                QImage image(item.rect.size(), QImage::Format_ARGB32);
                image.fill(Qt::white);
                QPainter painter(&image);
                popup.style()->drawControl(QStyle::CE_MenuItem, &item, &painter, &popup);
                painter.end();
                return image;
            };
            for (int alpha : {0, 128, 255}) {
                selectionColors().menu.setAlpha(alpha);
                QVERIFY(render(true) != render(false));
            }
            item.menuItemType = QStyleOptionMenuItem::Separator;
            item.text.clear();
            item.rect.setHeight(33);
            selectionColors().menuBackground = QColor("#ffffff");
            selectionColors().menuNormalText = QColor("#000000");
            QCOMPARE(sample(), QColor("#cccccc"));
            selectionColors().menuBackground = QColor("#000000");
            selectionColors().menuNormalText = QColor("#ffffff");
            QCOMPARE(sample(), QColor("#333333"));
        }
        verifyDocumentTabActivationRepaintsWholeBar();
        QMenu menu;
        menu.ensurePolished();
        auto* proxy = qobject_cast<QProxyStyle*>(menu.style());
        QVERIFY(proxy);
        QComboBox combo;
        QTabWidget tabs;
        combo.show();
        tabs.show();
        for (const auto& mode : {QStringLiteral("light"), QStringLiteral("dark")}) {
            options->setValue(APPEARANCE_DESKTOP_MODE, mode);
            // Appearance changes are queued to avoid palette changes inside option signals.
            QTRY_COMPARE(effectiveApplicationColorScheme(), mode);
            const auto expected = AppearancePalette::builtinForScheme(mode).widgetPalette();
            QCOMPARE(QApplication::palette().color(QPalette::Window), expected.color(QPalette::Window));
            QCOMPARE(QApplication::palette().color(QPalette::WindowText), expected.color(QPalette::WindowText));
            QTRY_COMPARE(combo.palette().color(QPalette::Button), expected.color(QPalette::Button));
            QTRY_COMPARE(tabs.palette().color(QPalette::WindowText), expected.color(QPalette::WindowText));
            QTRY_COMPARE(menu.palette().color(QPalette::Text), expected.color(QPalette::Text));
#ifdef Q_OS_WIN
            if (originalStyle.startsWith(QLatin1String("windows"))) {
                QCOMPARE(combo.style()->objectName(), QStringLiteral("fusion"));
                QCOMPARE(tabs.style()->objectName(), QStringLiteral("fusion"));
                QCOMPARE(proxy->baseStyle()->objectName(), QStringLiteral("fusion"));
            }
#endif
        }
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, QStringLiteral("nordic"));
        QTRY_COMPARE(effectiveApplicationColorScheme(), QStringLiteral("nordic"));
        const auto nordic = AppearancePalette::builtinForScheme(QStringLiteral("nordic"));
        QCOMPARE(QApplication::palette().color(QPalette::ButtonText), nordic.text);
#ifdef Q_OS_MACOS
        if ((originalStyle == QLatin1String("macos") || originalStyle == QLatin1String("macintosh"))
            && native.color(QPalette::Window).lightness() >= 128)
            QCOMPARE(QApplication::style()->objectName(), QStringLiteral("fusion"));
#endif
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, QString());
        QTRY_COMPARE(effectiveApplicationColorScheme(), QStringLiteral("dark"));
        auto dark = AppearancePalette::builtinForScheme(QStringLiteral("dark"));
        dark.advancedSelection = true;
        dark.unreadChannel = QColor("#123456");
        AppearanceCatalog catalog;
        QVERIFY(catalog.setEntry(QStringLiteral("dark"), dark.toEntry(QStringLiteral("Theme A"), true)));
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, catalog.toJson());
        QTRY_COMPARE(qApp->property(UnreadChannelProperty).value<QColor>(), dark.unreadChannel);
        options->setValue(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        QTRY_COMPARE(effectiveApplicationColorScheme(), QStringLiteral("default"));
        QCOMPARE(QApplication::style()->objectName(), originalStyle);
        QCOMPARE(proxy->baseStyle()->objectName(), originalStyle);
        QVERIFY(!qApp->property(UnreadChannelProperty).value<QColor>().isValid());
        QCOMPARE(QApplication::palette().color(QPalette::Window), native.color(QPalette::Window));
        QCOMPARE(QApplication::palette().color(QPalette::WindowText), native.color(QPalette::WindowText));
        QVERIFY(options->value<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME).isEmpty());
        QVERIFY(options->value<QString>(APPEARANCE_SYSTEM_DARK_SCHEME).isEmpty());
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, savedCatalog);
        options->setValue(APPEARANCE_SYSTEM_LIGHT_SCHEME, savedLight);
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, savedDark);
        options->setValue(APPEARANCE_DESKTOP_MODE, savedMode);
    }

private:
    static void verifyDocumentTabActivationRepaintsWholeBar()
    {
        struct Bar : QTabBar {
            using QTabBar::QTabBar;
            QRegion painted;
            void paintEvent(QPaintEvent* event) override
            {
                painted += event->region();
                QTabBar::paintEvent(event);
            }
        };
        QWidget host;
        host.resize(360, 80);
        Bar bar(&host);
        bar.setDocumentMode(true);
        bar.addTab(QStringLiteral("One"));
        bar.addTab(QStringLiteral("Two"));
        bar.resize(320, bar.sizeHint().height());
        host.show();
        QTRY_VERIFY(!bar.painted.isEmpty());
        auto palette = bar.palette();
        for (int i = 0; i < QPalette::NColorRoles; ++i) {
            const auto role = static_cast<QPalette::ColorRole>(i);
            palette.setBrush(QPalette::Inactive, role, palette.brush(QPalette::Active, role));
        }
        bar.setPalette(palette);
        QCoreApplication::processEvents();
        for (auto type : {QEvent::WindowDeactivate, QEvent::WindowActivate}) {
            bar.painted = QRegion();
            QEvent change(type);
            QCoreApplication::sendEvent(&bar, &change);
            // Simulate a small damage region from an overlay in this frame.
            bar.update(22, 0, 9, bar.height());
            QTRY_VERIFY((QRegion(bar.rect()) - bar.painted).isEmpty());
        }
    }

    static void verifyMenuIconColumnFollowsFont()
    {
        QMenu menu;
        auto* submenu = menu.addMenu(QStringLiteral("Group"));
        QPixmap image(96, 96);
        image.fill(Qt::red);
        for (auto* popup : {&menu, submenu}) {
            auto* action = popup->addAction(QIcon(image), QStringLiteral("Action"));
            popup->ensurePolished();
            const auto extent = [popup](int points) {
                QFont font = popup->font();
                font.setPointSize(points);
                popup->setFont(font);
                popup->resize(popup->sizeHint());
                return popup->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, popup);
            };
            const int small = extent(9);
            const int large = extent(26);
            QVERIFY(large > small);
            QVERIFY(popup->actionGeometry(action).height() >= large);
            QCOMPARE(extent(9), small);
        }
    }
};

QTEST_MAIN(ApplicationFontTest)
#include "ApplicationFontTest.moc"
