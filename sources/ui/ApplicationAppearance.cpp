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
#include <QMenu>
#include <QMouseEvent>
#include <optional>
#include <QPainter>
#include <QProxyStyle>
#include <QPointer>
#include <QStyleOptionTab>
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
#include <QTreeView>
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
                    if (selectionColor().isValid()) menu->update();
                }
            }
        }
        return QProxyStyle::eventFilter(watched, event);
    }

    void drawControl(ControlElement element, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override
    {
        const auto* item = element == CE_MenuItem ? qstyleoption_cast<const QStyleOptionMenuItem*>(option) : nullptr;
        std::optional<QStyleOptionMenuItem> themed;
        if (item && (item->state & State_Enabled) && item->menuItemType != QStyleOptionMenuItem::Separator
            && (item->checked || (item->state & State_Selected)) && selectionColor().isValid()) {
            themed.emplace(*item);
            const bool pointer = widget && hoveredMenu_ == widget;
            const bool hover = pointer && (item->state & State_Selected) && !(item->state & State_Sunken);
            auto fill = hover ? hoverColor() : selectionColor();
            // Some styles repaint the menu background. Composite exactly once.
            if (fill.alpha() < 255) {
                const auto base = item->palette.color(QPalette::Window);
                const auto blend = [alpha = fill.alpha()](int bg, int fg) {
                    return (bg * (255 - alpha) + fg * alpha + 127) / 255;
                };
                fill = QColor(blend(base.red(), fill.red()), blend(base.green(), fill.green()),
                              blend(base.blue(), fill.blue()));
            }
            painter->fillRect(item->rect, fill);
            themed->palette.setColor(QPalette::Button, fill);
            themed->palette.setColor(QPalette::Window, fill);
            // Keep native checkmarks, shortcut layout and normal text on the custom fill.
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
                painter->setPen(item->palette.color(item->state & State_Selected
                    ? QPalette::HighlightedText : QPalette::Text));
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
            auto* menu = qobject_cast<QMenu*>(watched);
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
        QColor selection, hover;
        const auto previousHover = hoverColor();
        const auto previousSelection = selectionColor();
        if (custom) {
            const auto appearance = AppearancePalette::forScheme(effective);
            unread = appearance.unreadChannel;
            if (appearance.lowContrastFocus) {
                selection = appearance.selection;
                hover = appearance.hover;
            }
            app_.setProperty(HoverColorProperty, hover);
            app_.setProperty(SelectionColorProperty, selection);
            ThreadAppearance::instance().apply(appearance.threads);
            const auto palette = appearance.widgetPalette();
            overridden_ = true;
            if (app_.palette() != palette.resolve(app_.palette()))
                QApplication::setPalette(palette);
        } else if (overridden_) {
            ThreadAppearance::instance().apply({});
            app_.setProperty(HoverColorProperty, QColor());
            app_.setProperty(SelectionColorProperty, QColor());
            overridden_ = false;
            QApplication::setPalette(QPalette());
        }
        if (previousSelection != selection || previousHover != hover) {
            for (auto* widget : QApplication::allWidgets())
                widget->update();
        }
        // A sidebar-only edit does not generate a Qt palette change.
        if (app_.property(UnreadChannelProperty).value<QColor>() != unread) {
            app_.setProperty(UnreadChannelProperty, unread);
            for (auto* widget : QApplication::allWidgets()) {
                if (auto* tree = qobject_cast<QTreeView*>(widget))
                    tree->viewport()->update();
            }
        }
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
