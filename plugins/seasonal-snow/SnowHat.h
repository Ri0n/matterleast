#pragma once

#include <QAbstractButton>
#include <QEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegion>
#include <QTransform>

namespace MatterLeast::SeasonalSnow {

// A static, clickable decoration, not part of the animated snow surface.
// It is a sibling of the avatar so that the few pixels above the avatar
// can be used without changing the header layout or clipping the cap.
class SnowHat final : public QAbstractButton
{
public:
    explicit SnowHat(QWidget& avatar)
        : QAbstractButton(avatar.parentWidget()), _avatar(&avatar)
    {
        setObjectName(QStringLiteral("seasonalSnowHat"));
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAutoFillBackground(false);
        hide();
        avatar.installEventFilter(this);
        parentWidget()->installEventFilter(this);
    }

    ~SnowHat() override
    {
        if (_avatar)
            _avatar->removeEventFilter(this);
        if (parentWidget())
            parentWidget()->removeEventFilter(this);
    }

    void setSeasonState(bool available, bool running, const QString& actionText)
    {
        _available = available;
        _running = running;
        setToolTip(actionText);
        setAccessibleName(actionText);
        refreshPlacement();
        update();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == _avatar || watched == parentWidget()) {
            switch (event->type()) {
            case QEvent::Hide:
                hide();
                break;
            case QEvent::Show:
            case QEvent::Move:
            case QEvent::Resize:
            case QEvent::EnabledChange:
                refreshPlacement();
                break;
            default:
                break;
            }
        }
        return false;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(width() / ArtworkWidth, height() / ArtworkHeight);

        QLinearGradient red(12, 1, 29, 17);
        red.setColorAt(0, _running ? QColor(246, 67, 64) : QColor(184, 120, 122));
        red.setColorAt(0.55, _running ? QColor(214, 32, 40) : QColor(152, 88, 95));
        red.setColorAt(1, _running ? QColor(145, 14, 32) : QColor(98, 60, 70));
        p.fillPath(cap(), red);

        // A soft fold follows the bent tip toward the pom-pom.
        QPainterPath fold;
        fold.moveTo(26, 4);
        fold.cubicTo(32, 4, 34, 10, 39, 13);
        p.setPen(QPen(_running ? QColor(126, 10, 22, 100) : QColor(80, 45, 55, 85),
                      1.1, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(fold);

        QLinearGradient fur(12, 10, 12, 22);
        fur.setColorAt(0, QColor(255, 255, 253));
        fur.setColorAt(0.55, QColor(249, 249, 246));
        fur.setColorAt(1, QColor(198, 204, 211));
        p.fillPath(brim(), fur);

        QRadialGradient fluff(QPointF(42, 15), 7);
        fluff.setColorAt(0, QColor(255, 255, 253));
        fluff.setColorAt(0.65, QColor(245, 246, 242));
        fluff.setColorAt(1, QColor(188, 197, 205));
        p.fillPath(pom(), fluff);
    }

private:
    static constexpr qreal ArtworkWidth = 48.0;
    static constexpr qreal ArtworkHeight = 23.0;

    static QPainterPath cap()
    {
        QPainterPath path;
        path.moveTo(3.5, 15);
        path.cubicTo(5.5, 6, 12, 1, 22, 1);
        path.cubicTo(32, 0.5, 39, 5.5, 42.5, 13);
        path.cubicTo(43.5, 15.5, 42.5, 16, 40, 17);
        path.cubicTo(36, 13.5, 33, 9.5, 29.5, 9);
        path.cubicTo(32.5, 12, 34, 15, 34, 19);
        path.closeSubpath();
        return path;
    }

    static QPainterPath brim()
    {
        QPainterPath path;
        path.moveTo(2, 14.5);
        path.cubicTo(5, 10, 13, 10, 21, 11.5);
        path.cubicTo(28, 12, 34, 14.5, 35.8, 17);
        path.cubicTo(37.2, 19, 35, 22, 32.5, 21.7);
        path.cubicTo(23, 18, 13, 16.5, 5.2, 19.5);
        path.cubicTo(2.6, 20.5, 0.7, 18, 2, 14.5);
        path.closeSubpath();
        return path;
    }

    static QPainterPath pom()
    {
        QPainterPath path;
        path.moveTo(42, 12.2);
        path.cubicTo(43.6, 11.5, 45, 12.6, 45.5, 13.5);
        path.cubicTo(47.6, 14.5, 47.5, 16.6, 46.7, 17.6);
        path.cubicTo(46.8, 19.4, 44.8, 21, 43, 20.4);
        path.cubicTo(41.3, 21.2, 39.6, 19.7, 39.4, 18.4);
        path.cubicTo(37.9, 17, 38.4, 15.2, 39.5, 14.1);
        path.cubicTo(39.8, 12.7, 41, 12.4, 42, 12.2);
        path.closeSubpath();
        return path;
    }

    void refreshPlacement()
    {
        if (!_available || !_avatar || !_avatar->isVisible() || !_avatar->isEnabled()
            || _avatar->parentWidget() != parentWidget()) {
            hide();
            return;
        }
        const auto avatar = _avatar->geometry();
        // At the normal 48x48 avatar in a 68px header, extend up by 8px
        // (leaving 2px above the cap), and pull it down 15px onto the circle.
        const int overhang = qMin(qRound(avatar.height() / 6.0),
                                 qMax(0, avatar.top() - parentWidget()->rect().top()));
        const int overlap = qRound(avatar.height() * 0.31);
        const QRect bounds(avatar.left(), avatar.top() - overhang,
                           avatar.width(), overhang + overlap);
        const auto placement = bounds.intersected(parentWidget()->rect());
        if (placement.width() < 12 || placement.height() < 8) {
            hide();
            return;
        }
        if (geometry() != placement || mask().isEmpty()) {
            setGeometry(placement);
            const auto scale = QTransform::fromScale(width() / ArtworkWidth,
                                                      height() / ArtworkHeight);
            const auto shape = scale.map(cap().united(brim()).united(pom()));
            // Include the antialiased edges while leaving transparent corners
            // click-through to the actual avatar or its parent.
            QPainterPathStroker fringe;
            fringe.setWidth(2.0);
            const auto hit = shape.united(fringe.createStroke(shape));
            setMask(QRegion(hit.toFillPolygon().toPolygon()).intersected(QRegion(rect())));
        }
        show();
        raise();
    }

    QPointer<QWidget> _avatar;
    bool _available = false;
    bool _running = true;
};

} // namespace MatterLeast::SeasonalSnow
