#include "FormattingToolbarOverlay.h"

#include <algorithm>

#include <QEvent>
#include <QAbstractScrollArea>
#include <QCursor>
#include <QEasingCurve>
#include <QFrame>
#include <QHBoxLayout>
#include <QGraphicsOpacityEffect>
#include <QLayout>
#include <QMargins>
#include <QPalette>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

namespace Mattermost {
namespace {

constexpr int AnimationDurationMs = 110;
constexpr int SlideDistance = 7;

} // namespace

FormattingToolbarOverlay::FormattingToolbarOverlay(
    QWidget& host, QWidget& editor, QWidget& toolbar, QLayout& footerLayout)
    : QObject(&host)
    , _host(&host)
    , _editor(&editor)
    , _footerLayout(&footerLayout)
    , _footerOwner(footerLayout.parentWidget())
    , _toolbar(&toolbar)
{
    // Remove the toolbar from the document footer layout before reparenting.
    // Only the editor stays in the layout, so the log never inherits the
    // changing height of the formatting controls.
    if (QWidget* oldParent = toolbar.parentWidget()) {
        if (QLayout* layout = oldParent->layout()) {
            layout->removeWidget(&toolbar);
        }
    }

    _panel = new QFrame(&host);
    _panel->setObjectName(QStringLiteral("formattingToolbarOverlay"));
    // Match the old toolbar's chat background instead of a white Base card.
    // Stay opaque to prevent message text showing through the controls.
    _panel->setFrameShape(QFrame::NoFrame);
    _panel->setBackgroundRole(QPalette::Window);
    _panel->setAutoFillBackground(true);

    _panelLayout = new QVBoxLayout(_panel);
    _panelLayout->setContentsMargins(0, 0, 0, 0);
    _panelLayout->setSpacing(2);
    _toolbarRow = new QHBoxLayout;
    _toolbarRow->setContentsMargins(0, 0, 0, 0);
    _toolbarRow->setSpacing(2);

    toolbar.setParent(_panel);
    toolbar.setMinimumHeight(0);
    toolbar.setMaximumHeight(QWIDGETSIZE_MAX);
    // Keep the panel flush with the composer in both modes.
    if (QLayout* contentLayout = toolbar.layout()) {
        QMargins margins = contentLayout->contentsMargins();
        margins.setBottom(0);
        contentLayout->setContentsMargins(margins);
    }
    _toolbarRow->addWidget(&toolbar, 1, Qt::AlignTop);
    _panelLayout->addLayout(_toolbarRow);
    toolbar.show();

    _opacity = new QGraphicsOpacityEffect(_panel);
    _opacity->setOpacity(0.0);
    _panel->setGraphicsEffect(_opacity);
    _panel->hide();

    _animation = new QVariantAnimation(this);
    _animation->setDuration(AnimationDurationMs);
    connect(_animation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant& value) {
        applyProgress(value.toReal());
    });
    connect(_animation, &QVariantAnimation::finished, this, [this] {
        if (!_expanded && _panel) {
            _panel->hide();
            _panelHovered = false;
        }
    });

    _hideTimer = new QTimer(this);
    _hideTimer->setSingleShot(true);
    _hideTimer->setInterval(75);
    connect(_hideTimer, &QTimer::timeout, this, [this] {
        if (_editorHovered || _panelHovered) {
            return;
        }
        if (pointerInComposerBridge()) {
            // Attachments now sit between the editor and the toolbar. Give
            // the pointer time to cross them without losing the panel.
            _hideTimer->start();
        } else {
            animateExpanded(false);
        }
    });
    // Enter/Leave is not always delivered to child widgets when a cursor
    // exits the application directly across the native window boundary.
    // While the overlay is visible, independently check that the pointer
    // remains within ChatArea. No polling takes place while it is hidden.
    _boundaryTimer = new QTimer(this);
    _boundaryTimer->setInterval(200);
    connect(_boundaryTimer, &QTimer::timeout, this, [this] {
        if (_expanded && _host
            && !_host->rect().contains(_host->mapFromGlobal(QCursor::pos()))) {
            clearHoverOnWindowExit();
        }
    });

    host.installEventFilter(this);
    if (_footerOwner && _footerOwner != _host) {
        _footerOwner->installEventFilter(this);
    }
    editor.installEventFilter(this);
    if (auto* scroll = qobject_cast<QAbstractScrollArea*>(&editor)) {
        _editorViewport = scroll->viewport();
        _editorViewport->installEventFilter(this);
    }
    _panel->installEventFilter(this);
    toolbar.installEventFilter(this);

    // The first FlowLayout polish pass can occur after constructing the
    // ChatArea. Recompute once that pass and the editor layout have settled.
    QTimer::singleShot(0, this, &FormattingToolbarOverlay::refreshGeometry);
}

QWidget* FormattingToolbarOverlay::panel() const
{
    return _panel;
}

void FormattingToolbarOverlay::installPreview(QScrollArea& preview,
                                               QWidget& toggleButton)
{
    if (!_panel || !_panelLayout || !_toolbarRow || _preview) {
        return;
    }

    _preview = &preview;
    _previewToggle = &toggleButton;
    preview.setParent(_panel);
    preview.hide();
    // Preview is a scrollable region above the always-visible formatting row.
    _panelLayout->insertWidget(0, &preview);
    _toolbarRow->addWidget(&toggleButton, 0, Qt::AlignTop);
    toggleButton.show();
    preview.installEventFilter(this);
    preview.widget()->installEventFilter(this);
    toggleButton.installEventFilter(this);
    scheduleGeometryRefresh();
}

void FormattingToolbarOverlay::setPreviewVisible(bool visible)
{
    if (!_preview || _previewVisible == visible) {
        return;
    }
    _previewVisible = visible;
    _preview->setVisible(visible);
    refreshGeometry();
    scheduleGeometryRefresh();
}

void FormattingToolbarOverlay::installPin(QWidget& button, QVBoxLayout& dockLayout)
{
    _pinToggle = &button;
    _dockLayout = &dockLayout;
    _toolbarRow->addWidget(&button, 0, Qt::AlignTop);
    button.show();
    button.installEventFilter(this);
    scheduleGeometryRefresh();
}

void FormattingToolbarOverlay::setPinned(bool pinned)
{
    if (_pinned == pinned || !_dockLayout || !_panel || !_host)
        return;

    _animation->stop();
    _hideTimer->stop();
    _boundaryTimer->stop();
    _pinned = pinned;
    if (pinned) {
        _dockLayout->insertWidget(0, _panel);
        updateHoverVisibility();
    } else {
        _panelHovered = _panel->isVisible()
            && _panel->rect().contains(_panel->mapFromGlobal(QCursor::pos()));
        _editorHovered = _editor && _editor->isVisible()
            && _editor->rect().contains(_editor->mapFromGlobal(QCursor::pos()));
        _dockLayout->removeWidget(_panel);
        if (_panel->parentWidget() != _host)
            _panel->setParent(_host);
        _panel->setMinimumHeight(0);
        _panel->setMaximumHeight(QWIDGETSIZE_MAX);
        _panel->hide();
        _expanded = false;
        applyProgress(0.0);
        updateHoverVisibility();
    }
    scheduleGeometryRefresh();
}

void FormattingToolbarOverlay::setPreferredVisible(bool visible)
{
    _preferredVisible = visible;
    if (_pinned)
        updateHoverVisibility();
}

void FormattingToolbarOverlay::setExpanded(bool focused)
{
    _focusRequested = focused;
    updateHoverVisibility();
}

void FormattingToolbarOverlay::updateHoverVisibility()
{
    if (_pinned) {
        animateExpanded(_preferredVisible);
        return;
    }
    if (_focusRequested && (_editorHovered || _panelHovered)) {
        _hideTimer->stop();
        animateExpanded(true);
    } else if (_focusRequested && _expanded) {
        // Brief grace period for crossing the editor-to-panel gap.
        _hideTimer->start();
    } else {
        _hideTimer->stop();
        animateExpanded(false);
    }
}

bool FormattingToolbarOverlay::pointerInComposerBridge() const
{
    if (!_expanded || !_host || !_editor || !_panel) {
        return false;
    }
    const QPoint pos = _host->mapFromGlobal(QCursor::pos());
    const int panelBottom = _panel->geometry().bottom();
    const int editorTop = _editor->mapTo(_host, QPoint()).y();
    return pos.x() >= 0 && pos.x() < _host->width()
        && pos.y() >= panelBottom && pos.y() <= editorTop;
}

void FormattingToolbarOverlay::clearHoverOnWindowExit()
{
    // A native window leave need not produce Leave for the QTextEdit viewport.
    // Clear both cached flags: otherwise stale _editorHovered=true would
    // immediately resurrect the bar at the next focus/geometry event.
    _editorHovered = false;
    _panelHovered = false;
    _hideTimer->stop();
    if (!_pinned)
        animateExpanded(false);
}

void FormattingToolbarOverlay::animateExpanded(bool expanded)
{
    if (!_panel)
        return;
    if (_pinned) {
        // Layout changes are deliberate only on explicit visibility changes.
        // Never animate viewport height or run the hover watchdog while docked.
        _expanded = expanded;
        applyProgress(expanded ? 1.0 : 0.0);
        _panel->setVisible(expanded);
        return;
    }
    if (_expanded == expanded) {
        return;
    }
    _expanded = expanded;

    if (expanded) {
        _boundaryTimer->start();
    } else {
        _boundaryTimer->stop();
    }
    _animation->stop();
    if (expanded) {
        refreshGeometry();
        _panel->show();
        _panel->raise();
        emit floatingPanelRaised();
    }

    if (qFuzzyCompare(_progress + 1.0, (expanded ? 1.0 : 0.0) + 1.0)) {
        applyProgress(expanded ? 1.0 : 0.0);
        if (!expanded) {
            _panel->hide();
        }
        return;
    }

    _animation->setStartValue(_progress);
    _animation->setEndValue(expanded ? 1.0 : 0.0);
    _animation->setEasingCurve(expanded
        ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    _animation->start();
}

bool FormattingToolbarOverlay::eventFilter(QObject* watched, QEvent* event)
{
    if (!event) {
        return QObject::eventFilter(watched, event);
    }
    const auto type = event->type();
    if (watched == _host
        && (type == QEvent::Leave || type == QEvent::Hide
            || type == QEvent::WindowDeactivate)) {
        clearHoverOnWindowExit();
    }
    const bool editorSurface = watched == _editor || watched == _editorViewport;
    const bool toolbarSurface = watched == _panel || watched == _toolbar
        || watched == _preview || watched == _previewToggle || watched == _pinToggle;
    if ((editorSurface || toolbarSurface)
        && (type == QEvent::Enter || type == QEvent::Leave
            || type == QEvent::MouseButtonPress)) {
        const bool entering = type != QEvent::Leave;
        if (editorSurface) _editorHovered = entering;
        else _panelHovered = entering;
        updateHoverVisibility();
    }
    if ((watched == _host || watched == _editor
         || watched == _footerOwner)
        && (type == QEvent::Resize || type == QEvent::Move
            || type == QEvent::Show || type == QEvent::LayoutRequest)) {
        // LayoutRequest is delivered before the owner lays out its children.
        // Position after the whole footer (including staged attachments) has
        // settled rather than reacting to an intermediate editor geometry.
        scheduleGeometryRefresh();
    } else if (_preview && watched == _preview->widget()
               && type == QEvent::LayoutRequest) {
        scheduleGeometryRefresh();
    } else if ((watched == _toolbar || watched == _previewToggle || watched == _pinToggle)
               && (type == QEvent::LayoutRequest || type == QEvent::FontChange
                   || type == QEvent::StyleChange)) {
        scheduleGeometryRefresh();
    }
    return QObject::eventFilter(watched, event);
}

void FormattingToolbarOverlay::scheduleGeometryRefresh()
{
    if (_geometryRefreshQueued) {
        return;
    }
    _geometryRefreshQueued = true;
    QTimer::singleShot(0, this, [this] {
        _geometryRefreshQueued = false;
        refreshGeometry();
    });
}

int FormattingToolbarOverlay::composerTop() const
{
    if (_host && _footerLayout && _footerOwner) {
        // QLayout::geometry() is in the coordinates of its owning widget.
        // Unlike the editor top, this includes Files to attach and any
        // expansion slack between the editor and bottom-aligned controls.
        return _footerOwner->mapTo(
            _host, _footerLayout->geometry().topLeft()).y();
    }
    return _host && _editor
        ? _editor->mapTo(_host, QPoint()).y() : 0;
}

void FormattingToolbarOverlay::refreshGeometry()
{
    if (!_panel || !_host || !_editor || !_toolbar) {
        return;
    }

    const int footerTop = composerTop();
    // Attachment and send buttons inset the editor, but not the chat.
    // Cover the entire chat width without arbitrary horizontal gutters.
    int width = _host->width();
    if (_pinned && _dockLayout) {
        // Before the first layout activation the dock rect can still be
        // empty. Do not calculate a multi-row height for a one-pixel panel.
        const int dockWidth = _dockLayout->geometry().width();
        if (dockWidth > 0)
            width = dockWidth;
        else if (const auto* layout = _host->layout()) {
            const auto margins = layout->contentsMargins();
            width -= margins.left() + margins.right();
        }
    }
    width = std::max(1, width);
    const QMargins margins = _panel->layout()->contentsMargins();
    const int contentWidth = std::max(
        1, width - margins.left() - margins.right() - 2 * _panel->frameWidth());
    QLayout* contentLayout = _toolbar->layout();
    if (!contentLayout) {
        return;
    }

    const int toggleWidth = (_previewToggle
        ? _previewToggle->width() + _toolbarRow->spacing() : 0)
        + (_pinToggle ? _pinToggle->width() + _toolbarRow->spacing() : 0);
    const int toolbarWidth = std::max(1, contentWidth - toggleWidth);
    const int toolbarHeight = std::max(1, contentLayout->hasHeightForWidth()
        ? contentLayout->heightForWidth(toolbarWidth)
        : contentLayout->sizeHint().height());
    if (_toolbar->height() != toolbarHeight
        || _toolbar->minimumHeight() != toolbarHeight) {
        _toolbar->setFixedHeight(toolbarHeight);
    }
    const int controlsHeight = std::max({toolbarHeight,
        _previewToggle ? _previewToggle->height() : 0,
        _pinToggle ? _pinToggle->height() : 0});
    int previewHeight = 0;
    if (_previewVisible && _preview) {
        const int available = std::max(0, footerTop
            - controlsHeight - _panelLayout->spacing() - 4);
        previewHeight = std::min({_preview->widget()->minimumSizeHint().height(),
                                  280, _host->height() / 3, available});
        if (_preview->minimumHeight() != previewHeight
            || _preview->maximumHeight() != previewHeight) {
            _preview->setFixedHeight(previewHeight);
        }
    }
    const int height = std::max(1, controlsHeight + previewHeight
        + (previewHeight > 0 ? _panelLayout->spacing() : 0)
        + margins.top() + margins.bottom() + 2 * _panel->frameWidth());
    if (_pinned) {
        if (_panel->minimumHeight() != height || _panel->maximumHeight() != height)
            _panel->setFixedHeight(height);
        return;
    }
    const int shift = qRound((1.0 - _progress) * SlideDistance);
    const QRect target(0,
                       footerTop - height + shift,
                       width, height);
    if (_panel->geometry() != target) {
        _panel->setGeometry(target);
    }
}

void FormattingToolbarOverlay::applyProgress(qreal progress)
{
    _progress = qBound<qreal>(0.0, progress, 1.0);
    if (_opacity) {
        _opacity->setOpacity(_progress);
    }
    refreshGeometry();
}

} // namespace Mattermost
