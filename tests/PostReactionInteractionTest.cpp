#include "ui/ButtonFeedback.h"
#include "SettingsWindow.h"
#include "ui/ApplicationAppearance.h"
#include "ui/ColorSchemeEditor.h"
#include "options/ApplicationSettings.h"
#include <QDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QGroupBox>
#include <QScrollArea>
#include <QTextBrowser>
#include <QSpinBox>
#include <QColorDialog>
#include <QInputDialog>
#include <QTreeWidget>
#include <QTabWidget>
#include <QTabBar>
#include <QScrollBar>
#include <QToolButton>
#include <algorithm>

#include <QApplication>
#include <QCursor>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsEffect>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QListWidget>
#include <QImage>
#include "backend/ThreadFollowService.h"
#include <QPainter>
#include <QPixmap>
#include <QStyleOption>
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

#include <QCryptographicHash>
#include "backend/Backend.h"
#include "backend/NetworkSessionContext.h"
#include "reactions/ReactionUsageTracker.h"
#include "backend/Storage.h"
#include "backend/emoji/EmojiInfo.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "chat-area/post/PostWidget.h"
#include "AccountTestSession.h"
#include "chat-area/PostListWidget.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChatLogWidget.h"
#include "graphics/AppearancePalette.h"
#include "chat-area/post/ThreadSummaryWidget.h"
#include "backend/FollowingModel.h"
#include "options/MLOptions.h"
#include "ui/ContextMenus.h"
#include "Settings.h"
#include "chat-area/post/PostTimestampPresentation.h"
#include "ui/IconUtils.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ThreadNavigationOptions.h"
#include "ui/ThemeIconWidgets.h"
#include "chat-area/post/ReactionChipStyle.h"
#include "chat-area/post/reactions/PostReaction.h"
#include "chat-area/post/reactions/PostReactionList.h"

using namespace Mattermost;

class HoverTestList final : public PostListWidget
{
public:
    using PostListWidget::hoverHighlightOverlayColor;
    using PostListWidget::hoverHighlightRect;
protected:
    QWidget* createItemWidget(int) override { return nullptr; }
};

class PostReactionInteractionTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Set the Windows settings scope before MLOptions is created.
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("post-reaction-interaction-test"));
    }

    void serverReactionHistorySurvivesEndpointSpellingChanges()
    {
        const auto key = [](const QByteArray& url) {
            return QStringLiteral("reaction_usage/servers/%1/popularity_v1").arg(
                QString::fromLatin1(QCryptographicHash::hash(url, QCryptographicHash::Sha256).toHex()));
        };
        const QByteArray origin("https://ranking.invalid");
        auto* options = MLOptions::instance();
        ReactionUsageModel seed;
        seed.seedIfEmpty(defaultReactionSeedNames());
        options->setValue(key(origin + "/"), serializeReactionUsage(seed.ranking()));
        ReactionUsageModel history;
        history.recordUse(QStringLiteral("custom_a"));
        options->setValue(key(origin), serializeReactionUsage(history.ranking()));

        NetworkSessionContext session;
        session.setHost(QString::fromLatin1(origin));
        Storage storage(&session);
        auto& tracker = ReactionUsageTracker::instance(storage.serverEndpoint());
        QCOMPARE(tracker.topNames(), QStringList{QStringLiteral("custom_a")});
        QCOMPARE(&tracker, &ReactionUsageTracker::instance(QString::fromLatin1(origin)));
        QCOMPARE(&tracker, &ReactionUsageTracker::instance(QStringLiteral("https://ranking.invalid:443/")));
        QVERIFY(&tracker != &ReactionUsageTracker::instance(QStringLiteral("https://ranking.invalid/sub/")));
        QVERIFY(&tracker != &ReactionUsageTracker::instance(QStringLiteral("https://ranking.invalid:8443/")));

        const QString me = QStringLiteral("user_a");
        const QString id = QStringLiteral("post_a");
        const QString name = QStringLiteral("eyes");
        storage.addUser(QJsonObject{{"id", me}}, true);
        BackendChannel channel(storage, QJsonObject{{"id", "channel_a"}, {"type", "O"}});
        QVERIFY(channel.addPost(QJsonObject{{"id", id}, {"channel_id", "channel_a"},
                                            {"user_id", me}, {"create_at", 1}}));
        channel.addPostReaction(id, QStringLiteral("user_b"), name);
        QCOMPARE(tracker.topNames(), QStringList{QStringLiteral("custom_a")});
        channel.addPostReaction(id, me, name);
        channel.addPostReaction(id, me, name);
        channel.removePostReaction(id, me, name);
        QCOMPARE(tracker.topNames().first(), name);
        const auto saved = deserializeReactionUsage(options->value<QByteArray>(key(origin + "/")));
        QCOMPARE(saved.size(), 2);
        QCOMPARE(saved.first().name, name);
        QCOMPARE(saved.first().count, quint64(1));
    }

    void confirmedMessageEmojiUseLocalNamesOnce()
    {
        EmojiRegistry registry;
        registry.addCustomEmoji(QStringLiteral("custom_a"), QStringLiteral("emoji-a.png"));
        QSignalSpy requests(&registry, &EmojiRegistry::customEmojiRequested);
        auto& tracker = ReactionUsageTracker::instance(QString());
        const auto before = serializeReactionUsage(tracker.ranking());
        tracker.recordMessage(QStringLiteral("> :grin:\n```\n:fire:\n```\n"
                                             "`:eyes:` https://a.invalid/:rocket: :unknown_a:"), registry);
        QCOMPARE(serializeReactionUsage(tracker.ranking()), before);
        tracker.recordMessage(QString::fromUtf8("Text :eyes: :custom_a: :) 🚀 👀"), registry);
        const QStringList expected{QStringLiteral("eyes"), QStringLiteral("rocket"),
                                   QStringLiteral("slightly_smiling_face"), QStringLiteral("custom_a")};
        QCOMPARE(tracker.topNames(4), expected);
        QCOMPARE(tracker.ranking().first().count, quint64(1));
        QCOMPARE(requests.count(), 0);
    }

    void threadBalloonUsesPhysicalPixels()
    {
        const auto path = QStringLiteral(":/icons/message-balloon");
        for (int extent : {17, 19, 27}) {
            for (qreal dpr : {1.0, 1.25, 1.5, 2.0}) {
                const QSize size(extent, extent);
                const auto icon = IconUtils::tintedSymbolicPixmap(path, Qt::white, size, dpr);
                QVERIFY(!icon.isNull());
                QCOMPARE(icon.size(), QSize(qRound(extent * dpr), qRound(extent * dpr)));
                QCOMPARE(icon.devicePixelRatioF(), dpr);
                const auto pixels = icon.toImage();
                int maxAlpha = 0;
                for (int y = 0; y < pixels.height(); ++y)
                    for (int x = 0; x < pixels.width(); ++x)
                        maxAlpha = qMax(maxAlpha, qAlpha(pixels.pixel(x, y)));
                QVERIFY(maxAlpha > 0);
                QCOMPARE(qAlpha(pixels.pixel(0, 0)), 0);
            }
        }
    }

    void settingsButtonContrast()
    {
        const auto saved = selectionColors();
        const auto restore = qScopeGuard([saved] { selectionColors() = saved; });
        SettingsWindow settings;
        auto* edit = settings.findChild<QPushButton*>("editColorSchemes");
        QVERIFY(edit);
        for (const auto* id : {"mattermostish", "amber-dusk", "light"}) {
            auto theme = AppearancePalette::builtinForScheme(QString::fromLatin1(id));
            theme.initializeSelection();
            QCOMPARE(theme.selection.buttonNormalText, theme.text);
            QCOMPARE(theme.selection.buttonHoverText, theme.text);
            // Imported schemes can retain a general foreground for light surfaces.
            selectionColors() = theme.selection;
            selectionColors().buttonNormalText = selectionColors().buttonHoverText = theme.window;
            settings.setPalette(theme.widgetPalette());
            edit->setAttribute(Qt::WA_UnderMouse, false);
            QCOMPARE(buttonInk(*edit, buttonColors(*edit), Qt::transparent), theme.text);
            edit->setAttribute(Qt::WA_UnderMouse);
            QCOMPARE(buttonInk(*edit, buttonColors(*edit), Qt::transparent), theme.text);
            QCOMPARE(buttonColors(*edit).hover, theme.selection.buttonHover);
            edit->setDown(true);
            QCOMPARE(buttonInk(*edit, buttonColors(*edit), Qt::transparent), theme.selection.buttonText);
            edit->setDown(false);
            edit->setEnabled(false);
            QCOMPARE(buttonInk(*edit, buttonColors(*edit), theme.muted), theme.muted);
            edit->setEnabled(true);
        }
    }

    void threadAccentEditor()
    {
        ApplicationSettingsFeatures features;
        features.desktop = true;
        std::unique_ptr<SettingsForm::Form> form(createApplicationSettings(nullptr, features));
        const auto original = form->values();
        QTimer::singleShot(0, this, [] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { dialog->reject(); });
            auto* unread = dialog->findChild<QPushButton*>("schemeColor_unreadChannel");
            auto* sidebar = dialog->findChild<QPushButton*>("schemeColor_sidebarBackground");
            auto* text = dialog->findChild<QPushButton*>("schemeColor_sidebarText");
            auto* header = dialog->findChild<QPushButton*>("schemeColor_sidebarHeader");
            auto* headerText = dialog->findChild<QPushButton*>("schemeColor_sidebarHeaderText");
            auto* chat = dialog->findChild<QPushButton*>("schemeColor_background");
            auto* preview = dialog->findChild<QListWidget*>();
            QVERIFY(unread && sidebar && text && header && headerText && chat && preview);
            auto* mode = dialog->findChild<QComboBox*>("schemeMode");
            auto* reset = dialog->findChild<QPushButton*>("schemeResetAdvanced");
            QVERIFY(mode && reset);
            auto* scroll = dialog->findChild<QScrollArea*>("schemeColorScroll");
            QVERIFY(scroll);
            const auto groups = scroll->widget()->findChildren<QGroupBox*>(QString(), Qt::FindDirectChildrenOnly);
            QCOMPARE(groups.size(), 5);
            auto* vimFocus = dialog->findChild<QPushButton*>("schemeColor_vimFocus");
            QVERIFY(vimFocus && !vimFocus->isVisible());
            QCOMPARE(vimFocus->parentWidget(), groups.first());
            for (const auto* zone : {"sidebar", "destination", "header", "chat", "composer"}) {
                auto* active = dialog->findChild<QPushButton*>(QStringLiteral("schemeColor_")
                    + QString::fromLatin1(zone) + QStringLiteral("ButtonActive"));
                QVERIFY(active && !active->isVisible());
            }
            for (auto* box : groups) QVERIFY(box->isFlat());
            QCOMPARE(mode->currentIndex(), 0);
            QVERIFY(sidebar->isVisible() && chat->isVisible());
            QVERIFY(!text->isVisible() && !header->isVisible() && !unread->isVisible());
            mode->setCurrentIndex(1);
            QVERIFY(text->isVisible() && header->isVisible() && unread->isVisible());
            QVERIFY(vimFocus->isVisible());
            for (auto* box : groups) {
                QVERIFY(box->isVisible() && !box->isFlat());
                QVERIFY(!box->title().isEmpty());
            }
            auto* bar = dialog->findChild<QPushButton*>("schemeColor_destinationBackground");
            auto* icon = dialog->findChild<QPushButton*>("schemeColor_destinationButtonText");
            QVERIFY(bar && icon && bar->isVisible() && icon->isVisible());
            QCOMPARE(bar->y(), icon->y());
            QCOMPARE(bar->x(), sidebar->x());
            QCOMPARE(icon->x(), text->x());
            QCOMPARE(header->y(), headerText->y());
            QVERIFY(!header->geometry().intersects(headerText->geometry()));
            QCOMPARE(preview->item(0)->background().color(), QColor(header->toolTip()));
            auto* hover = dialog->findChild<QPushButton*>("schemeColor_sidebarHover");
            auto* hoverText = dialog->findChild<QPushButton*>("schemeColor_sidebarHoverText");
            auto* selected = dialog->findChild<QPushButton*>("schemeColor_sidebarSelected");
            auto* menu = dialog->findChild<QPushButton*>("schemeColor_hover");
            auto* composerAlpha = dialog->findChild<QPushButton*>("schemeColor_composerTextSelection");
            auto* input = dialog->findChild<QLineEdit*>("schemeComposerPreview");
            QVERIFY(hover && selected && menu && hoverText && composerAlpha && input);
            QVERIFY(!dialog->findChild<QSpinBox*>("schemeOpacity_sidebarHover"));
            QCoreApplication::processEvents();
            QCOMPARE(hover->y(), hoverText->y());
            QCOMPARE(hover->x(), sidebar->x());
            QCOMPARE(hoverText->x(), text->x());
            QVERIFY(hover->x() < hoverText->x());
            const auto changeAlpha = [](QPushButton* button, int alpha, bool accept = true) {
                QTimer::singleShot(0, button, [button, alpha, accept] {
                    auto* picker = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(picker);
                    const auto cancel = qScopeGuard([picker] { if (picker->isVisible()) picker->reject(); });
                    auto* spin = picker->findChild<QSpinBox*>("paletteAlpha");
                    QVERIFY(spin && spin->isVisible());
                    QCOMPARE(spin->value(), qRound(QColor(button->toolTip()).alphaF() * 100));
                    spin->setValue(qRound(alpha * 100.0 / 255));
                    if (accept) picker->accept();
                    else picker->reject();
                });
                button->click();
            };
            QCOMPARE(QColor(menu->toolTip()).alpha(), 31);
            changeAlpha(menu, 100, false);
            QCOMPARE(QColor(menu->toolTip()).alpha(), 31);
            changeAlpha(composerAlpha, 102);
            QCOMPARE(input->palette().color(QPalette::Highlight).alpha(), 102);
            changeAlpha(hover, 51);
            changeAlpha(selected, 128);
            QCOMPARE(preview->item(1)->background().color().alpha(), 51);
            QCOMPARE(preview->palette().color(QPalette::Highlight).alpha(), 128);
            mode->setCurrentIndex(0);
            QVERIFY(!reset->isVisible() && !hover->isVisible());
            mode->setCurrentIndex(1);
            QCOMPARE(QColor(hover->toolTip()).alpha(), 51);
            QCOMPARE(QColor(selected->toolTip()).alpha(), 128);
            reset->click();
            QCOMPARE(QColor(hover->toolTip()).alpha(), 31);
            QCOMPARE(QColor(selected->toolTip()).alpha(), 255);
            mode->setCurrentIndex(0);
            auto* toggle = dialog->findChild<QToolButton*>("schemeThreadAccents");
            auto* opacity = dialog->findChild<QSpinBox*>("schemeThreadOpacity");
            auto* last = dialog->findChild<QPushButton*>("schemeThreadColor11");
            auto* randomColors = dialog->findChild<QCheckBox*>("schemeRandomThreadColors");
            QVERIFY(toggle && opacity && last && randomColors);
            const auto saved = selectionColors();
            const auto restore = qScopeGuard([saved] { selectionColors() = saved; });
            const auto mixed = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish"));
            selectionColors() = mixed.selection;
            selectionColors().buttonNormalText = selectionColors().buttonHoverText = mixed.selection.messageText;
            dialog->setPalette(mixed.widgetPalette());
            QCOMPARE(buttonInk(*toggle, buttonColors(*toggle), Qt::transparent), mixed.text);
            QVERIFY(!opacity->isVisible() && !last->isVisible());
            toggle->click();
            QCOMPARE(buttonInk(*toggle, buttonColors(*toggle), Qt::transparent), mixed.selection.buttonText);
            QVERIFY(randomColors->isChecked() && !last->isVisible());
            randomColors->click();
            QVERIFY(opacity->isVisible() && last->isVisible());
            auto* add = dialog->findChild<QPushButton*>("schemeAddThreadColor");
            auto* bubble = dialog->findChild<QWidget*>("schemeThreadPreview");
            QVERIFY(add && bubble);
            add->click();
            auto* added = dialog->findChild<QPushButton*>("schemeThreadColor12");
            QVERIFY(added);
            QCOMPARE(dialog->findChild<QPushButton*>("schemeThreadColor11"), last);
            QTimer::singleShot(0, dialog, [] {
                auto* picker = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
                QVERIFY(picker);
                picker->setCurrentColor(QColor("#123456"));
                picker->accept();
            });
            added->click();
            QCOMPARE(bubble->grab().toImage().pixelColor(1, 4), QColor("#123456"));
            for (int index = 13; index < 64; ++index) add->click();
            QVERIFY(!add->isEnabled());
            QVERIFY(dialog->findChild<QPushButton*>("schemeThreadColor63"));
            QCOMPARE(dialog->findChild<QPushButton*>("schemeThreadColor12"), added);
            randomColors->click();
            QVERIFY(opacity->isVisible() && !last->isVisible());
            QCOMPARE(opacity->value(), 7);
            opacity->setValue(0);
            QCOMPARE(dialog->findChild<QPushButton*>("schemeThreadColor11"), last);
            toggle->click();
            QVERIFY(!opacity->isVisible());
        });
        editColorSchemes(*form, nullptr);
        QCOMPARE(form->values(), original);
    }

    void namedThemeColors()
    {
        SettingsForm::Form form({QVariantMap{{"key", APPEARANCE_CUSTOM_SCHEMES}, {"type", "string"}, {"default", QString()}}},
            [](const QVariantMap&) { return QVariant(QString()); }, [](const QVariantMap&) { return true; });
        QTimer::singleShot(0, this, [] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
            auto* schemes = dialog->findChild<QComboBox*>("colorSchemeEditorSchemes");
            auto* toggle = dialog->findChild<QToolButton*>("schemePalette");
            auto* rows = dialog->findChild<QTreeWidget*>("schemePaletteRows");
            auto* hover = dialog->findChild<QPushButton*>("schemeColor_sidebarHover");
            QVERIFY(schemes && toggle && rows && hover);
            for (const auto* id : {"amber-dusk", "mattermostish"}) {
                schemes->setCurrentIndex(schemes->findData(QString::fromLatin1(id)));
                QVERIFY(toggle->isVisible() && !rows->isVisible());
                toggle->click();
                QCoreApplication::processEvents();
                QVERIFY(rows->isVisible() && rows->topLevelItemCount() > 1);
                QCOMPARE(rows->verticalScrollBar()->maximum(), 0);
                QVERIFY(rows->viewport()->rect().contains(rows->visualItemRect(
                    rows->topLevelItem(rows->topLevelItemCount() - 1))));
                for (const auto* name : {"Surface 0", "Surface 1", "Text", "Accent"})
                    QCOMPARE(rows->findItems(QString::fromLatin1(name), Qt::MatchExactly, 1).size(), 1);
                const auto linkPixels = [](QPushButton* button) {
                    const auto image = button->icon().pixmap(button->iconSize()).toImage();
                    return image.copy(image.width() * 2 / 3, 0, image.width() / 3, image.height());
                };
                auto* avatar = dialog->findChild<QPushButton*>("schemeColor_avatar");
                QVERIFY(avatar);
                QCOMPARE(hover->size(), avatar->size());
                const auto manual = linkPixels(avatar);
                QImage blank = manual;
                blank.fill(Qt::transparent);
                QCOMPARE(manual, blank);
                QVERIFY(linkPixels(hover) != blank);
                const auto savedPalette = hover->palette();
                auto colors = savedPalette;
                colors.setColor(QPalette::ButtonText, QColor("#121212"));
                hover->setPalette(colors);
                const auto darkIcon = linkPixels(hover);
                colors.setColor(QPalette::ButtonText, QColor("#efefef"));
                hover->setPalette(colors);
                QVERIFY(linkPixels(hover) != darkIcon);
                hover->setPalette(savedPalette);
                QTimer::singleShot(0, dialog, [] {
                    auto* picker = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(picker);
                    const auto cancel = qScopeGuard([picker] { if (picker->isVisible()) picker->reject(); });
                    auto* tabs = picker->findChild<QTabWidget*>();
                    auto* choices = picker->findChild<QTreeWidget*>("paletteChoices");
                    auto* alpha = picker->findChild<QSpinBox*>("paletteAlpha");
                    QVERIFY(tabs && choices && alpha);
                    QCOMPARE(tabs->currentIndex(), 1);
                    QCOMPARE(tabs->widget(0), picker->findChild<QColorDialog*>());
                    QVERIFY(tabs->tabBar()->width() >= tabs->tabBar()->sizeHint().width());
                    QVERIFY(tabs->tabBar()->rect().contains(tabs->tabBar()->tabRect(1)));
                    QVERIFY(!tabs->widget(0)->isEnabled() && alpha->isEnabled());
                    QTreeWidgetItem* linked = nullptr;
                    for (int i = 0; i < choices->topLevelItemCount(); ++i)
                        if (!choices->topLevelItem(i)->icon(0).isNull()) linked = choices->topLevelItem(i);
                    QVERIFY(linked);
                    choices->itemClicked(linked, 1);
                    QVERIFY(tabs->widget(0)->isEnabled());
                    choices->itemClicked(linked, 1);
                    QVERIFY(!tabs->widget(0)->isEnabled());
                    alpha->setValue(29);
                    picker->accept();
                });
                hover->click();
                QCOMPARE(QColor(hover->toolTip().section(QLatin1Char('\n'), -1)).alpha(), 74);
                auto* accent = dialog->findChild<QPushButton*>("schemeColor_accent");
                QVERIFY(accent);
                auto* row = rows->findItems("Accent", Qt::MatchExactly, 1).first();
                QTimer::singleShot(0, dialog, [] {
                    auto* picker = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
                    QVERIFY(picker);
                    picker->setCurrentColor(QColor("#123456"));
                    picker->accept();
                });
                rows->itemClicked(row, 0);
                QCOMPARE(accent->toolTip(), QStringLiteral("Accent\n#123456"));
                QCOMPARE(avatar->toolTip(), AppearancePalette::builtinForScheme(id).avatar.name());
                if (QString::fromLatin1(id) == "mattermostish") {
                    QCOMPARE(hover->toolTip(), QStringLiteral("Accent\n#4a123456"));
                    auto* selection = dialog->findChild<QPushButton*>("schemeColor_chatTextSelection");
                    QVERIFY(selection);
                    QCOMPARE(selection->toolTip(), QStringLiteral("LightAccent\n#e85d89ea"));
                    for (const auto* name : {"Base", "LightBase", "LightText", "LightSubtext", "LightAccent"})
                        QCOMPARE(rows->findItems(QString::fromLatin1(name), Qt::MatchExactly, 1).size(), 1);
                }
                QTimer::singleShot(0, dialog, [] {
                    auto* prompt = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                    QVERIFY(prompt);
                    prompt->setTextValue("Color A");
                    prompt->accept();
                });
                rows->itemActivated(row, 1);
                QCOMPARE(accent->toolTip(), QStringLiteral("Color A\n#123456"));
            }
            dialog->accept();
        });
        editColorSchemes(form, nullptr);
        const auto catalog = AppearanceCatalog::fromJson(form.values().value(APPEARANCE_CUSTOM_SCHEMES).toString());
        for (const auto* id : {"amber-dusk", "mattermostish"}) {
            auto entry = catalog.entry(id);
            auto links = entry.value("links").toObject();
            QVERIFY(!links.isEmpty());
            QVERIFY(!links.contains("avatar"));
            QVERIFY(links.contains("vimFocus"));
            QCOMPARE(links.value("vimFocus"), links.value("accent"));
            for (const auto& item : entry.value("palette").toArray()) {
                const auto target = item.toObject().value("id");
                if (QString::fromLatin1(id) == "amber-dusk" && target == links.value("window"))
                    QCOMPARE(item.toObject().value("name").toString(), QStringLiteral("Base 0"));
                if (QString::fromLatin1(id) == "amber-dusk" && target == links.value("background"))
                    QCOMPARE(item.toObject().value("name").toString(), QStringLiteral("Base 2"));
                int uses = 0;
                for (const auto& value : links) if (value == target) ++uses;
                if (target.toString() == "Base" && QString::fromLatin1(id) == "mattermostish") {
                    QCOMPARE(links.value("window"), target);
                    QCOMPARE(item.toObject().value("rgb").toString(), AppearancePalette::builtinForScheme(id).window.name());
                } else {
                    QVERIFY(uses > 1);
                }
            }
            if (QString::fromLatin1(id) == "amber-dusk") {
                QCOMPARE(entry.value("chat").toObject().value("threadAccents").toArray().at(8).toString(),
                         QStringLiteral("#123456"));
                QVERIFY(links.contains("window"));
                QCOMPARE(links.value("window"), links.value("accentText"));
                QVERIFY(links.contains("background"));
                QCOMPARE(links.value("composerBackground"), links.value("background"));
                QVERIFY(links.value("window") != links.value("header"));
                QVERIFY(!links.contains("thread2"));
                QVERIFY(links.contains("thread0"));
                QCOMPARE(links.value("thread0"), links.value("link"));
            } else {
                for (const auto& key : links.keys()) QVERIFY(!key.startsWith("thread"));
                QCOMPARE(links.value("sidebarHover"), links.value("accent"));
                QCOMPARE(links.value("window").toString(), QStringLiteral("Base"));
                QCOMPARE(links.value("destinationBackground").toString(), QStringLiteral("Surface 0"));
                QCOMPARE(links.value("destinationButtonText"), links.value("sidebarText"));
                QCOMPARE(links.value("sidebarText").toString(), QStringLiteral("Text"));
                QCOMPARE(links.value("background").toString(), QStringLiteral("LightBase"));
                QCOMPARE(links.value("messageText").toString(), QStringLiteral("LightText"));
                QCOMPARE(links.value("chatTextSelection").toString(), QStringLiteral("LightAccent"));
                QCOMPARE(links.value("chatTextSelectionText").toString(), QStringLiteral("LightAccentText"));
            }
            links.insert("accent", "unknown");
            entry.insert("links", links);
            QVERIFY(!AppearanceCatalog::validEntry(entry));
        }
    }

    void inlineHoverCoversThreadBarAndBackground()
    {
        SingleAccountTestSession fixture(QStringLiteral("inline-hover"));
        auto& account = fixture.account;
        auto& storage = fixture.backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(fixture.backend, {{"id", "user-a"}, {"username", "user_a"}}));
        auto* channel = storage.addGroupChannel({{"id", "channel-a"}, {"type", "G"}});
        QVERIFY(channel);
        QVERIFY(channel->addPost({{"id", "root-a"}, {"channel_id", channel->id},
            {"user_id", "user-a"}, {"message", "Starter"}, {"create_at", 1}}));
        auto* reply = channel->addPost({{"id", "reply-a"}, {"channel_id", channel->id},
            {"user_id", "user-a"}, {"root_id", "root-a"}, {"message", "Reply"}, {"create_at", 2}});
        QVERIFY(reply);
        account.setThreadMode(channel->id, ThreadDisplayMode::Inline);
        const auto restore = qScopeGuard([&] { account.setThreadMode(channel->id, ThreadDisplayMode::Classic); });
        QVERIFY(account.inlineThreads(channel->id));
        const auto previousBackground = selectionColors().composerBackground;
        const auto restoreBackground = qScopeGuard([previousBackground] {
            selectionColors().composerBackground = previousBackground;
        });
        const QColor background("#465879");
        selectionColors().composerBackground = background;
        ChatArea area(&account, *channel, QString(), false);
        for (const auto* name : {"composerPanel", "composerInputContainer", "outgoingPostCreator",
                                 "attachButton", "sendButton", "formattingToolbarOverlay"}) {
            auto* part = area.findChild<QWidget*>(QString::fromLatin1(name));
            QVERIFY(part);
            QCOMPARE(part->palette().color(QPalette::Window), background);
        }
        auto* panel = area.findChild<QWidget*>("composerPanel");
        QVERIFY(panel->autoFillBackground());
        area.resize(640, 480);
        area.show();
        panel->show();
        area.layout()->activate();
        const int gapY = panel->y() - 1;
        QVERIFY(gapY > area.chatLog()->geometry().bottom());
        const auto gap = area.grab(QRect(0, gapY, area.width(), 1)).toImage();
        QCOMPARE(gap.pixelColor(gap.width() / 2, 0), background);
        auto* header = area.findChild<QWidget*>("headerPanel");
        QVERIFY(header);
        const auto chat = area.chatLog()->chatBackgroundColor();
        const auto divider = selectionColors().chatDivider.isValid()
            ? selectionColors().chatDivider : area.palette().color(QPalette::Mid);
        const auto setSurface = [](QWidget* part, QColor color) {
            auto palette = part->palette();
            palette.setColor(QPalette::Window, color);
            part->setPalette(palette);
        };
        for (bool matchHeader : {false, true}) {
            for (bool matchComposer : {false, true}) {
                setSurface(header, matchHeader ? chat : background);
                setSurface(panel, matchComposer ? chat : background);
                const auto pixels = area.grab().toImage();
                const auto at = [&](int y) {
                    return pixels.pixel(QPoint(0, y) * pixels.devicePixelRatio());
                };
                QCOMPARE(at(area.chatLog()->y() - 1), (matchHeader ? divider : background).rgba());
                QCOMPARE(at(area.chatLog()->geometry().bottom() + 1), (matchComposer ? divider : background).rgba());
                QCOMPARE(at(gapY), (matchComposer ? chat : background).rgba());
            }
        }
        setSurface(panel, background);
        area.hide();
        QVERIFY(area.inlineThreads());
        PostWidget widget(account, *reply, nullptr, &area);
        widget.resize(480, 100);
        auto* open = widget.findChild<QPushButton*>(QStringLiteral("inlineThreadButton"));
        QVERIFY(open);
        QVERIFY(open->isEnabled());
        widget.show();
        QTRY_COMPARE(widget.threadHintAnchor(), open);
        QSignalSpy requested(&area, &ChatArea::threadToggleRequested);
        QTest::mouseClick(open, Qt::LeftButton);
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested.first().first().toString(), QStringLiteral("root-a"));
        auto* root = channel->postIdToPost.value(reply->root_id);
        QVERIFY(root);
        PostWidget starter(account, *root, nullptr, &area);
        starter.resize(widget.size());
        const auto render = [](PostWidget& widget) {
            QImage image(widget.size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            widget.render(&image, QPoint(), QRegion(), QWidget::DrawWindowBackground);
            return image;
        };
        auto* avatar = starter.findChild<QWidget*>(QStringLiteral("authorAvatar"));
        QVERIFY(avatar);
        render(starter);
        const int edge = avatar->mapTo(&starter, QPoint()).x();
        QVERIFY(edge >= 4);
        for (int base : {25, 245}) {
            auto palette = widget.palette();
            palette.setColor(QPalette::Window, QColor(base, base, base));
            palette.setColor(QPalette::Base, QColor(base, base, base));
            palette.setColor(QPalette::Highlight, QColor(185, 95, 60));
            widget.setPalette(palette);
            QCOMPARE(open->palette().color(QPalette::ButtonText),
                     ThreadAppearance::instance().colors().accentFor(reply->root_id, palette));
            widget.setHovered(false, true);
            const auto normal = render(widget);
            starter.setPalette(palette);
            const auto parent = render(starter);
            QCOMPARE(parent.pixel(edge - 1, 5), normal.pixel(edge - 1, 5));
            QCOMPARE(parent.pixel(12, 5), parent.pixel(edge - 4, 5));
            widget.setHovered(true, true);
            const auto hovered = render(widget);
            QCOMPARE(hovered.pixel(edge - 4, 5), normal.pixel(edge - 4, 5));
            QCOMPARE(hovered.pixel(edge - 1, 5), normal.pixel(edge - 1, 5));
            QVERIFY(hovered.pixel(12, 5) != normal.pixel(12, 5));
            widget.setHovered(false, true);
            QCOMPARE(render(widget), normal);
            const auto saved = selectionColors();
            const auto reset = qScopeGuard([saved] { selectionColors() = saved; });
            selectionColors().messageHover = QColor("#123456");
            selectionColors().message = QColor("#abcdef");
            widget.setWholeMessageSelected(true);
            widget.setHovered(true, true);
            QCOMPARE(render(widget).pixel(edge - 1, 5), normal.pixel(edge - 1, 5));
            QCOMPARE(render(widget).pixelColor(edge + 1, 5), selectionColors().message);
            selectionColors().message.setAlpha(128);
            const auto translucent = render(widget);
            widget.setHovered(false, true);
            QCOMPARE(render(widget), translucent);
            selectionColors().message.setAlpha(0);
            QCOMPARE(render(widget), normal);
            widget.setWholeMessageSelected(false);
        }
        auto& appearance = ThreadAppearance::instance();
        auto colors = appearance.colors();
        const auto restoreColors = qScopeGuard([&appearance, colors] { appearance.apply(colors); });
        const QColor accent("#987654");
        colors.randomHues = false;
        colors.accents.fill(accent);
        for (int opacity : {0, 1}) {
            colors.opacity = opacity;
            appearance.apply(colors);
            QCOMPARE(open->palette().color(QPalette::ButtonText), accent);
            const auto row = render(widget);
            QCOMPARE(row.pixelColor(edge - 1, 5), accent);
            const auto parent = render(starter);
            QCOMPARE(parent.pixelColor(edge - 3, 5), accent);
            QCOMPARE(parent.pixelColor(edge - 1, 5), accent);
            QCOMPARE(parent.pixel(edge, 5), parent.pixel(edge - 4, 5));
            QCOMPARE(row.pixelColor(12, 5), opacity ? accent : row.pixelColor(edge - 4, 5));
            const auto entry = [&] {
                auto palette = AppearancePalette::builtinForScheme("light");
                palette.threads = colors;
                return palette.toEntry("Scheme A", false);
            }();
            AppearanceCatalog catalog;
            QVERIFY(catalog.setEntry("custom-test", entry));
            const auto restored = AppearancePalette::fromEntry(
                AppearanceCatalog::fromJson(catalog.toJson()).entry("custom-test"));
            QVERIFY(!restored.threads.randomHues);
            QCOMPARE(restored.threads.opacity, colors.opacity);
            QVERIFY(restored.threads.accents == colors.accents);
        }
        auto* second = channel->addPost({{"id", "reply-b"}, {"channel_id", channel->id},
            {"user_id", "user-a"}, {"root_id", root->id}, {"message", "Reply B"}, {"create_at", 3}});
        QVERIFY(second);
        root->reply_count = 0; // Partial starter snapshot with a known reply.
        QCOMPARE(render(starter).pixelColor(edge - 1, 5), accent);
        channel->deletePost(second->id);
        QCOMPARE(render(starter).pixelColor(edge - 1, 5), accent);
        channel->deletePost(reply->id);
        const auto plain = render(starter);
        QCOMPARE(plain.pixel(edge - 1, 5), plain.pixel(edge - 4, 5));
    }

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
        auto* team = storage.addTeam({{"id", "team-a"}, {"name", "team-a"}, {"display_name", "Team A"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {{"id", "channel-a"}, {"type", "O"},
                                                       {"team_id", "team-a"}, {"name", "channel-a"}});
        QVERIFY(channel);
        auto* root = channel->addPost({
            {"id", "root-a"}, {"channel_id", channel->id}, {"user_id", "user-a"},
            {"message", "Example message"}, {"create_at", 1}, {"reply_count", 2},
            {"participants", QJsonArray{"user-a", "user-b"}}});
        QVERIFY(root);
        root->addReaction(QStringLiteral("user-a"), QStringLiteral("eyes"));
        root->addReaction(QStringLiteral("user-b"), QStringLiteral("eyes"));

        auto* showFollow = MLOptions::instance()->optionObject(SHOW_THREAD_FOLLOW_ICON, true);
        const auto oldFollow = showFollow->value();
        const auto restoreFollow = qScopeGuard([&] { showFollow->setValue(oldFollow); });
        showFollow->setValue(false);
        ChatArea area(&account, *channel, QString(), false);
        PostWidget widget(account, *root, nullptr, &area);
        auto* summary = widget.findChild<ThreadSummaryWidget*>();
        QVERIFY(summary);
        auto* chip = summary->openThreadControl();
        auto* row = static_cast<QWidget*>(summary)->layout();
        QVERIFY(chip && row);
        QCOMPARE(row->count(), 3);
        QCOMPARE(row->itemAt(2)->widget(), chip);
        QVERIFY(!summary->findChild<QPushButton*>("threadSummaryFollowButton"));
        showFollow->setValue(true);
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

        const auto fillAlpha = [](QWidget* control, bool hovered) {
            QImage image(control->size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QStyleOption style;
            style.initFrom(control);
            style.state.setFlag(QStyle::State_MouseOver, hovered);
            QPainter painter(&image);
            control->style()->drawPrimitive(QStyle::PE_Widget, &style, &painter, control);
            painter.end();
            return image.pixelColor(image.rect().center()).alpha();
        };
        QCOMPARE(fillAlpha(chip, false), 0);
        QVERIFY(chip->styleSheet().contains("border: none"));
        QVERIFY(fillAlpha(chip, true) > 0);
        QVERIFY(fillAlpha(reactionChip, false) > 0);

        // Live participant updates must preserve the chosen order.
        summary->refresh();
        QCOMPARE(row->count(), 3);
        QCOMPARE(row->itemAt(0)->widget(), chip);
        const auto originalFont = summary->font();
        for (int points : {8, 19, 0}) {
            auto font = originalFont;
            if (points) font.setPointSize(points);
            summary->setFont(font);
            QApplication::processEvents(QEventLoop::AllEvents, 100);
            const auto icon = threadIcon->pixmap(Qt::ReturnByValue);
            QVERIFY(!icon.isNull());
            QVERIFY(chip->isVisible());
            QCOMPARE(row->count(), 3);
        }
        auto* showTime = MLOptions::instance()->optionObject(SHOW_LAST_REPLY_TIME, false);
        auto* relative = MLOptions::instance()->optionObject(THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
        const auto oldShow = showTime->value();
        const auto oldRelative = relative->value();
        const auto restoreTime = qScopeGuard([&] {
            showTime->setValue(oldShow);
            relative->setValue(oldRelative);
        });
        showTime->setValue(true);
        QVERIFY(!summary->findChild<QLabel*>("threadLastReplyTime"));
        relative->setValue(false);
        root->last_reply_at = QDateTime::currentMSecsSinceEpoch() - 120000;
        emit channel->onThreadSummaryChanged(*root);
        auto* time = summary->findChild<QLabel*>("threadLastReplyTime");
        QVERIFY(time && time->isVisible());
        QCOMPARE(time->text(), PostTimestampPresentation::absoluteTime(root->last_reply_at));
        const auto tooltip = PostTimestampPresentation::fullTimestamp(root->last_reply_at);
        QCOMPARE(time->toolTip(), tooltip);
        relative->setValue(true);
        QApplication::processEvents();
        QCOMPARE(time->text(), PostTimestampPresentation::threadRelativeTime(
            root->last_reply_at, QDateTime::currentMSecsSinceEpoch(), QLocale::system()));
        auto* count = chip->findChild<QLabel*>("threadSummaryCount");
        QVERIFY(count);
        QCOMPARE(time->toolTip(), tooltip);
        auto* dot = qobject_cast<QLabel*>(row->itemAt(1)->widget());
        QVERIFY(dot && dot->isVisible());
        QCOMPARE(dot->text(), QStringLiteral("·"));
        QCOMPARE(time->parentWidget(), summary);
        QVERIFY(chip->geometry().right() < dot->x());
        QVERIFY(dot->geometry().right() < time->x());
        auto* shortcut = MLOptions::instance()->optionObject(ThreadNavigation::middleClickKey, true);
        const auto savedShortcut = shortcut->value();
        const auto restoreShortcut = qScopeGuard([&] { shortcut->setValue(savedShortcut); });
        shortcut->setValue(true);
        QSignalSpy middle(&account.navigation(), &AppNavigationService::tabRequested);
        QSignalSpy left(summary, &ThreadSummaryWidget::clicked);
        for (auto* label : {dot, time}) {
            QTest::mouseClick(label, Qt::LeftButton);
            QTest::mouseClick(label, Qt::MiddleButton);
        }
        QCOMPARE(left.size(), 0);
        QCOMPARE(middle.size(), 0);
        QSignalSpy opened(&area, &ChatArea::threadToggleRequested);
        auto& service = ThreadFollowService::instance(backend);
        service.applyServerFollowingState("team-a", root->id, true);
        auto* floating = widget.findChild<QPushButton*>("postThreadFollowButton");
        QVERIFY(floating);
        QCOMPARE(floating->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bell-filled"));
        auto* indicator = widget.findChild<QLabel*>("postFollowIndicator");
        QVERIFY(indicator && indicator->isVisible());
        QVERIFY(indicator->testAttribute(Qt::WA_TransparentForMouseEvents));
        QVERIFY(!indicator->pixmap(Qt::ReturnByValue).isNull());
        const auto summarySize = summary->sizeHint();
        showFollow->setValue(false);
        QVERIFY(indicator->isHidden());
        QCOMPARE(summary->sizeHint(), summarySize);
        showFollow->setValue(true);
        QVERIFY(indicator->isVisible());
        const auto checkSummary = [=](bool bold, bool checkPixels = false) {
            const int extent = ReactionChipStyle::iconExtent(summary->font());
            const auto color = summary->palette().color(bold ? QPalette::Text : QPalette::PlaceholderText);
            const auto expected = IconUtils::tintedSymbolicPixmap(QStringLiteral(":/icons/message-balloon"),
                color, QSize(extent, extent), threadIcon->devicePixelRatioF());
            QCOMPARE(threadIcon->pixmap(Qt::ReturnByValue).toImage(), expected.toImage());
            QCOMPARE(count->font().bold(), bold);
            QVERIFY(!time->font().bold());
            QCOMPARE(time->palette().color(QPalette::WindowText), summary->palette().color(QPalette::PlaceholderText));
            QCOMPARE(count->palette().color(count->foregroundRole()), color);
            if (!checkPixels) return;
            QImage glyph(count->size(), QImage::Format_ARGB32_Premultiplied);
            glyph.fill(Qt::transparent);
            count->render(&glyph, QPoint(), QRegion(), QWidget::DrawChildren);
            QColor strongest(Qt::transparent);
            for (int y = 0; y < glyph.height(); ++y) {
                for (int x = 0; x < glyph.width(); ++x) {
                    const auto pixel = glyph.pixelColor(x, y);
                    if (pixel.alpha() > strongest.alpha()) strongest = pixel;
                }
            }
            QVERIFY(strongest.alpha() > 0);
            QVERIFY(qAbs(strongest.red() - color.red()) <= 3);
            QVERIFY(qAbs(strongest.green() - color.green()) <= 3);
            QVERIFY(qAbs(strongest.blue() - color.blue()) <= 3);
        };
        const auto mixed = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish"));
        auto local = mixed.chatWidgetPalette();
        widget.setPalette(local);
        QCOMPARE(time->palette().color(QPalette::WindowText), mixed.selection.chatMuted);
        checkSummary(false, true);
        local.setColor(QPalette::PlaceholderText, QColor("#793a57"));
        widget.setPalette(local);
        QCOMPARE(count->palette().color(QPalette::WindowText), QColor("#793a57"));
        checkSummary(false, true);
        // Inject a local snapshot without requiring a server refresh.
        auto& following = account.following();
        FollowingModel::Summary thread;
        thread.channelId = channel->id;
        thread.id = root->id;
        thread.unreadReplies = 1;
        AccountTestSession::seedFollowing(following, thread);
        checkSummary(true, true);
        widget.setPalette(QPalette());
        {
            const auto original = qApp->palette();
            const auto restorePalette = qScopeGuard([&] { qApp->setPalette(original); });
            for (int base : {30, 230}) {
                auto palette = original;
                palette.setColor(QPalette::Window, QColor(base, base, base));
                palette.setColor(QPalette::Text, QColor(255 - base, 255 - base, 255 - base));
                palette.setColor(QPalette::PlaceholderText, QColor(128, 128, 128));
                palette.setColor(QPalette::WindowText, palette.color(QPalette::Text));
                qApp->setPalette(palette);
                QApplication::processEvents();
                checkSummary(true);
                auto* clock = widget.findChild<QLabel*>("time");
                QVERIFY(clock);
                const auto expected = IconUtils::tintedSymbolicPixmap(
                    QStringLiteral(":/icons/bell-filled"), clock->palette().color(QPalette::WindowText),
                    indicator->contentsRect().size(), indicator->devicePixelRatioF());
                QCOMPARE(indicator->pixmap(Qt::ReturnByValue).toImage(), expected.toImage());
            }
        }
        thread.unreadReplies = 0;
        AccountTestSession::seedFollowing(following, thread);
        checkSummary(false);
        thread.unreadMentions = 1;
        AccountTestSession::seedFollowing(following, thread);
        checkSummary(true);
        service.applyServerFollowingState("team-a", root->id, false);
        QCOMPARE(floating->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bell"));
        checkSummary(false);
        QVERIFY(indicator->isHidden());
        QCOMPARE(opened.size(), 0);
        QTest::mouseClick(chip, Qt::LeftButton);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().at(0).toString(), root->id);
        QTest::mouseClick(chip, Qt::MiddleButton);
        QCOMPARE(middle.size(), 1);
        option->setValue(false);
        QCOMPARE(row->count(), 5);
        QCOMPARE(row->itemAt(3)->widget(), dot);
        QCOMPARE(row->itemAt(4)->widget(), time);
        showTime->setValue(false);
        QVERIFY(time->isHidden());
        QVERIFY(dot->isHidden());
        QCOMPARE(row->itemAt(2)->widget(), chip);

        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto previousTheme = theme->value();
        const auto restoreTheme = qScopeGuard([&] { theme->setValue(previousTheme); });
        theme->setValue(QStringLiteral("bubble"));
        for (const auto* name : {"heart", "smile", "fire", "wave", "rocket", "tada", "star"})
            root->addReaction(QStringLiteral("user-a"), QString::fromLatin1(name));

        PostWidget bubble(account, *root, nullptr, &area);
        auto* list = bubble.findChild<PostReactionList*>();
        auto* bubbleThread = bubble.findChild<ThreadSummaryWidget*>();
        QVERIFY(list && bubbleThread);
        bubble.resize(1000, 400);
        bubble.show();
        QApplication::processEvents();
        {
            const auto previousColors = selectionColors();
            const auto restoreSelection = qScopeGuard([previousColors] { selectionColors() = previousColors; });
            selectionColors().messageHover = QColor("#123456");
            selectionColors().message = QColor("#abcdef");
            selectionColors().chatTextSelection = QColor("#80402010");
            selectionColors().chatTextSelectionText = QColor("#ffeedd");
            selectionColors().messageText = QColor("#213141");
            selectionColors().messageHoverText = QColor("#324252");
            selectionColors().messageSelectedText = QColor("#435363");
            QPointer<QTextBrowser> browser = bubble.findChild<QTextBrowser*>("messageRichText");
            QVERIFY(browser);
            auto* document = browser->document();
            auto* body = bubble.findChild<QWidget*>(QStringLiteral("postBody"));
            QVERIFY(body);
            const auto renderSurface = [&] {
                QImage image(bubble.size(), QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                bubble.render(&image, QPoint(), QRegion(), QWidget::DrawWindowBackground);
                return image;
            };
            bubble.setHovered(false, true);
            const auto center = body->mapTo(&bubble, body->rect().center());
            const auto originalFill = renderSurface().pixelColor(center);
            bubble.setHovered(true, true);
            QCOMPARE(browser->palette().color(QPalette::Text), selectionColors().messageHoverText);
            const auto hoverImage = renderSurface();
            QCOMPARE(hoverImage.pixelColor(1, 1), selectionColors().messageHover);
            QCOMPARE(hoverImage.pixelColor(center), originalFill);
            bubble.setWholeMessageSelected(true);
            QCOMPARE(browser->palette().color(QPalette::Text), selectionColors().messageSelectedText);
            const auto selectedImage = renderSurface();
            QCOMPARE(selectedImage.pixelColor(1, 1), selectionColors().message);
            QCOMPARE(selectedImage.pixelColor(center), originalFill);
            bubble.setHovered(false, true);
            bubble.setWholeMessageSelected(false);
            QApplication::processEvents();
            QVERIFY(browser);
            QCOMPARE(browser->document(), document);
            QCOMPARE(browser->palette().color(QPalette::Highlight), selectionColors().chatTextSelection);
            QCOMPARE(browser->palette().color(QPalette::HighlightedText), selectionColors().chatTextSelectionText);
            QCOMPARE(browser->palette().color(QPalette::Text), selectionColors().messageText);
        }
        QTRY_VERIFY(bubbleThread->geometry().right() < list->x());
        // Other post content can finish measuring asynchronously after show.
        // Compare the exact height of the row that owns both controls.
        auto* engagement = list->parentWidget();
        QCOMPARE(engagement, bubbleThread->parentWidget());
        const int inlineHeight = engagement->sizeHint().height();
        const int singleRow = list->sizeHint().height();
        bubble.resize(320, 400);
        QTRY_VERIFY(list->minimumHeight() > singleRow);
        QTRY_VERIFY(list->geometry().bottom() < bubbleThread->y());
        QCOMPARE(list->x(), bubbleThread->x());
        QCOMPARE(static_cast<QWidget*>(bubbleThread)->layout()->itemAt(0)->widget(), bubbleThread->openThreadControl());
        QCOMPARE(list->minimumHeight(), list->layout()->heightForWidth(list->width()));
        QTRY_VERIFY(engagement->sizeHint().height() >= list->minimumHeight() + bubbleThread->height());
        const int narrowHeight = bubble.sizeHint().height();

        bubble.resize(1000, 400);
        QTRY_COMPARE(list->minimumHeight(), singleRow);
        QTRY_VERIFY(bubbleThread->geometry().right() < list->x());
        QTRY_COMPARE(engagement->sizeHint().height(), inlineHeight);
        QTRY_VERIFY(bubble.sizeHint().height() < narrowHeight);
        // The timeline must not reserve one line per chip at zero probe width.
        QVERIFY(narrowHeight - bubble.sizeHint().height() < list->layout()->heightForWidth(0));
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

    void selectionControlIsLazyAndRestoresExistingState()
    {
        SingleAccountTestSession fixture(QStringLiteral("selection-fixture"));
        auto post = std::make_shared<BackendPost>(QJsonObject{
            {"id", "row"}, {"channel_id", "channel"},
            {"create_at", 1}, {"message", "Example"}}, fixture.backend.getStorage());
        PostWidget row(fixture.account, *post, nullptr, nullptr);
        QSignalSpy toggled(&row, &PostWidget::wholeMessageSelectionToggled);
        QVERIFY(!row.findChild<QCheckBox*>());
        row.setWholeMessageSelected(true);
        row.setWholeMessageSelectionMode(true);
        auto* control = row.findChild<QCheckBox*>();
        QVERIFY(control && control->isChecked() && !control->isHidden());
        row.setWholeMessageSelectionMode(false);
        QVERIFY(control->isHidden());
        row.setWholeMessageSelected(false);
        row.setWholeMessageSelectionMode(true);
        QCOMPARE(row.findChild<QCheckBox*>(), control);
        QVERIFY(!control->isChecked());
        QCOMPARE(toggled.size(), 0);
        control->click();
        QCOMPARE(toggled.size(), 1);
    }

    void hoverExcludesDateAndUnreadDividers()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto post = std::make_shared<BackendPost>(QJsonObject{
            {"id", "hover-row"}, {"channel_id", "channel"},
            {"create_at", 1}, {"message", "hello"}}, backend.getStorage());
        HoverTestList list;
        list.resize(450, 350);
        list.show();
        PostWidget row(account, *post, list.viewport(), nullptr);
        row.setGeometry(0, 17, 400, 240);
        row.show();
        const auto check = [&](bool date, bool unread) {
            row.setDayBoundary(date ? QDate(2025, 1, 2) : QDate());
            row.setUnreadBoundary(unread);
            QApplication::processEvents();
            QRect expected = row.geometry();
            if (date || unread) {
                const auto* divider = row.findChild<QWidget*>(
                    unread ? QStringLiteral("postUnreadBoundary") : QStringLiteral("postDayBoundary"));
                QVERIFY(divider && divider->isVisible());
                expected.setTop(row.y() + divider->geometry().bottom() + 1);
            }
            QCOMPARE(list.hoverHighlightRect(&row), expected);
        };
        check(true, false);
        check(true, true);
        check(false, true);
        check(false, false);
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

    void floatingThreadBellFollowsOnlyTheHoveredRoot()
    {
        SingleAccountTestSession fixture(QStringLiteral("floating-thread-bell"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user-a"}, {"username", "user_a"}}));
        auto* team = storage.addTeam({{"id", "team-a"}, {"name", "team-a"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {{"id", "channel-a"}, {"type", "O"},
                                                      {"team_id", "team-a"}, {"name", "channel-a"}});
        QVERIFY(channel);
        auto* first = channel->addPost({{"id", "root-a"}, {"channel_id", channel->id},
                                        {"user_id", "user-a"}, {"create_at", 1}, {"message", "one"}});
        auto* second = channel->addPost({{"id", "root-b"}, {"channel_id", channel->id},
                                         {"user_id", "user-a"}, {"create_at", 2}, {"message", "two"}});
        QVERIFY(first && second);
        auto& service = ThreadFollowService::instance(backend);
        service.applyServerFollowingState("team-a", first->id, true);
        ChatArea area(&account, *channel, QString(), false);
        HoverTestList list;
        list.resize(450, 360);
        list.show();
        auto* one = new PostWidget(account, *first, list.viewport(), &area);
        auto* two = new PostWidget(account, *second, list.viewport(), &area);
        one->show();
        two->show();
        one->setHovered(true, true);
        auto* bell = list.viewport()->findChild<QPushButton*>("postThreadFollowButton");
        QVERIFY(bell);
        const auto icon = [bell] { return bell->property(ThemeIconResourceProperty).toString(); };
        QCOMPARE(icon(), QStringLiteral(":/icons/bell-filled"));
        QVERIFY(!bell->property(ThemeIconSubtextProperty).toBool());
        QCOMPARE(bell->toolTip(), QStringLiteral("Unfollow thread"));
        two->setHovered(true, true);
        QCOMPARE(icon(), QStringLiteral(":/icons/bell"));
        QVERIFY(bell->property(ThemeIconSubtextProperty).toBool());
        service.applyServerFollowingState("team-a", first->id, false);
        service.applyServerFollowingState("team-a", first->id, true);
        QCOMPARE(icon(), QStringLiteral(":/icons/bell"));
        service.applyServerFollowingState("team-a", second->id, true);
        QCOMPARE(icon(), QStringLiteral(":/icons/bell-filled"));
        service.applyServerFollowingState("team-a", second->id, false);
        QCOMPARE(icon(), QStringLiteral(":/icons/bell"));
        QCOMPARE(bell->toolTip(), QStringLiteral("Follow thread"));
        one->setHovered(true, true);
        QCOMPARE(icon(), QStringLiteral(":/icons/bell-filled"));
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
        auto* reaction = bar->findChild<QPushButton*>(QStringLiteral("postReactionButton"));
        QVERIFY(reaction);
        QCOMPARE(reaction->property("matterleastPostOwner").value<QObject*>(),
                 static_cast<QObject*>(one));

        auto* save = bar->findChild<QPushButton*>(QStringLiteral("postSaveButton"));
        QVERIFY(save);
        auto* prefs = ContextMenus::preferences();
        const auto initial = prefs->value();
        const auto restorePrefs = qScopeGuard([&] { prefs->setValue(initial); });
        auto* slot = bar->findChild<QWidget*>(QStringLiteral("reactionQuickBarSlot"));
        QVERIFY(slot);
        QEvent enterReaction(QEvent::Enter);
        for (const auto& order : {QStringList{"reaction", "save", "more"},
                                  QStringList{"save", "reaction", "more"},
                                  QStringList{"save", "more", "reaction"}}) {
            prefs->setValue(QVariantMap{{"hover/order", order}});
            QApplication::processEvents();
            const auto origin = reaction->mapToGlobal(QPoint());
            QCOMPARE(save->mapToGlobal(QPoint()).x() < origin.x(), order.first() == "save");
            QCoreApplication::sendEvent(reaction, &enterReaction);
            QTRY_VERIFY(slot->width() > 0);
            QTest::qWait(140);
            QCOMPARE(reaction->mapToGlobal(QPoint()), origin);
            QCOMPARE(slot->mapToGlobal(QPoint(slot->width(), 0)).x(), origin.x());
            prefs->setValue(QVariantMap{{"hover/reaction/hidden", true}});
            QVERIFY(!reaction->isVisible());
            QCOMPARE(slot->maximumWidth(), 0);
        }
        prefs->setValue(QVariantMap{{"hover/save/hidden", true}, {"hover/more/hidden", true}});
        QVERIFY(save->isHidden());
        QVERIFY(reaction->isVisible());
        prefs->setValue(initial);
        QVERIFY(save->isVisible());
        QVERIFY(reaction->mapToGlobal(QPoint()).x() < save->mapToGlobal(QPoint()).x());
        const auto image = [save] { return save->grab().toImage(); };
        const auto outline = image();
        QCOMPARE(save->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bookmark"));
        QCOMPARE(save->toolTip(), QStringLiteral("Save message"));

        // Exercise the same preference signal as local writes and remote updates.
        emit backend.onFlaggedPostChanged(first.id, true);
        QCOMPARE(save->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bookmark-filled"));
        QVERIFY(image() != outline);
        QCOMPARE(save->toolTip(), QStringLiteral("Remove from saved"));
        QCOMPARE(save->accessibleName(), save->toolTip());
        emit backend.onFlaggedPostChanged(first.id, false);
        QCOMPARE(image(), outline);
        QCOMPARE(save->toolTip(), QStringLiteral("Save message"));
        emit backend.onFlaggedPostChanged(first.id, true);

        QCoreApplication::sendEvent(reaction, &enterReaction);
        QTRY_VERIFY(slot->width() > 0);
        // Simulate a lost Leave on the previous row: physically there is
        // still just one toolbar, and its actions now belong to the new post.
        two->setHovered(true, true);
        QCOMPARE(slot->maximumWidth(), 0);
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

    void attachmentTextFollowsPostState()
    {
        SingleAccountTestSession fixture(QStringLiteral("attachment-ink"));
        const auto saved = selectionColors();
        const auto restore = qScopeGuard([saved] { selectionColors() = saved; });
        auto& roles = selectionColors();
        roles.messageText = QColor("#123456");
        roles.messageHoverText = QColor("#315273");
        roles.messageSelectedText = QColor("#abcdef");
        for (int count : {1, 4}) {
            auto post = std::make_shared<BackendPost>(QJsonObject{
                {"id", "post-a"}, {"channel_id", "channel-a"}, {"create_at", 1},
                {"message", "Message A"}}, fixture.backend.getStorage());
            for (int i = 0; i < count; ++i)
                post->files.emplace_back(QJsonObject{{"id", QStringLiteral("file-%1").arg(i)},
                    {"name", "file.bin"}, {"mime_type", "application/octet-stream"}, {"size", 1024}});
            PostWidget row(fixture.account, *post, nullptr, nullptr);
            auto* label = row.findChild<QLabel*>(count == 1 ? QStringLiteral("metadataLabel")
                                                            : QStringLiteral("compactAttachmentName"));
            QVERIFY(label);
            QCOMPARE(label->palette().color(QPalette::WindowText), roles.messageText);
            row.setHovered(true, true);
            QCOMPARE(label->palette().color(QPalette::WindowText), roles.messageHoverText);
            row.setWholeMessageSelected(true);
            QCOMPARE(label->palette().color(QPalette::WindowText), roles.messageSelectedText);
        }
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
        first.setColor(QPalette::PlaceholderText, QColor(180, 190, 200));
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
        QVERIFY(follow->property(ThemeIconSubtextProperty).toBool());
        QVERIFY(bellHasColor(first.color(QPalette::PlaceholderText)));
        auto* reply = toolbar->findChild<QPushButton*>(QStringLiteral("postReplyButton"));
        QVERIFY(reply);
        QVERIFY(reply->isHidden()); // No composer in this standalone fixture.
        auto* save = toolbar->findChild<QPushButton*>(QStringLiteral("postSaveButton"));
        QVERIFY(save);
        emit backend.onFlaggedPostChanged(post.id, true);
        const auto checkSavedIcon = [save] {
            QCOMPARE(save->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bookmark-filled"));
            QCOMPARE(save->toolTip(), QStringLiteral("Remove from saved"));
        };
        checkSavedIcon();
        const auto glyph = [](QPushButton* button) {
            QImage image(button->size(), QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            button->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
            return image;
        };
        QList<QImage> whiteIcons;
        for (auto* button : buttons) {
            const QImage icon = glyph(button);
            QVERIFY(!icon.isNull());
            whiteIcons.append(icon);
        }

        QPalette second = restore.original;
        second.setColor(QPalette::WindowText, Qt::black);
        second.setColor(QPalette::ButtonText, Qt::black);
        second.setColor(QPalette::PlaceholderText, QColor(70, 80, 90));
        second.setColor(QPalette::Base, QColor(250, 250, 250));
        second.setColor(QPalette::Highlight, QColor(30, 110, 210));
        qApp->setPalette(second);
        QApplication::processEvents();
        checkSavedIcon();
        QVERIFY(bellHasColor(second.color(QPalette::PlaceholderText)));

        QCOMPARE(list.viewport()->findChild<QFrame*>(
            QStringLiteral("postHoverActions"), Qt::FindDirectChildrenOnly), toolbar);
        QCOMPARE(list.hoverHighlightOverlayColor(), QColor(30, 110, 210, 40));
        QCOMPARE(toolbar->palette().color(QPalette::Window), second.color(QPalette::Base));
        QCOMPARE(toolbar->palette().color(QPalette::Button), second.color(QPalette::Base));
        for (int i = 0; i < buttons.size(); ++i) {
            const QImage icon = glyph(buttons.at(i));
            QVERIFY(!icon.isNull());
            QVERIFY2(icon != whiteIcons.at(i),
                     "The shared toolbar retained an icon tinted for the previous palette");
        }

        qApp->setPalette(first);
        QApplication::processEvents();
        QVERIFY(bellHasColor(first.color(QPalette::PlaceholderText)));
        QCOMPARE(toolbar->palette().color(QPalette::Window), first.color(QPalette::Base));
        for (int i = 0; i < buttons.size(); ++i) {
            QCOMPARE(glyph(buttons.at(i)),
                     whiteIcons.at(i));
        }

        const auto originalColors = selectionColors();
        const auto reset = qScopeGuard([originalColors] { selectionColors() = originalColors; });
        auto& roles = selectionColors();
        roles.menuBackground = QColor("#172738");
        roles.menuNormalText = QColor("#d1e2f3");
        roles.menuHoverText = QColor("#78c6ab");
        roles.menuText = QColor("#fcd312");
        roles.menu = QColor("#703824");
        roles.hover = QColor("#213146");
        roles.buttonNormalText = roles.buttonHoverText = roles.buttonText = QColor("#123abc");
        list.updatePostHoverActionsPalette(*row);
        QCOMPARE(toolbar->palette().color(QPalette::Window), roles.menuBackground);
        follow->setAttribute(Qt::WA_UnderMouse, false);
        QVERIFY(bellHasColor(roles.menuNormalText));
        follow->setAttribute(Qt::WA_UnderMouse);
        QVERIFY(bellHasColor(roles.menuHoverText));
        follow->setDown(true);
        QVERIFY(bellHasColor(roles.menuText));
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

    void reactionsWrapAtChipBoundaryAndShrinkBack()
    {
        Storage storage;
        EmojiRegistry registry;
        PostReactionList list(storage, registry);
        for (int i = 0; i < 3; ++i)
            list.addReaction(QString::number(i), QString::fromUtf8("👍"),
                             BackendPostReaction {QStringLiteral("User A")});
        list.show();
        QApplication::processEvents();
        const auto chips = list.findChildren<PostReaction*>();
        QCOMPARE(chips.size(), 3);
        const QSize row = list.sizeHint();
        list.resize(row);
        QTRY_COMPARE(chips.last()->y(), chips.first()->y());
        const auto chipSize = chips.last()->size();

        list.resize(row.width() - 1, row.height());
        QTRY_VERIFY(chips.last()->y() > chips.first()->geometry().bottom());
        QCOMPARE(chips[1]->y(), chips.first()->y());
        QCOMPARE(chips.last()->x(), chips.first()->x());
        QCOMPARE(chips.last()->size(), chipSize);
        QVERIFY(list.rect().contains(chips.last()->geometry()));
        QSignalSpy spy(&list, &PostReactionList::reactionClicked);
        QTest::mouseClick(chips.last(), Qt::LeftButton);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.first().first().toString(), QStringLiteral("2"));

        list.resize(row.width(), list.height());
        QTRY_COMPARE(list.minimumHeight(), row.height());
        QCOMPARE(chips.last()->y(), chips.first()->y());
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
