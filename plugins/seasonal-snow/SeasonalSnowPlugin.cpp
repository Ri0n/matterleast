#include <algorithm>
#include <cmath>

#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QRegion>
#include <QPalette>
#include <QPointer>
#include <QHash>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include "SnowSeason.h"
#include "SnowSettings.h"
#include "SnowSprites.h"
#include "plugins/api/MainWindowOverlayInterface.h"
#include "plugins/api/PluginInterface.h"
#include "plugins/api/PluginSettingsInterface.h"
#include "plugins/api/WindowVisibilityAccessor.h"
#include "plugins/api/WindowVisibilityAccessingHost.h"

namespace {

Q_LOGGING_CATEGORY(snowLog, "matterleast.seasonal.snow", QtWarningMsg)
Q_LOGGING_CATEGORY(snowPerfLog, "matterleast.seasonal.snow.perf", QtWarningMsg)
constexpr int FrameIntervalMs = 33;
constexpr double Pi = 3.14159265358979323846;
using namespace MatterLeast::SeasonalSnow;
using MatterLeast::PluginApi::WindowVisibility;
using MatterLeast::PluginApi::WindowVisibilityAccessingHost;

double randomBetween(double lower, double upper)
{
    return lower + (upper - lower) * QRandomGenerator::global()->generateDouble();
}

struct Snowflake {
    double baseX = 0;
    double y = 0;
    int sizeIndex = 0;
    double x = 0;
    double speed = 0;
    double angle = 0;
    double spin = 0;
    double sway = 0;
    double phase = 0;
    double phaseSpeed = 0;
};

class SnowOverlay final : public QWidget
{
public:
    explicit SnowOverlay(QWidget* host, int sizePercent, int intensityPercent,
                         WindowVisibilityAccessingHost* visibilityHost)
        : QWidget(host)
        , _host(host)
        , _calendarTimer(this)
        , _frameTimer(this)
        , _sizePercent(sizePercent)
        , _intensityPercent(intensityPercent)
    {
        setObjectName(QStringLiteral("seasonalSnowOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        // This is a child QWidget sharing the main window's backing store,
        // not a translucent top-level window. Let Qt propagate and repaint
        // the content behind us; suppressing the system background would
        // leave transparent clears as black on opaque native windows.
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(host->rect());
        setProperty("snowflakeSizePercent", _sizePercent);

        _calendarTimer.setSingleShot(true);
        connect(&_calendarTimer, &QTimer::timeout, this, [this] {
            refreshSeason();
        });
        _frameTimer.setInterval(FrameIntervalMs);
        _frameTimer.setTimerType(Qt::PreciseTimer);
        _frameTimer.setSingleShot(true);
        connect(&_frameTimer, &QTimer::timeout, this, [this] {
            if (!_animationRunning)
                return;
            if (_frameHost && _host) {
                _awaitingFrame = true;
                if (_frameHost->requestFrame(_host))
                    return; // No periodic wakeups while the compositor stalls.
                _awaitingFrame = false;
            }
            renderNextFrame();
        });

        // Process-local A/B controls, no persistent user preference.
        if (visibilityHost && qEnvironmentVariable("MATTERLEAST_SNOW_VISIBILITY") != QLatin1String("0")) {
            if (qEnvironmentVariable("MATTERLEAST_SNOW_PACING") != QLatin1String("timer")
                && visibilityHost->observeFrames(host, this, [this] {
                    if (!_awaitingFrame || !_animationRunning)
                        return;
                    _awaitingFrame = false;
                    renderNextFrame();
                }))
                _frameHost = visibilityHost;
            visibilityHost->observeWindow(host, this, [this](WindowVisibility visibility) {
                _visibility = visibility;
                refreshVisibility();
            });
        }
        qCDebug(snowLog) << "Pacing:" << (_frameHost ? "compositor" : "timer")
                         << "visibility monitor:" << (visibilityHost
                             && qEnvironmentVariable("MATTERLEAST_SNOW_VISIBILITY") != QLatin1String("0"));
        host->installEventFilter(this);
        refreshSeason();
    }

    ~SnowOverlay() override
    {
        _calendarTimer.stop();
        _frameTimer.stop();
        if (_host) {
            _host->removeEventFilter(this);
        }
    }

    void applySettings(int sizePercent, int intensityPercent)
    {
        _sizePercent = sizePercent;
        _intensityPercent = intensityPercent;
        setProperty("snowflakeSizePercent", _sizePercent);
        adjustPopulation();
        update();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != _host || !event) {
            return QWidget::eventFilter(watched, event);
        }

        switch (event->type()) {
        case QEvent::Resize:
            setGeometry(_host->rect());
            adjustPopulation();
            raise();
            break;
        case QEvent::Show:
        case QEvent::WindowStateChange:
            // Changes of visibility and minimize state must not keep an
            // animation timer alive when there is nothing to paint.
            QTimer::singleShot(0, this, [this] { refreshVisibility(); });
            break;
        case QEvent::Hide:
            stopAnimation();
            break;
        default:
            break;
        }
        return false;
    }

    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        adjustPopulation();
        refreshVisibility();
    }

    void hideEvent(QHideEvent* event) override
    {
        QWidget::hideEvent(event);
        stopAnimation();
    }

    void paintEvent(QPaintEvent* event) override
    {
        // A palette/DPR change can arrive on a partial paint; refresh the
        // remaining old sprite bounds once, not on every animation frame.
        if (syncSprites())
            update();

        QPainter painter(this);
        // Preserve normal child-widget background propagation. Never clear
        // alpha in the shared backing store or suppress its background.
        for (const Snowflake& flake : _flakes) {
            const auto target = spriteRect(flake);
            if (!event->region().intersects(target.toAlignedRect()))
                continue;
            painter.drawPixmap(target.topLeft(),
                               _sprites.frame(flake.sizeIndex, spriteAngle(flake.angle)));
        }
    }

private:
    bool syncSprites()
    {
        const bool dark = palette().color(QPalette::Window).lightness() < 130;
        const QColor frost = dark ? QColor(235, 245, 255, 90)
                                  : QColor(75, 100, 130, 66);
        return _sprites.configure(_sizePercent, devicePixelRatioF(), frost);
    }

    QRectF spriteRect(const Snowflake& flake) const
    {
        return _sprites.rect(flake.sizeIndex, QPointF(flake.x, flake.y));
    }

    Snowflake createFlake(bool aboveViewport) const
    {
        Snowflake flake;
        flake.baseX = randomBetween(0, std::max(1, width()));
        flake.sizeIndex = QRandomGenerator::global()->bounded(SpriteSizeCount);
        flake.y = aboveViewport
            ? randomBetween(-80.0, -baseRadius(flake.sizeIndex) * radiusScale(_sizePercent))
            : randomBetween(0, std::max(1, height()));
        flake.speed = randomBetween(18.0, 34.0); // pixels per second
        flake.angle = randomBetween(0.0, 60.0);
        flake.spin = randomBetween(8.0, 22.0)
            * (randomBetween(0, 1) < 0.5 ? -1.0 : 1.0); // degrees/s
        flake.sway = randomBetween(3.0, 11.0);
        flake.phase = randomBetween(0, 2.0 * Pi);
        flake.phaseSpeed = randomBetween(0.35, 0.9);
        flake.x = flake.baseX + flake.sway * std::sin(flake.phase);
        return flake;
    }

    void adjustPopulation()
    {
        if (width() <= 0 || height() <= 0) {
            return;
        }
        const int desired = MatterLeast::SeasonalSnow::flakeCountForArea(
            width(), height(), _intensityPercent);
        while (static_cast<int>(_flakes.size()) < desired) {
            _flakes.push_back(createFlake(false));
        }
        if (static_cast<int>(_flakes.size()) > desired) {
            _flakes.resize(desired);
        }
        setProperty("snowflakeCount", desired);
    }

    void stopAnimation()
    {
        _animationRunning = false;
        _awaitingFrame = false;
        _frameTimer.stop();
        _clock.invalidate();
        _perfClock.invalidate();
        _perfFrames = 0;
        _perfDirtyPixels = 0;
    }

    void renderNextFrame()
    {
        advance();
        if (_animationRunning)
            _frameTimer.start();
    }

    void advance()
    {
        const qint64 elapsed = _clock.isValid() ? _clock.restart() : 0;
        if (!_clock.isValid()) {
            _clock.start();
        }
        const double seconds = std::min(0.1, elapsed / 1000.0);
        const bool spritesChanged = syncSprites();
        QRegion dirty;
        for (Snowflake& flake : _flakes) {
            const auto previous = spriteRect(flake);
            const int previousAngle = spriteAngle(flake.angle);
            const int previousSize = flake.sizeIndex;
            flake.y += flake.speed * seconds;
            flake.angle += flake.spin * seconds;
            if (flake.angle >= 60.0)
                flake.angle -= 60.0;
            else if (flake.angle < 0.0)
                flake.angle += 60.0;
            flake.phase += flake.phaseSpeed * seconds;
            flake.x = flake.baseX + flake.sway * std::sin(flake.phase);
            if (flake.y > height() + baseRadius(flake.sizeIndex)
                * radiusScale(_sizePercent) * 2) {
                flake = createFlake(true);
            }

            const auto next = spriteRect(flake);
            if (previous == next && previousSize == flake.sizeIndex
                && previousAngle == spriteAngle(flake.angle))
                continue;
            // Invalidate both positions, including disappearance/wrap, so Qt
            // restores the widgets behind the old sprite without repainting
            // the whole chat window. Keep separate rectangles, not their
            // potentially window-sized bounding rectangle.
            dirty |= previous.toAlignedRect().intersected(rect());
            dirty |= next.toAlignedRect().intersected(rect());
        }
        if (spritesChanged)
            update();
        else if (!dirty.isEmpty())
            update(dirty);

        if (snowPerfLog().isDebugEnabled()) {
            if (!_perfClock.isValid())
                _perfClock.start();
            ++_perfFrames;
            if (spritesChanged)
                _perfDirtyPixels += qint64(width()) * height();
            else
                for (const auto& part : dirty)
                    _perfDirtyPixels += qint64(part.width()) * part.height();
            const auto ms = _perfClock.elapsed();
            if (ms >= 5000) {
                const auto full = qint64(width()) * height();
                qCDebug(snowPerfLog) << "fps:" << 1000.0 * _perfFrames / ms
                    << "flakes:" << _flakes.size()
                    << "mean dirty %:" << (full ? 100.0 * _perfDirtyPixels / (_perfFrames * full) : 0.0)
                    << "dpr:" << devicePixelRatioF();
                _perfClock.restart();
                _perfFrames = 0;
                _perfDirtyPixels = 0;
            }
        }
    }

    void refreshSeason()
    {
        // Preview is intentionally opt-in for QA outside the holiday period.
        // It does not affect ordinary users or any persisted preferences.
        _inSeason = MatterLeast::SeasonalSnow::activeOn(QDate::currentDate())
            || qEnvironmentVariable("MATTERLEAST_SNOW_PREVIEW") == QLatin1String("1");
        if (!_inSeason)
            _sprites.clear();
        _calendarTimer.start(MatterLeast::SeasonalSnow::untilNextLocalMidnight(
            QDateTime::currentDateTime()));
        refreshVisibility();
    }

    void refreshVisibility()
    {
        const bool visible = _inSeason && _host && _host->isVisible()
            && !_host->isMinimized();
        if (!visible) {
            if (isVisible()) hide();
            stopAnimation();
            return;
        }
        setGeometry(_host->rect());
        adjustPopulation();
        if (!isVisible()) show();
        raise();
        if (_visibility == WindowVisibility::Occluded || _visibility == WindowVisibility::Hidden) {
            if (_animationRunning)
                qCDebug(snowLog) << "Frame timer paused by visibility monitor";
            stopAnimation();
            return;
        }
        if (!_animationRunning) {
            _animationRunning = true;
            _clock.start();
            _frameTimer.start();
            qCDebug(snowLog) << "Frame timer running";
        }
    }

    QPointer<QWidget> _host;
    QTimer _calendarTimer;
    QTimer _frameTimer;
    QElapsedTimer _clock;
    QVector<Snowflake> _flakes;
    SnowSprites _sprites;
    int _sizePercent = MatterLeast::SeasonalSnow::DefaultSizePercent;
    int _intensityPercent = MatterLeast::SeasonalSnow::DefaultIntensityPercent;
    bool _inSeason = false;
    WindowVisibility _visibility = WindowVisibility::Unknown;
    WindowVisibilityAccessingHost* _frameHost = nullptr;
    bool _animationRunning = false;
    bool _awaitingFrame = false;
    QElapsedTimer _perfClock;
    qint64 _perfFrames = 0;
    qint64 _perfDirtyPixels = 0;
};

} // namespace

class SeasonalSnowPlugin final
    : public QObject
    , public MatterLeast::PluginApi::PluginInterface
    , public MatterLeast::PluginApi::MainWindowOverlayInterface
    , public MatterLeast::PluginApi::PluginSettingsInterface
    , public MatterLeast::PluginApi::WindowVisibilityAccessor
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "SeasonalSnowPlugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface)
    Q_INTERFACES(MatterLeast::PluginApi::MainWindowOverlayInterface)
    Q_INTERFACES(MatterLeast::PluginApi::PluginSettingsInterface)
    Q_INTERFACES(MatterLeast::PluginApi::WindowVisibilityAccessor)

public:
    void setWindowVisibilityAccessingHost(WindowVisibilityAccessingHost* host) override
    {
        _visibilityHost = host;
    }

    QList<QVariantHash> settingDescriptors() const override
    {
        return {
            {
                {QStringLiteral("key"), QStringLiteral("sizePercent")},
                {QStringLiteral("title"), tr("Snowflake size")},
                {QStringLiteral("description"), tr("Relative to the original snowflake size.")},
                {QStringLiteral("type"), QStringLiteral("integer")},
                {QStringLiteral("default"), MatterLeast::SeasonalSnow::DefaultSizePercent},
                {QStringLiteral("minimum"), 50},
                {QStringLiteral("maximum"), 300},
                {QStringLiteral("step"), 10},
                {QStringLiteral("suffix"), QStringLiteral("%")}
            },
            {
                {QStringLiteral("key"), QStringLiteral("intensityPercent")},
                {QStringLiteral("title"), tr("Snow intensity")},
                {QStringLiteral("description"), tr("Number of falling snowflakes relative to the original density.")},
                {QStringLiteral("type"), QStringLiteral("integer")},
                {QStringLiteral("default"), MatterLeast::SeasonalSnow::DefaultIntensityPercent},
                {QStringLiteral("minimum"), 25},
                {QStringLiteral("maximum"), 250},
                {QStringLiteral("step"), 25},
                {QStringLiteral("suffix"), QStringLiteral("%")}
            }
        };
    }

    bool setSettingValue(const QString& key, const QVariant& value) override
    {
        if (value.userType() != QMetaType::Int) {
            return false;
        }
        const int percent = value.toInt();
        if (key == QLatin1String("sizePercent")) {
            if (percent < 50 || percent > 300) return false;
            _sizePercent = percent;
        } else if (key == QLatin1String("intensityPercent")) {
            if (percent < 25 || percent > 250) return false;
            _intensityPercent = percent;
        } else {
            return false;
        }
        for (const auto& overlay : _overlays) {
            if (overlay) overlay->applySettings(_sizePercent, _intensityPercent);
        }
        return true;
    }

    bool enable() override
    {
        _enabled = true;
        return true;
    }

    bool disable() override
    {
        // Do not unload a plugin library while one of its QWidget subclasses
        // or event filters still belongs to the application's widget tree.
        for (const auto& overlay : _overlays) delete overlay.data();
        _overlays.clear();
        _enabled = false;
        return true;
    }

    void attachToMainWindow(QWidget* window) override
    {
        if (!_enabled || !window) {
            return;
        }
        if (_overlays.value(window)) return;
        _overlays.insert(window,
            new SnowOverlay(window, _sizePercent, _intensityPercent, _visibilityHost));
        connect(window, &QObject::destroyed, this, [this, window] {
            _overlays.remove(window);
        });
    }

private:
    QHash<QWidget*, QPointer<SnowOverlay>> _overlays;
    WindowVisibilityAccessingHost* _visibilityHost = nullptr;
    int _sizePercent = MatterLeast::SeasonalSnow::DefaultSizePercent;
    int _intensityPercent = MatterLeast::SeasonalSnow::DefaultIntensityPercent;
    bool _enabled = false;
};

#include "SeasonalSnowPlugin.moc"
