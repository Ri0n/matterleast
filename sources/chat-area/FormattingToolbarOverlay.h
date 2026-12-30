#pragma once

#include <QObject>
#include <QPointer>

class QEvent;
class QFrame;
class QHBoxLayout;
class QVBoxLayout;
class QGraphicsOpacityEffect;
class QLayout;
class QScrollArea;
class QVariantAnimation;
class QTimer;
class QWidget;

namespace Mattermost {

// Owns a single formatting panel, either a floating overlay or a real
// layout row above the composer footer. The visibility preference remains
// independent of pinning and the floating focus/hover policy.
class FormattingToolbarOverlay final : public QObject
{
    Q_OBJECT
public:
    FormattingToolbarOverlay(QWidget& host, QWidget& editor,
                             QWidget& toolbar, QLayout& footerLayout);
    QWidget* panel() const;
    void installPreview(QScrollArea& preview, QWidget& toggleButton);
    void setPreviewVisible(bool visible);
    void installPin(QWidget& button, QVBoxLayout& dockLayout);
    void setPinned(bool pinned);
    void setPreferredVisible(bool visible);

public slots:
    void setExpanded(bool expanded);

private:
    void animateExpanded(bool expanded);
    void updateHoverVisibility();
    void clearHoverOnWindowExit();
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool pointerInComposerBridge() const;
    void refreshGeometry();
    void scheduleGeometryRefresh();
    int composerTop() const;
    void applyProgress(qreal progress);

    QPointer<QWidget> _host;
    QPointer<QWidget> _editor;
    QPointer<QLayout> _footerLayout;
    QPointer<QWidget> _footerOwner;
    QPointer<QWidget> _toolbar;
    QPointer<QWidget> _editorViewport;
    // Child removal can reach the filter after QScrollArea's destructor.
    QPointer<QWidget> _preview;
    QPointer<QWidget> _previewBody;
    QPointer<QWidget> _previewToggle;
    QPointer<QWidget> _pinToggle;
    QPointer<QVBoxLayout> _dockLayout;
    QVBoxLayout* _panelLayout = nullptr;
    QHBoxLayout* _toolbarRow = nullptr;
    QTimer* _hideTimer = nullptr;
    QTimer* _boundaryTimer = nullptr;
    QFrame* _panel = nullptr;
    QGraphicsOpacityEffect* _opacity = nullptr;
    QVariantAnimation* _animation = nullptr;
    qreal _progress = 0.0;
    bool _expanded = false;
    bool _pinned = false;
    bool _preferredVisible = false;
    bool _focusRequested = false;
    bool _editorHovered = false;
    bool _panelHovered = false;
    bool _previewVisible = false;
    bool _geometryRefreshQueued = false;
};

} // namespace Mattermost
