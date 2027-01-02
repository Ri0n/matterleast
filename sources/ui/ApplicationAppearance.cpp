// SPDX-License-Identifier: MIT
#include "ui/FocusColor.h"
#include "ApplicationAppearance.h"
#include "DocumentTabBar.h"
#include "graphics/AppearancePalette.h"
#include "options/AppearanceScheme.h"
#include "Settings.h"
#include "options/MLOptions.h"

#include <QApplication>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QMenu>
#include <QMouseEvent>
#include <optional>
#include <QPainter>
#include <QProxyStyle>
#include <QPointer>
#include <QStyleOptionTab>
#include <QStyleOptionTabBarBase>
#include <QStyleOptionTabWidgetFrame>
#include <QTextLayout>
#include <QtMath>
#include <QStyle>
#include <QStyleHints>
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
#include <QStyleFactory>
#endif
#include <QStyleOptionMenuItem>
#include <QTimer>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QToolButton>

namespace Mattermost {
namespace {
constexpr char ServerModeProperty[] = "_matterleast_serverColorMode";
constexpr char EffectiveSchemeProperty[] = "_matterleast_effectiveColorScheme";

// QMenu uses this metric both for the icon column and when painting actions.
// Keep the platform's other metrics and drawing, including selection feedback.
class MenuIconStyle final : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        // QMenu uses State_Selected for both keyboard and pointer navigation.
        const auto type = event->type();
        if (type == QEvent::MouseMove || type == QEvent::KeyPress || type == QEvent::MouseButtonPress
            || type == QEvent::Leave || type == QEvent::Hide) {
            if (auto* menu = qobject_cast<QMenu*>(watched)) {
                const bool hover = type == QEvent::MouseMove
                    && static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton;
                if (hover != (hoveredMenu_ == menu)) {
                    hoveredMenu_ = hover ? menu : nullptr;
                    if (selectionColors().menu.isValid()) menu->update();
                }
            }
        }
        return QProxyStyle::eventFilter(watched, event);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                       const QWidget* widget) const override
    {
        const auto& colors = selectionColors();
        if (element == PE_PanelMenu && colors.menuBackground.isValid()) {
            painter->fillRect(option->rect, colors.menuBackground);
            painter->save();
            painter->setPen(colors.menuSeparator());
            painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
            painter->restore();
            return;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }

    void drawControl(ControlElement element, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override
    {
        if (element == CE_MenuEmptyArea && selectionColors().menuBackground.isValid()) {
            painter->fillRect(option->rect, selectionColors().menuBackground);
            return;
        }
        const auto* item = element == CE_MenuItem ? qstyleoption_cast<const QStyleOptionMenuItem*>(option) : nullptr;
        const auto& menuColors = selectionColors();
        if (item && menuColors.menuBackground.isValid()
            && item->menuItemType == QStyleOptionMenuItem::Separator) {
            painter->fillRect(item->rect, menuColors.menuBackground);
            if (item->text.isEmpty() && item->icon.isNull()) {
                const int inset = item->fontMetrics.height() / 2;
                painter->fillRect(item->rect.left() + inset, item->rect.center().y(),
                                  qMax(1, item->rect.width() - inset * 2), 1, menuColors.menuSeparator());
            } else {
                auto section = *item;
                section.palette.setColor(QPalette::Window, menuColors.menuBackground);
                section.palette.setColor(QPalette::Button, menuColors.menuBackground);
                section.palette.setColor(QPalette::Mid, menuColors.menuSeparator());
                section.palette.setColor(QPalette::WindowText, menuColors.menuNormalText);
                section.palette.setColor(QPalette::ButtonText, menuColors.menuNormalText);
                section.palette.setColor(QPalette::Text, menuColors.menuNormalText);
                QProxyStyle::drawControl(element, &section, painter, widget);
            }
            return;
        }
        std::optional<QStyleOptionMenuItem> themed;
        bool keyboardFocus = false;
        const auto focus = qScopeGuard([&] {
            if (keyboardFocus)
                paintMenuFocus(*painter, themed->rect, themed->palette.window().color(), themed->palette.text().color());
        });
        if (item && ((item->state & State_Enabled) || menuColors.menuBackground.isValid()) && item->menuItemType != QStyleOptionMenuItem::Separator
            && (menuColors.menuBackground.isValid() || item->checked || (item->state & State_Selected))
            && menuColors.menu.isValid()) {
            themed.emplace(*item);
            const bool enabled = item->state & State_Enabled;
            const bool pointer = enabled && widget && hoveredMenu_ == widget;
            keyboardFocus = enabled && !pointer && (item->state & State_Selected) && !(item->state & State_Sunken);
            const bool hover = pointer && (item->state & State_Selected) && !(item->state & State_Sunken);
            const auto& roles = menuColors;
            const bool selected = enabled && !hover && (item->checked || (item->state & State_Selected));
            const auto base = roles.menuBackground.isValid() ? roles.menuBackground : item->palette.color(QPalette::Window);
            const auto fill = roles.menuFill(selected, hover, base);
            painter->fillRect(item->rect, fill);
            themed->palette.setColor(QPalette::Button, fill);
            themed->palette.setColor(QPalette::Window, fill);
            auto ink = roles.menuInk(selected, hover);
            if (!enabled) ink.setAlphaF(0.45f);
            if (roles.menuMuted.isValid())
                themed->palette.setColor(QPalette::PlaceholderText, (selected || hover) ? ink : roles.menuMuted);
            if (ink.isValid()) {
                for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText})
                    themed->palette.setColor(role, ink);
                // The native style draws this as a normal row. Supply the selected
                // symbolic pixmap explicitly, leaving full-color artwork untouched.
                const auto iconMode = hover ? QIcon::Active : QIcon::Selected;
                if ((selected || hover) && item->icon.name() == QLatin1String(SymbolicMenuIconName)) {
                    const int size = pixelMetric(PM_SmallIconSize, item, widget);
                    const auto dpr = painter->device()->devicePixelRatioF();
                    const int pixels = qRound(size * dpr);
                    auto glyph = item->icon.pixmap(pixels, pixels, iconMode);
                    glyph.setDevicePixelRatio(dpr);
                    themed->icon = QIcon(glyph);
                }
            }
            // Keep the native checkmarks and shortcut layout.
            themed->state &= ~State_Selected;
            item = &*themed;
            option = item;
        }
        if (item && widget && widget->property("_matterleast_alignShortcuts").toBool()) {
            const auto tab = item->text.indexOf('\t');
            if (tab >= 0) {
                // Let the style size the full shortcut column and paint the native row.
                QStyleOptionMenuItem row(*item);
                row.text.truncate(tab);
                QProxyStyle::drawControl(element, &row, painter, widget);

                const QString shortcut = item->text.mid(tab + 1);
                QTextLayout layout(shortcut, item->font, painter->device());
                const int divider = int(shortcut.indexOf(QStringLiteral(" │ ")));
                if (divider >= 0) {
                    QTextCharFormat muted;
                    muted.setForeground(item->palette.brush(QPalette::PlaceholderText));
                    layout.setFormats({{divider + 1, 1, muted}});
                }
                layout.beginLayout();
                const auto line = layout.createLine();
                layout.endLayout();
                if (!line.isValid()) return;
                const int margin = pixelMetric(PM_MenuHMargin, item, widget) + item->fontMetrics.height() / 2;
                const auto bounds = item->rect.adjusted(margin, 0, -margin, 0);
                const auto rect = alignedRect(item->direction, Qt::AlignRight | Qt::AlignVCenter,
                    QSize(qCeil(line.naturalTextWidth()), qCeil(line.height())), bounds);
                painter->save();
                painter->setPen(item->palette.color(themed && menuColors.menuMuted.isValid()
                    ? QPalette::PlaceholderText
                    : (item->state & State_Selected ? QPalette::HighlightedText : QPalette::Text)));
                layout.draw(painter, rect.topLeft());
                painter->restore();
                return;
            }
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption* option,
                    const QWidget* widget) const override
    {
        const int native = QProxyStyle::pixelMetric(metric, option, widget);
        if (metric == PM_SmallIconSize && widget)
            return qMax(native, widget->fontMetrics().height() - 4);
        return native;
    }

private:
    QPointer<QMenu> hoveredMenu_;
};

// QTabBar and QCommonStyle reserve four pixels beside a non-empty side
// item. Use the smallest leading slot in the label layout only, so the
// style doesn't add another button's margins to the tab size hint.
constexpr int TitleInset = 1 + 4;

void prepareDocumentTab(QStyleOptionTab& tab, bool navigation, const QWidget* bar)
{
    if (navigation && !tab.rightButtonSize.isEmpty() && tab.leftButtonSize.isEmpty()) {
        tab.leftButtonSize = QSize(1, 1);
        // QTabBar has already elided the title. Give the inset back if
        // the style needs that space to fit the remaining text.
        const auto label = bar->style()->subElementRect(QStyle::SE_TabBarTabText, &tab, bar);
        if (label.width() < tab.fontMetrics.size(Qt::TextShowMnemonic, tab.text).width())
            tab.leftButtonSize = QSize();
    }
    // QTabBar sets HasFrame for any QTabWidget parent. Document mode
    // has no pane frame. Fusion otherwise joins the tab to a lightened
    // Button brush instead of the toolbar's Window, even in Native.
    if (tab.documentMode)
        tab.features.setFlag(QStyleOptionTab::HasFrame, false);
    if (documentHeaderRole() == QPalette::Window)
        return;
    const bool selected = tab.state.testFlag(QStyle::State_Selected);
    const auto background = tab.palette.brush(selected ? QPalette::ToolTipBase : QPalette::Base);
    tab.palette.setBrush(QPalette::Window, background);
    if ((selected || navigation) && tab.state.testFlag(QStyle::State_Enabled)) {
        const auto text = tab.palette.brush(selected ? QPalette::ToolTipText : QPalette::PlaceholderText);
        tab.palette.setBrush(QPalette::WindowText, text);
        tab.palette.setBrush(QPalette::ButtonText, text);
    }
}

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
// QTabBar::initStyleOption is non-virtual on Qt 5.
constexpr char NavigationTabs[] = "_matterleast_navigationTabs";
class DocumentTabStyle final : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;

    void drawControl(ControlElement element, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override
    {
        const auto* tab = element == CE_TabBarTab ? qstyleoption_cast<const QStyleOptionTab*>(option) : nullptr;
        if (tab && widget) {
            QStyleOptionTab tinted(*tab);
            prepareDocumentTab(tinted, widget->property(NavigationTabs).toBool(), widget);
            QProxyStyle::drawControl(element, &tinted, painter, widget);
            return;
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }
};
QPointer<DocumentTabStyle> documentTabs;
#endif

class ApplicationAppearance final : public QObject
{
    Q_OBJECT
signals:
    void applied();

public:
    explicit ApplicationAppearance(QApplication& app)
        : QObject(&app), app_(app),
          systemDark_(app.palette().color(QPalette::Window).lightness() < 128)
    {
        AppearanceScheme::migrateDesktopMode();
        auto* options = MLOptions::instance();
        for (const auto* key : {APPEARANCE_DESKTOP_MODE, APPEARANCE_SYSTEM_LIGHT_SCHEME,
                                APPEARANCE_SYSTEM_DARK_SCHEME}) {
            auto* option = options->optionObject<QString>(
                key, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
            connect(option, &MLOptionObject::changed, this, [this] { scheduleApply(); });
        }
        auto* custom = options->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        connect(custom, &MLOptionObject::changed, this, [this] { scheduleApply(); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        // The signal precedes Qt's native palette update. Apply after it.
        connect(app.styleHints(), &QStyleHints::colorSchemeChanged, this,
                [this](Qt::ColorScheme) { scheduleApply(); });
#endif
        app.installEventFilter(this);
        apply();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        // Native document tabs (notably macOS) use State_Active even when
        // the palette groups are identical and QWidget skips its update.
        if (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate) {
            if (auto* bar = qobject_cast<QTabBar*>(watched); bar && bar->documentMode())
                bar->update();
        }
        if (event->type() == QEvent::Polish) {
            // Explicitly painted controls may change without a Qt palette event.
            if (auto* view = qobject_cast<QAbstractItemView*>(watched))
                connect(this, &ApplicationAppearance::applied, view->viewport(),
                        qOverload<>(&QWidget::update), Qt::UniqueConnection);
            if (auto* button = qobject_cast<QAbstractButton*>(watched))
                connect(this, &ApplicationAppearance::applied, button, qOverload<>(&QWidget::update), Qt::UniqueConnection);
            auto* menu = qobject_cast<QMenu*>(watched);
            if (menu)
                connect(this, &ApplicationAppearance::applied, menu, qOverload<>(&QWidget::update), Qt::UniqueConnection);
            if (menu && !menu->testAttribute(Qt::WA_SetStyle)) {
                // QProxyStyle takes ownership of its base. Never pass app_.style() itself.
                if (!menuStyle_) {
                    menuStyle_ = new MenuIconStyle(app_.style()->objectName());
                    menuStyle_->setParent(this);
                }
                menu->setStyle(menuStyle_);
                menu->installEventFilter(menuStyle_);
            }
        }
        if (watched == &app_ && event->type() == QEvent::DynamicPropertyChange
            && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == ServerModeProperty
            && MLOptions::instance()->value<QString>(APPEARANCE_DESKTOP_MODE) == QLatin1String("server"))
            scheduleApply();
        if (!applying_) {
            if (watched == &app_ && event->type() == QEvent::ApplicationPaletteChange) {
                // Only an unmodified palette is evidence of the system mode.
                if (!overridden_)
                    systemDark_ = app_.palette().color(QPalette::Window).lightness() < 128;
                scheduleApply();
            } else if (event->type() == QEvent::ThemeChange) {
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
                // Legacy Qt has no independent color-scheme signal. Use the
                // style's native palette when a platform reports ThemeChange.
                if (app_.style())
                    systemDark_ = app_.style()->standardPalette().color(QPalette::Window).lightness() < 128;
#endif
                scheduleApply();
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void scheduleApply()
    {
        if (pending_)
            return;
        pending_ = true;
        QTimer::singleShot(0, this, [this] {
            pending_ = false;
            apply();
        });
    }

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    void syncNativeStyle(bool useFusion)
    {
        const bool usingFallback = !savedNativeStyle_.isEmpty();
        if (useFusion == usingFallback)
            return;
        const auto current = app_.style()->objectName();
        if (useFusion) {
#ifdef Q_OS_WIN
            if (current != QLatin1String("windows11") && current != QLatin1String("windowsvista")
                && current != QLatin1String("windows"))
                return;
#else
            if (current != QLatin1String("macos") && current != QLatin1String("macintosh"))
                return;
#endif
        }
        const auto target = useFusion ? QStringLiteral("Fusion") : savedNativeStyle_;
        if (!QApplication::setStyle(target))
            return;
        savedNativeStyle_ = useFusion ? current : QString();
        if (menuStyle_)
            menuStyle_->setBaseStyle(QStyleFactory::create(target));
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        if (documentTabs)
            documentTabs->setBaseStyle(QStyleFactory::create(target));
#endif
    }

    QString savedNativeStyle_;
#endif

    void apply()
    {
        if (applying_)
            return;
        const QScopedValueRollback<bool> guard(applying_, true);
        auto* options = MLOptions::instance();
        const auto read = [options](const char* key) {
            return options->value<QString>(key, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
        };
        QString requested = read(APPEARANCE_DESKTOP_MODE);
        if (requested == QLatin1String("server"))
            requested = app_.property(ServerModeProperty).toString();
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        // Observe the OS hint; never force it to the application's own mode.
        const auto systemScheme = app_.styleHints()->colorScheme();
        if (systemScheme != Qt::ColorScheme::Unknown)
            systemDark_ = systemScheme == Qt::ColorScheme::Dark;
#endif
        const auto effective = AppearanceScheme::desktopEffectiveScheme(requested,
            read(APPEARANCE_SYSTEM_LIGHT_SCHEME), read(APPEARANCE_SYSTEM_DARK_SCHEME), systemDark_);
        const bool custom = AppearanceScheme::isManualScheme(effective);
        // Publish before palette events: bubbles and wallpaper must resolve
        // the same scheme as the chrome, without rewriting persisted options.
        app_.setProperty(EffectiveSchemeProperty, effective);
#ifdef Q_OS_WIN
        // Native combo boxes, tabs and menus can mix system brushes with the
        // app palette even when both schemes have the same light/dark mode.
        syncNativeStyle(custom);
#elif defined(Q_OS_MACOS)
        syncNativeStyle(custom && AppearanceScheme::isDarkScheme(effective) != systemDark_);
#endif
        QColor unread;
        if (custom) {
            const auto appearance = AppearancePalette::forScheme(effective);
            unread = appearance.unreadChannel;
            selectionColors() = appearance.advancedSelection ? appearance.selection : SelectionColors{};
            ThreadAppearance::instance().apply(appearance.threads);
            const auto palette = appearance.widgetPalette();
            overridden_ = true;
            if (app_.palette() != palette.resolve(app_.palette()))
                QApplication::setPalette(palette);
        } else if (overridden_) {
            ThreadAppearance::instance().apply({});
            selectionColors() = {};
            overridden_ = false;
            QApplication::setPalette(QPalette());
        }
        if (app_.property(UnreadChannelProperty).value<QColor>() != unread)
            app_.setProperty(UnreadChannelProperty, unread);
        // Sidebar-only changes have no representation in the application
        // palette. Notify observers after resolving OS and server modes too.
        emit applied();
    }

    QApplication& app_;
    MenuIconStyle* menuStyle_ = nullptr;
    bool systemDark_ = false;
    bool overridden_ = false;
    bool applying_ = false;
    bool pending_ = false;
};
} // namespace

ThreadAppearance& ThreadAppearance::instance()
{
    static ThreadAppearance appearance;
    return appearance;
}

void ThreadAppearance::apply(const AppearancePalette::ThreadColors& colors)
{
    if (colors_.randomHues == colors.randomHues && colors_.accents == colors.accents
        && colors_.opacity == colors.opacity) return;
    colors_ = colors;
    emit changed();
}

QString serverAppearanceMode(const QJsonArray& preferences)
{
    for (const auto& item : preferences) {
        const auto preference = item.toObject();
        if (preference.value("category").toString() != QLatin1String("theme")
            || !preference.value("name").toString().isEmpty())
            continue;
        const auto theme = QJsonDocument::fromJson(preference.value("value").toString().toUtf8()).object();
        const QColor background(theme.value("centerChannelBg").toString());
        if (background.isValid())
            return qGray(background.rgb()) < 128 ? QStringLiteral("dark") : QStringLiteral("light");
    }
    return QStringLiteral("default");
}

void updateServerAppearance(const QJsonArray& preferences)
{
    if (qApp) qApp->setProperty(ServerModeProperty, serverAppearanceMode(preferences));
}

QObject* initializeApplicationAppearance(QApplication& app)
{
    return new ApplicationAppearance(app);
}

void followApplicationAppearance(QObject* context, std::function<void()> refresh)
{
    if (auto* owner = qApp->findChild<ApplicationAppearance*>(QString(), Qt::FindDirectChildrenOnly))
        QObject::connect(owner, &ApplicationAppearance::applied, context, refresh);
    refresh();
}

void followMenuAppearance(QWidget* popup)
{
    followApplicationAppearance(popup, [popup] {
        const auto& colors = selectionColors();
        QPalette palette;
        if (colors.menuBackground.isValid()) {
            for (auto role : {QPalette::Window, QPalette::Base, QPalette::Button, QPalette::AlternateBase})
                palette.setColor(role, colors.menuBackground);
            for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
                palette.setColor(role, colors.menuNormalText);
                palette.setColor(QPalette::Disabled, role, colors.menuMuted);
            }
            palette.setColor(QPalette::Mid, colors.menuSeparator());
            palette.setColor(QPalette::PlaceholderText, colors.menuMuted);
            palette.setColor(QPalette::Highlight, colors.menu);
            palette.setColor(QPalette::HighlightedText, colors.menuText);
        }
        popup->setPalette(palette);
    });
}

QColor desktopChatBackground(const QString& scheme, const AppearancePalette& colors)
{
    return AppearanceScheme::desktopChatUsesBase(scheme, AppearanceCatalog::current())
        ? QColor() : colors.chat.background;
}

QPalette::ColorRole documentHeaderRole()
{
    // AppearancePalette maps Header to ToolTipBase. Native tooltip brushes
    // are independent of the window chrome.
    const auto scheme = qApp->property(EffectiveSchemeProperty).toString();
    return scheme.isEmpty() || scheme == QLatin1String("default") ? QPalette::Window : QPalette::ToolTipBase;
}

QPalette documentHeaderPalette(const QPalette& source)
{
    // Only override roles painted on the header. In Native an empty resolve
    // mask keeps every group inherited from the platform.
    QPalette header;
    if (documentHeaderRole() == QPalette::Window)
        return header;
    for (auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        const auto background = source.color(group, QPalette::ToolTipBase);
        auto text = source.color(group, QPalette::ToolTipText);
        if (group == QPalette::Disabled) {
            text = source.color(QPalette::Active, QPalette::ToolTipText);
            text.setAlphaF(0.5);
        }
        header.setColor(group, QPalette::Window, background);
        for (auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text})
            header.setColor(group, role, text);
        const auto link = source.color(group, QPalette::Link);
        header.setColor(group, QPalette::Link,
            AppearancePalette::contrastRatio(link, background) < 3.0 ? text : link);
    }
    return header;
}

DocumentTabBar::DocumentTabBar(Area area, QWidget* parent)
    : QTabBar(parent), area_(area)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    if (!documentTabs) {
        documentTabs = new DocumentTabStyle(qApp->style()->objectName());
        documentTabs->setParent(qApp);
    }
    setProperty(NavigationTabs, area == Area::Navigation);
    setStyle(documentTabs);
#endif
}

void DocumentTabBar::drawBaseStrip(QPainter& painter, const QTabBar* tabs, const QRect& strip)
{
    QStyleOptionTabBarBase base;
    base.initFrom(tabs);
    base.shape = tabs->shape();
    base.documentMode = tabs->documentMode();
    base.tabBarRect = strip;
    // Match QTabBar: styles query the overlap with a tab option.
    // Zero overlap (Windows 11) paints the full base, not an empty strip.
    QStyleOptionTab tab;
    tab.shape = base.shape;
    const int overlap = tabs->style()->pixelMetric(QStyle::PM_TabBarBaseOverlap, &tab, tabs);
    base.rect = strip;
    if (overlap > 0)
        base.rect.setTop(strip.bottom() + 1 - overlap);
    tabs->style()->drawPrimitive(QStyle::PE_FrameTabBarBase, &base, &painter, tabs);
}

QSize DocumentTabBar::tabSizeHint(int index) const
{
    auto size = QTabBar::tabSizeHint(index);
    if (area_ == Area::Navigation) {
        if (auto* close = qobject_cast<QToolButton*>(tabButton(index, RightSide))) {
            // Put more of the breathing room before the title instead of
            // splitting it evenly between the outer edge and the cross.
            const int ink = fontMetrics().tightBoundingRect(close->text()).width();
            size.rwidth() += qMax(0, close->width() - ink - TitleInset);
        }
    }
    return size;
}

QSize DocumentTabBar::sizeHint() const
{
    auto size = QTabBar::sizeHint();
    // QTabWidget already reserves the style's base overlap for the sidebar.
    // Give the standalone navigation strip the same allowance. Otherwise
    // Breeze paints inactive tabs over the last row of the base.
    if (area_ == Area::Navigation && !size.isEmpty()) {
        QStyleOptionTabWidgetFrame frame;
        frame.initFrom(this);
        frame.shape = shape();
        frame.tabBarSize = size;
        const auto bar = style()->subElementRect(QStyle::SE_TabWidgetTabBar, &frame, this);
        size.setHeight(qMax(size.height(), bar.height()));
    }
    return size;
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void DocumentTabBar::initStyleOption(QStyleOptionTab* option, int index) const
{
    QTabBar::initStyleOption(option, index);
    prepareDocumentTab(*option, area_ == Area::Navigation, this);
}
#endif

QString effectiveApplicationColorScheme()
{
    if (qApp) {
        const auto effective = qApp->property(EffectiveSchemeProperty);
        if (effective.isValid())
            return effective.toString();
    }
    return MLOptions::instance()->value<QString>(
        APPEARANCE_SCHEME, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
}
} // namespace Mattermost

#include "ApplicationAppearance.moc"
