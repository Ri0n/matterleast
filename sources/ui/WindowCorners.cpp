// SPDX-License-Identifier: MIT
#include "WindowCorners.h"

#include "ApplicationAppearance.h"
#include "DocumentTabBar.h"
#include "Settings.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChatLogWidget.h"
#include "options/MLOptions.h"
#include <QApplication>
#include <QLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QtMath>

namespace Mattermost {

QPainterPath WindowCorners::outline(const QRectF& box, Radii radii, int inset)
{
    const auto radius = [&](int outer) {
        // Keep a curved join even when the outer radius equals the pen inset.
        if (!outer) return qreal(0);
        return qMax(qreal(0.01), qreal(qMin(qreal(outer), qMin(box.width(), box.height()) / 2 + inset) - inset));
    };
    const auto tl = radius(radii.topLeft), tr = radius(radii.topRight);
    const auto br = radius(radii.bottomRight), bl = radius(radii.bottomLeft);
    const auto l = box.left(), r = box.right(), t = box.top(), b = box.bottom();
    QPainterPath path;
    path.moveTo(l + tl, t);
    path.lineTo(r - tr, t);
    if (tr) path.arcTo(r - 2 * tr, t, 2 * tr, 2 * tr, 90, -90);
    path.lineTo(r, b - br);
    if (br) path.arcTo(r - 2 * br, b - 2 * br, 2 * br, 2 * br, 0, -90);
    path.lineTo(l + bl, b);
    if (bl) path.arcTo(l, b - 2 * bl, 2 * bl, 2 * bl, -90, -90);
    path.lineTo(l, t + tl);
    if (tl) path.arcTo(l, t, 2 * tl, 2 * tl, 180, -90);
    path.closeSubpath();
    return path;
}

namespace {
class PaneCorners final : public WindowCorners {
    // The base lives above the header. Span the seam in their common host so
    // the whole arc uses one coordinate system and one antialiased stroke.
    class HeaderArc final : public QWidget {
    public:
        HeaderArc(QWidget* host, QTabBar* bar, bool trailing, bool joinsSidebar)
            : QWidget(host), strip(bar), rightEdge(trailing), fromSidebar(joinsSidebar)
        {
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_NoSystemBackground);
            strip->installEventFilter(this);
        }

        bool eventFilter(QObject*, QEvent* event) override
        {
            switch (event->type()) {
            case QEvent::WindowActivate: case QEvent::WindowDeactivate:
            case QEvent::PaletteChange: case QEvent::StyleChange:
            case QEvent::ScreenChangeInternal: case QEvent::Resize:
                sample = {};
                update();
                break;
            default: break;
            }
            return false;
        }

        void align(QWidget* panel, int radius)
        {
            const auto origin = panel->mapTo(parentWidget(), QPoint());
            const int above = qMin(4, origin.y());
            if (above <= 0) {
                hide();
                return;
            }
            setGeometry(origin.x() + (rightEdge ? panel->width() - radius : 0),
                        origin.y() - above, radius, radius + above);
            show();
            raise();
            update();
        }

    private:
        void paintEvent(QPaintEvent*) override
        {
            if (!strip) return;
            const int radius = width();
            const int above = height() - radius;
            // Sample only a narrow column of the native base, preserving
            // multi-tone borders and device-pixel hairlines.
            const qreal scale = devicePixelRatioF();
            if (sample.isNull() || sample.devicePixelRatio() != scale || sample.height() != qCeil(above * scale)
                || shape != strip->shape() || document != strip->documentMode()) {
                shape = strip->shape();
                document = strip->documentMode();
                sample = QImage(qCeil(3 * scale), qCeil(above * scale), QImage::Format_ARGB32_Premultiplied);
                sample.setDevicePixelRatio(scale);
                sample.fill(Qt::transparent);
                QPainter probe(&sample);
                probe.translate(-12, above - strip->height());
                DocumentTabBar::drawBaseStrip(probe, strip, QRect(0, 0, 32, strip->height()));
                probe.end();
            }
            QPainter painter(this);
            const auto window = parentWidget()->palette().window();
            if (fromSidebar && radius >= 4) {
                // Let the sidebar baseline taper into the free space before
                // the curve rather than cutting it off at the splitter.
                QLinearGradient cover(0, 0, radius / 2.0, 0);
                auto transparent = window.color();
                transparent.setAlpha(0);
                cover.setColorAt(0, transparent);
                cover.setColorAt(1, window.color());
                painter.fillRect(0, 0, width(), above, cover);
            } else {
                painter.fillRect(0, 0, width(), above, window);
            }
            int first = 0;
            while (first < sample.height() && !sample.pixelColor(sample.width() / 2, first).alpha()) ++first;
            if (first == sample.height()) return;
            const qreal thickness = (sample.height() - first) / scale;
            // Match the fill's center and run the entire border outside it.
            // A centered pen would intrude into the header at the vertical
            // tangent and leave a step where the overlay ends.
            const qreal outer = radius + thickness;
            const QPointF center(rightEdge ? 0 : radius, height());
            QRadialGradient gradient(center, outer);
            for (int y = first; y < sample.height(); ++y) {
                const auto color = sample.pixelColor(sample.width() / 2, y);
                const qreal stop = 1 - (y - first + 0.5) / (scale * outer);
                gradient.setColorAt(stop, color);
            }
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(QBrush(gradient), thickness));
            const qreal strokeRadius = radius + thickness / 2;
            painter.drawEllipse(center, strokeRadius, strokeRadius);
        }

        QImage sample;
        QTabBar::Shape shape = QTabBar::RoundedNorth;
        bool document = false;
        QPointer<QTabBar> strip;
        bool rightEdge;
        bool fromSidebar;
    };

    // Cover only the part outside the arc, including on patterned chat views.
    class Decoration final : public QWidget {
    public:
        explicit Decoration(QWidget* panel) : QWidget(panel)
        {
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_NoSystemBackground);
        }

        QColor fills[4];
        Radii radii;

        void apply(int radius)
        {
            setGeometry(parentWidget()->rect());
            radius = qMin(radius, qMin(width(), height()) / 2);
            QRegion region;
            int* sizes[] = {&radii.topLeft, &radii.topRight, &radii.bottomLeft, &radii.bottomRight};
            for (int i = 0; i < 4; ++i) {
                *sizes[i] = fills[i].isValid() ? radius : 0;
                if (*sizes[i]) region += cornerRect(i, radius);
            }
            if (region.isEmpty()) { hide(); return; }
            if (mask() != region) setMask(region);
            show();
            raise();
            update();
        }

    private:
        QRect cornerRect(int i, int radius) const
        {
            return {(i & 1) ? width() - radius : 0, (i & 2) ? height() - radius : 0, radius, radius};
        }
        void paintEvent(QPaintEvent*) override
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            QPainterPath outside;
            outside.addRect(QRectF(rect()));
            outside.addPath(WindowCorners::outline(QRectF(rect()), radii, 0));
            const int radius = qMax(qMax(radii.topLeft, radii.topRight), qMax(radii.bottomLeft, radii.bottomRight));
            for (int i = 0; i < 4; ++i) {
                if (!fills[i].isValid()) continue;
                painter.setClipRect(cornerRect(i, radius));
                painter.fillPath(outside, fills[i]);
            }
        }
    };

    class TabInset final : public QWidget {
    public:
        TabInset(QWidget* parent, int radius) : QWidget(parent) { setFixedWidth(radius); }
        QSize sizeHint() const override { return {width(), 1}; }
    };

public:
    PaneCorners(QSplitter* panes, QTabWidget* sidebar, QWidget* viewport,
                  QWidget* bar)
        : WindowCorners(panes), root(panes), tabs(sidebar), sidebarViewport(viewport),
          destinations(bar)
    {
        auto* option = MLOptions::instance()->optionObject<bool>(APPEARANCE_ROUNDED_CORNERS, false);
        radiusOption = MLOptions::instance()->optionObject<int>(APPEARANCE_CORNER_RADIUS, CORNER_RADIUS_DEFAULT);
        offsetOption = MLOptions::instance()->optionObject<int>(APPEARANCE_WINDOW_OFFSET, WINDOW_OFFSET_DEFAULT);
        for (auto* setting : {radiusOption, offsetOption})
            connect(setting, &MLOptionObject::changed, this, [this] { if (enabled) schedule(); });
        const auto toggle = [this, option] {
            enabled = option->value().toBool();
            observe();
        };
        connect(option, &MLOptionObject::changed, this, toggle);
        connect(tabs, &QTabWidget::currentChanged, this, [this] { if (enabled) schedule(); });
        followApplicationAppearance(this, [this] { if (enabled) schedule(); });
        if (option->value().toBool()) toggle();
    }

    void setToolbar(QWidget* page, QWidget* toolbar) override
    {
        toolbars.insert(page, toolbar);
        if (enabled) observe();
    }

    void setPanes(QTabBar* bar, ChatArea* main, ChatArea* thread) override
    {
        if (navigation == bar && central == main && docked == thread) return;
        navigation = bar;
        central = main;
        docked = thread;
        if (enabled) observe();
    }

    void watchFocusFrame(QWidget* frame) override { focusFrame = frame; }

    Radii focusRadii(QWidget* frame, QWidget* zone) const override
    {
        if (!enabled || !zone) return {};
        const auto edges = [this](QWidget* surface) {
            const auto decoration = resolved.value(surface);
            return decoration ? decoration->radii : Radii{};
        };
        if (auto* area = qobject_cast<ChatArea*>(frame->parentWidget())) {
            if (area->composerPanel()->isAncestorOf(zone))
                return edges(area->composerPanel());
            auto result = edges(area);
            if (zone == area->chatLog()) {
                const auto timeline = edges(zone);
                result.bottomLeft = timeline.bottomLeft;
                result.bottomRight = timeline.bottomRight;
            }
            return result;
        }
        if (tabs->isAncestorOf(zone)) return edges(toolbars.value(tabs->currentWidget()));
        return {};
    }

private:
    void observe()
    {
        for (const auto& widget : watched)
            if (widget) {
                widget->removeEventFilter(this);
                if (auto* area = qobject_cast<ChatArea*>(widget.data()))
                    disconnect(area, &ChatArea::headerPaletteChanged, this, &PaneCorners::schedule);
            }
        watched.clear();
        if (enabled) {
            const auto watch = [this](QWidget* widget) {
                if (!widget) return;
                watched.append(widget);
                widget->installEventFilter(this);
            };
            watch(root);
            watch(sidebarViewport);
            watch(destinations);
            for (auto toolbar : toolbars) watch(toolbar);
            if (navigation) {
                watch(navigation);
                watch(navigation->parentWidget());
            }
            for (auto area : {central, docked}) {
                if (!area) continue;
                watch(area);
                watch(area->chatLog());
                watch(area->composerPanel());
                connect(area, &ChatArea::headerPaletteChanged, this, &PaneCorners::schedule, Qt::UniqueConnection);
            }
        }
        schedule();
    }

    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Resize: case QEvent::Show: case QEvent::Hide:
        case QEvent::PaletteChange: case QEvent::LayoutDirectionChange:
        case QEvent::StyleChange: case QEvent::ScreenChangeInternal:
            schedule();
            break;
        default: break;
        }
        return false;
    }

    void schedule()
    {
        if (pending) return;
        pending = true;
        QTimer::singleShot(0, this, [this] {
            pending = false;
            refresh();
        });
    }

    void refresh()
    {
        auto previous = std::move(resolved);
        resolved.clear();
        const auto window = root->palette().color(QPalette::Window);
        auto* toolbar = toolbars.value(tabs->currentWidget()).data();
        const auto sidebarHeaderColor = toolbar ? toolbar->palette().color(QPalette::Window) : window;
        const auto sidebarBody = sidebarViewport->palette().color(QPalette::Base);
        const auto destination = destinations->palette().color(QPalette::Window);
        const int radius = qBound(1, radiusOption->value().toInt(), CORNER_RADIUS_MAX);
        const bool start = enabled && sidebarHeaderColor != window;
        const bool end = enabled && destination != window;
        if (start && !inset) {
            inset = new TabInset(tabs, radius);
            tabs->setCornerWidget(inset, Qt::TopLeftCorner);
            inset->show();
        } else if (start && inset->width() != radius) {
            inset->setFixedWidth(radius);
            inset->updateGeometry();
        } else if (!start && inset) {
            tabs->setCornerWidget(nullptr, Qt::TopLeftCorner);
            delete inset;
            inset = nullptr;
        }
        const auto add = [this, &previous](QWidget* panel, Qt::Corner edge, QColor color) {
            auto& decoration = resolved[panel];
            if (!decoration) {
                decoration = previous.take(panel);
                if (!decoration) decoration = new Decoration(panel);
                for (auto& fill : decoration->fills) fill = QColor();
            }
            decoration->fills[int(edge) ^ (root->isRightToLeft() ? 1 : 0)] = color;
        };
        QWidget* sidebarHeader = nullptr;
        QWidget* leftHeader = nullptr;
        QWidget* rightHeader = nullptr;
        if (start && toolbar->isVisibleTo(root)) {
            sidebarHeader = toolbar;
            add(toolbar, Qt::TopLeftCorner, window);
        }
        if (end) add(destinations, Qt::BottomLeftCorner, window);

        bool right = false, bottom = end;
        if (enabled && root->count() > 1) {
            for (auto area : {central, docked}) {
                if (!area || !root->isAncestorOf(area) || area->isWindow() || area->isHidden()) continue;
                auto* list = area->chatLog();
                auto* footer = area->composerPanel();
                const auto head = area->headerPalette().color(QPalette::Window);
                const auto chat = list->chatBackgroundColor();
                const auto composer = footer->palette().color(QPalette::Window);
                const bool first = area == central;
                const bool last = area == docked || !docked;
                if (first && head != sidebarHeaderColor) {
                    add(area, Qt::TopLeftCorner, sidebarHeaderColor);
                    leftHeader = area;
                }
                if (last && head != window) {
                    add(area, Qt::TopRightCorner, window);
                    rightHeader = area;
                    right = true;
                }
                // Only exposed edges round. A full-width thread has both,
                // while a docked pair keeps the shared splitter straight.
                if (chat != head) {
                    if (first) add(list, Qt::TopLeftCorner, sidebarBody);
                    if (last) add(list, Qt::TopRightCorner, head);
                }
                if (!footer->isVisibleTo(area)) continue;
                if (chat != composer) {
                    if (first) add(list, Qt::BottomLeftCorner, sidebarBody);
                    if (last) add(list, Qt::BottomRightCorner, composer);
                }
                if (first && composer != destination) add(footer, Qt::BottomLeftCorner, destination);
                if (last && composer != window) {
                    add(footer, Qt::BottomRightCorner, window);
                    right = bottom = true;
                }
            }
        }
        for (auto& obsolete : previous) delete obsolete.data();
        for (auto decoration : resolved) decoration->apply(radius);
        if (focusFrame) {
            focusFrame->raise();
            focusFrame->update();
        }
        const bool rtl = root->isRightToLeft();
        if (rtl != mirrored) {
            delete sidebarArc.data();
            delete leftArc.data();
            delete rightArc.data();
            mirrored = rtl;
        }
        const auto align = [this, radius](QPointer<HeaderArc>& arc, QWidget* host, QTabBar* bar,
                                    QWidget* header, bool trailing) {
            if (!header) {
                delete arc.data();
                return;
            }
            if (!arc) arc = new HeaderArc(host, bar, trailing, host != tabs && !trailing);
            arc->align(header, radius);
        };
        align(sidebarArc, tabs, tabs->tabBar(), sidebarHeader, rtl);
        if (navigation) {
            auto* row = navigation->parentWidget();
            row->layout()->setContentsMargins((rtl ? rightHeader : leftHeader) ? radius : 0, 0,
                                              (rtl ? leftHeader : rightHeader) ? radius : 0, 0);
            align(leftArc, row->parentWidget(), navigation, row->isHidden() ? nullptr : leftHeader, rtl);
            align(rightArc, row->parentWidget(), navigation, row->isHidden() ? nullptr : rightHeader, !rtl);
        }
        const int gap = qBound(0, offsetOption->value().toInt(), WINDOW_OFFSET_MAX);
        root->parentWidget()->layout()->setContentsMargins((rtl ? right : start || end) ? gap : 0, 0,
            (rtl ? start || end : right) ? gap : 0, bottom ? gap : 0);
    }

    MLOptionObject* radiusOption;
    MLOptionObject* offsetOption;
    QSplitter* root;
    QTabWidget* tabs;
    QWidget *sidebarViewport, *destinations;
    QPointer<HeaderArc> sidebarArc, leftArc, rightArc;
    QPointer<QTabBar> navigation;
    QPointer<QWidget> focusFrame;
    TabInset* inset = nullptr;
    QPointer<ChatArea> central, docked;
    QHash<QWidget*, QPointer<QWidget>> toolbars;
    QHash<QWidget*, QPointer<Decoration>> resolved;
    QList<QPointer<QWidget>> watched;
    bool enabled = false;
    bool pending = false;
    bool mirrored = false;
};

} // namespace

WindowCorners* WindowCorners::create(QSplitter* panes, QTabWidget* sidebar, QWidget* viewport, QWidget* bar)
{
    return new PaneCorners(panes, sidebar, viewport, bar);
}
} // namespace Mattermost
