#include <algorithm>
#include <cmath>

#include <QBackingStore>
#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QGuiApplication>
#include <QPainter>
#include <QPaintEvent>
#include <QRegion>
#include <QPalette>
#include <QPointer>
#include <QHash>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <QWindow>

#include "SnowHat.h"
#include "SnowSeason.h"
#include "SnowSettings.h"
#include "SnowSprites.h"
#include "plugins/api/HeaderMenuInterface.h"
#include "plugins/api/MainWindowOverlayInterface.h"
#include "plugins/api/PluginInterface.h"
#include "plugins/api/ProfileAvatarOverlayInterface.h"
#include "plugins/api/PluginSettingsInterface.h"
#include "plugins/api/PluginSettingsAccessor.h"
#include "plugins/api/WindowVisibilityAccessor.h"
#include "plugins/api/WindowVisibilityAccessingHost.h"

namespace {

Q_LOGGING_CATEGORY(snowLog, "matterleast.seasonal.snow", QtWarningMsg)
Q_LOGGING_CATEGORY(snowPerfLog, "matterleast.seasonal.snow.perf", QtWarningMsg)
constexpr double Pi = 3.14159265358979323846;
using namespace MatterLeast::SeasonalSnow;
using MatterLeast::PluginApi::WindowVisibility;
using MatterLeast::PluginApi::WindowVisibilityAccessingHost;

bool seasonAvailable()
{
    return activeOn(QDate::currentDate())
        || qEnvironmentVariable("MATTERLEAST_SNOW_PREVIEW") == QLatin1String("1");
}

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
    // A Wayland subsurface with its own backing store keeps snow damage away
    // from the QWidget hierarchy. The widget remains the fallback renderer.
    class Surface final : public QWindow
    {
    public:
        Surface(QWindow* parent, SnowOverlay& overlay)
            : QWindow(parent), _overlay(overlay), _store(this)
        {
            setObjectName(QStringLiteral("seasonalSnowSurface"));
            setFlags(Qt::FramelessWindowHint | Qt::WindowTransparentForInput
                     | Qt::WindowDoesNotAcceptFocus);
            auto alphaFormat = format();
            alphaFormat.setAlphaBufferSize(8);
            setFormat(alphaFormat);
        }

        void render(QRegion dirty)
        {
            if (!isExposed() || size().isEmpty())
                return;
            const bool sizeChanged = _store.size() != size();
            if (sizeChanged)
                _store.resize(size());
            if (_overlay.syncSprites() || sizeChanged)
                dirty = QRect(QPoint(), size());

            _store.beginPaint(dirty);
            {
                QPainter painter(_store.paintDevice());
                // Clear old sprites in this surface's alpha buffer.
                painter.setCompositionMode(QPainter::CompositionMode_Source);
                for (const auto& part : dirty)
                    painter.fillRect(part, Qt::transparent);
                painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                painter.setClipRegion(dirty);
                _overlay.paintSprites(painter, dirty);
            }
            _store.endPaint();
            _store.flush(dirty);
        }

    protected:
        void exposeEvent(QExposeEvent*) override
        {
            render(QRect(QPoint(), size()));
        }

    private:
        SnowOverlay& _overlay;
        QBackingStore _store;
    };

public:
    explicit SnowOverlay(QWidget* host, int sizePercent, int intensityPercent,
                         int framesPerSecond, bool snowActive,
                         WindowVisibilityAccessingHost* visibilityHost)
        : QWidget(host)
        , _host(host)
        , _frameTimer(this)
        , _sizePercent(sizePercent)
        , _intensityPercent(intensityPercent)
        , _snowActive(snowActive)
    {
        setObjectName(QStringLiteral("seasonalSnowOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        // The fallback shares the main window's backing store. Qt must
        // repaint the background under the old positions before drawing snow.
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        hide();
        setGeometry(host->rect());
        setProperty("snowflakeSizePercent", _sizePercent);

        _frameTimer.setTimerType(Qt::PreciseTimer);
        setFrameRate(framesPerSecond);
        connect(&_frameTimer, &QTimer::timeout, this, &SnowOverlay::advance);

        const bool monitorEnabled = visibilityHost
            && qEnvironmentVariable("MATTERLEAST_SNOW_VISIBILITY") != QLatin1String("0");
        if (monitorEnabled) {
            visibilityHost->observeWindow(host, this, [this](WindowVisibility visibility) {
                _visibility = visibility;
                refreshVisibility();
            });
        }
        qCDebug(snowLog) << "Visibility monitor:" << monitorEnabled;
        host->installEventFilter(this);
        refreshVisibility();
    }

    ~SnowOverlay() override
    {
        _frameTimer.stop();
        if (_host) {
            _host->removeEventFilter(this);
        }
        delete _surface.data();
    }

    void setSnowActive(bool active)
    {
        if (_snowActive == active)
            return;
        _snowActive = active;
        refreshVisibility();
        if (!active)
            _sprites.clear();
    }

    void applySettings(int sizePercent, int intensityPercent, int framesPerSecond)
    {
        setFrameRate(framesPerSecond);
        if (_sizePercent == sizePercent && _intensityPercent == intensityPercent)
            return;
        _sizePercent = sizePercent;
        _intensityPercent = intensityPercent;
        setProperty("snowflakeSizePercent", _sizePercent);
        adjustPopulation();
        repaintSnow(rect());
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
            if (_surface)
                _surface->resize(size());
            else
                raise();
            break;
        case QEvent::Show:
        case QEvent::WindowStateChange:
        case QEvent::WinIdChange:
            // Inspect visibility and the native parent after Qt's transition.
            QTimer::singleShot(0, this, [this] { refreshVisibility(); });
            break;
        case QEvent::Hide:
            stopAnimation();
            delete _surface.data();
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

    void changeEvent(QEvent* event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange && _surface)
            _surface->render(rect());
    }

    void paintEvent(QPaintEvent* event) override
    {
        // A palette/DPR change can arrive on a partial paint; refresh the
        // remaining old sprite bounds once, not on every animation frame.
        if (syncSprites())
            update();

        QPainter painter(this);
        paintSprites(painter, event->region());
    }

private:
    void repaintSnow(const QRegion& dirty)
    {
        if (_surface)
            _surface->render(dirty);
        else
            update(dirty);
    }

    void paintSprites(QPainter& painter, const QRegion& dirty)
    {
        for (const Snowflake& flake : _flakes) {
            const auto target = spriteRect(flake);
            if (!dirty.intersects(target.toAlignedRect()))
                continue;
            painter.drawPixmap(target.topLeft(),
                               _sprites.frame(flake.sizeIndex, spriteAngle(flake.angle)));
        }
    }

    qreal spriteDpr() const
    {
        return _surface ? _surface->devicePixelRatio() : devicePixelRatioF();
    }

    bool syncSprites()
    {
        const bool dark = palette().color(QPalette::Window).lightness() < 130;
        const QColor frost = dark ? QColor(235, 245, 255, 90)
                                  : QColor(75, 100, 130, 66);
        return _sprites.configure(_sizePercent, spriteDpr(), frost);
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

    void setFrameRate(int framesPerSecond)
    {
        const int interval = qRound(1000.0 / framesPerSecond);
        if (_frameTimer.interval() == interval)
            return;
        _frameTimer.setInterval(interval);
        resetFrameStatistics();
    }

    void resetFrameStatistics()
    {
        _perfClock.invalidate();
        _perfFrames = 0;
        _perfDirtyPixels = 0;
    }

    void stopAnimation()
    {
        _frameTimer.stop();
        _clock.invalidate();
        resetFrameStatistics();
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
            // Restore the old position even when a flake disappears or wraps.
            dirty |= previous.toAlignedRect().intersected(rect());
            dirty |= next.toAlignedRect().intersected(rect());
        }
        if (spritesChanged)
            repaintSnow(rect());
        else if (!dirty.isEmpty())
            repaintSnow(dirty);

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
                    << "dpr:" << spriteDpr();
                _perfClock.restart();
                _perfFrames = 0;
                _perfDirtyPixels = 0;
            }
        }
    }

    void refreshVisibility()
    {
        const bool visible = _snowActive && _host && _host->isVisible()
            && !_host->isMinimized();
        if (!visible) {
            stopAnimation();
            delete _surface.data();
            if (isVisible())
                hide();
            return;
        }
        setGeometry(_host->rect());
        adjustPopulation();

        // Older Qt Wayland backends may ignore WindowTransparentForInput.
        const bool useSubsurface = QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            && QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
        QWindow* parent = useSubsurface ? _host->windowHandle() : nullptr;
        if (_surface && _surface->parent() != parent)
            delete _surface.data();
        if (parent) {
            if (isVisible())
                hide();
            if (!_surface) {
                _surface = new Surface(parent, *this);
                _surface->setGeometry(rect());
                _surface->show();
            }
        } else {
            if (!isVisible())
                show();
            raise();
        }

        if (_visibility == WindowVisibility::Occluded || _visibility == WindowVisibility::Hidden) {
            if (_frameTimer.isActive())
                qCDebug(snowLog) << "Frame timer paused by visibility monitor";
            stopAnimation();
            return;
        }
        if (!_frameTimer.isActive()) {
            _clock.start();
            _frameTimer.start();
            qCDebug(snowLog) << "Frame timer running";
        }
    }

    QPointer<QWidget> _host;
    QPointer<Surface> _surface;
    QTimer _frameTimer;
    QElapsedTimer _clock;
    QVector<Snowflake> _flakes;
    SnowSprites _sprites;
    int _sizePercent = MatterLeast::SeasonalSnow::DefaultSizePercent;
    int _intensityPercent = MatterLeast::SeasonalSnow::DefaultIntensityPercent;
    bool _snowActive = false;
    WindowVisibility _visibility = WindowVisibility::Unknown;
    QElapsedTimer _perfClock;
    qint64 _perfFrames = 0;
    qint64 _perfDirtyPixels = 0;
};

} // namespace

class SeasonalSnowPlugin final
    : public QObject
    , public MatterLeast::PluginApi::PluginInterface
    , public MatterLeast::PluginApi::MainWindowOverlayInterface
    , public MatterLeast::PluginApi::HeaderMenuInterface
    , public MatterLeast::PluginApi::ProfileAvatarOverlayInterface
    , public MatterLeast::PluginApi::PluginSettingsInterface
    , public MatterLeast::PluginApi::PluginSettingsAccessor
    , public MatterLeast::PluginApi::WindowVisibilityAccessor
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "SeasonalSnowPlugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface)
    Q_INTERFACES(MatterLeast::PluginApi::MainWindowOverlayInterface)
    Q_INTERFACES(MatterLeast::PluginApi::HeaderMenuInterface)
    Q_INTERFACES(MatterLeast::PluginApi::ProfileAvatarOverlayInterface)
    Q_INTERFACES(MatterLeast::PluginApi::PluginSettingsInterface)
    Q_INTERFACES(MatterLeast::PluginApi::PluginSettingsAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::WindowVisibilityAccessor)

public:
    SeasonalSnowPlugin()
        : _calendarTimer(this)
    {
        _calendarTimer.setObjectName(QStringLiteral("seasonalSnowCalendarTimer"));
        _calendarTimer.setSingleShot(true);
        connect(&_calendarTimer, &QTimer::timeout, this, &SeasonalSnowPlugin::refreshSeason);
    }

    void setWindowVisibilityAccessingHost(WindowVisibilityAccessingHost* host) override
    {
        _visibilityHost = host;
    }

    void setPluginSettingsAccessingHost(MatterLeast::PluginApi::PluginSettingsAccessingHost* host) override
    {
        _settingsHost = host;
    }

    QList<QVariantHash> headerMenuActions(const QVariantHash& context) const override
    {
        if (!_enabled || !seasonAvailable()
            || context.value(QStringLiteral("location")).toString() != QLatin1String("sidebar"))
            return {};
        const QVariantHash submenu{
            {QStringLiteral("id"), QStringLiteral("snow")},
            {QStringLiteral("text"), tr("Snow")},
            {QStringLiteral("exclusive"), true}
        };
        const auto action = [&submenu](const QString& id, const QString& text, bool checked) {
            return QVariantHash{
                {QStringLiteral("id"), id},
                {QStringLiteral("text"), text},
                {QStringLiteral("submenu"), submenu},
                {QStringLiteral("checkable"), true},
                {QStringLiteral("checked"), checked}
            };
        };
        return {
            action(QStringLiteral("snow.off"), tr("Off"), !_snowEnabled),
            action(QStringLiteral("snow.light"), tr("Light snow"),
                _snowEnabled && _sizePercent == DefaultSizePercent
                             && _intensityPercent == DefaultIntensityPercent),
            action(QStringLiteral("snow.heavy"), tr("Heavy snow"),
                _snowEnabled && _sizePercent == MaximumSizePercent
                             && _intensityPercent == MaximumIntensityPercent)
        };
    }

    void headerMenuActionTriggered(const QString& actionId,
                                   const QVariantHash& context, bool) override
    {
        if (headerMenuActions(context).isEmpty())
            return;
        if (actionId == QLatin1String("snow.off")) {
            _snowEnabled = false;
            refreshSeason();
        } else if (actionId == QLatin1String("snow.light")) {
            enablePreset(DefaultSizePercent, DefaultIntensityPercent);
        } else if (actionId == QLatin1String("snow.heavy")) {
            enablePreset(MaximumSizePercent, MaximumIntensityPercent);
        }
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
                {QStringLiteral("minimum"), MinimumSizePercent},
                {QStringLiteral("maximum"), MaximumSizePercent},
                {QStringLiteral("step"), 10},
                {QStringLiteral("suffix"), QStringLiteral("%")}
            },
            {
                {QStringLiteral("key"), QStringLiteral("intensityPercent")},
                {QStringLiteral("title"), tr("Snow intensity")},
                {QStringLiteral("description"), tr("Number of falling snowflakes relative to the original density.")},
                {QStringLiteral("type"), QStringLiteral("integer")},
                {QStringLiteral("default"), MatterLeast::SeasonalSnow::DefaultIntensityPercent},
                {QStringLiteral("minimum"), MinimumIntensityPercent},
                {QStringLiteral("maximum"), MaximumIntensityPercent},
                {QStringLiteral("step"), 25},
                {QStringLiteral("suffix"), QStringLiteral("%")}
            },
            {
                {QStringLiteral("key"), QStringLiteral("framesPerSecond")},
                {QStringLiteral("title"), tr("Frame rate")},
                {QStringLiteral("type"), QStringLiteral("integer")},
                {QStringLiteral("default"), DefaultFramesPerSecond},
                {QStringLiteral("minimum"), MinimumFramesPerSecond},
                {QStringLiteral("maximum"), MaximumFramesPerSecond},
                {QStringLiteral("step"), 5},
                {QStringLiteral("suffix"), QStringLiteral(" FPS")}
            }
        };
    }

    bool setSettingValue(const QString& key, const QVariant& value) override
    {
        if (value.userType() != QMetaType::Int) {
            return false;
        }
        const int setting = value.toInt();
        if (key == QLatin1String("sizePercent")) {
            if (setting < MinimumSizePercent || setting > MaximumSizePercent) return false;
            _sizePercent = setting;
        } else if (key == QLatin1String("intensityPercent")) {
            if (setting < MinimumIntensityPercent || setting > MaximumIntensityPercent) return false;
            _intensityPercent = setting;
        } else if (key == QLatin1String("framesPerSecond")) {
            if (setting < MinimumFramesPerSecond || setting > MaximumFramesPerSecond)
                return false;
            _framesPerSecond = setting;
        } else {
            return false;
        }
        for (const auto& overlay : _overlays) {
            if (overlay)
                overlay->applySettings(_sizePercent, _intensityPercent, _framesPerSecond);
        }
        return true;
    }

    bool enable() override
    {
        _enabled = true;
        _snowEnabled = true;
        refreshSeason();
        return true;
    }

    bool disable() override
    {
        // Do not unload a plugin library while one of its QWidget subclasses
        // or event filters still belongs to the application's widget tree.
        _enabled = false;
        _calendarTimer.stop();
        // The destruction callbacks remove entries from the live hat map.
        const auto hats = _hats;
        _hats.clear();
        for (const auto& hat : hats)
            delete hat.data();
        for (const auto& overlay : _overlays) delete overlay.data();
        _overlays.clear();
        return true;
    }

    void attachToMainWindow(QWidget* window) override
    {
        if (!_enabled || !window) {
            return;
        }
        if (_overlays.value(window)) return;
        refreshSeason();
        _overlays.insert(window,
            new SnowOverlay(window, _sizePercent, _intensityPercent, _framesPerSecond,
                            _seasonAvailable && _snowEnabled, _visibilityHost));
        connect(window, &QObject::destroyed, this, [this, window] {
            _overlays.remove(window);
        });
    }

    void attachToProfileAvatar(QWidget* avatar) override
    {
        if (!_enabled || !avatar || !avatar->parentWidget() || _hats.value(avatar))
            return;
        auto* hat = new SnowHat(*avatar);
        _hats.insert(avatar, hat);
        connect(hat, &QAbstractButton::clicked, this, &SeasonalSnowPlugin::toggleSnow);
        // The decoration is a sibling, not a child of its anchor. Destroy it
        // even if the host replaces just the avatar widget.
        connect(avatar, &QObject::destroyed, hat, [hat] { delete hat; });
        connect(hat, &QObject::destroyed, this, [this, avatar] { _hats.remove(avatar); });
        refreshSeason();
    }

private:
    QString snowActionText() const
    {
        return _snowEnabled ? tr("Turn off snow") : tr("Turn on snow");
    }

    void toggleSnow()
    {
        if (!_enabled || !seasonAvailable())
            return;
        if (_snowEnabled) {
            _snowEnabled = false;
            refreshSeason();
        } else {
            enablePreset(DefaultSizePercent, DefaultIntensityPercent);
        }
    }

    void enablePreset(int sizePercent, int intensityPercent)
    {
        const QVariantHash values{
            {QStringLiteral("sizePercent"), sizePercent},
            {QStringLiteral("intensityPercent"), intensityPercent}
        };
        if (_settingsHost) {
            if (!_settingsHost->setValues(values))
                return;
        } else {
            // Older hosts lack settings writeback. The effect can still be
            // used, but only the new host can persist its selected preset.
            for (auto value = values.cbegin(); value != values.cend(); ++value)
                setSettingValue(value.key(), value.value());
        }
        _snowEnabled = true;
        refreshSeason();
    }

    void refreshSeason()
    {
        if (!_enabled)
            return;
        // One local-calendar timer owns both presentation states, independent
        // of the number of windows and whether the animation is paused.
        _seasonAvailable = seasonAvailable();
        for (const auto& overlay : _overlays) {
            if (overlay)
                overlay->setSnowActive(_seasonAvailable && _snowEnabled);
        }
        for (const auto& hat : _hats) {
            if (hat)
                hat->setSeasonState(_seasonAvailable, _snowEnabled, snowActionText());
        }
        _calendarTimer.start(untilNextLocalMidnight(QDateTime::currentDateTime()));
    }

    QTimer _calendarTimer;
    QHash<QWidget*, QPointer<SnowHat>> _hats;
    QHash<QWidget*, QPointer<SnowOverlay>> _overlays;
    WindowVisibilityAccessingHost* _visibilityHost = nullptr;
    MatterLeast::PluginApi::PluginSettingsAccessingHost* _settingsHost = nullptr;
    int _sizePercent = MatterLeast::SeasonalSnow::DefaultSizePercent;
    int _intensityPercent = MatterLeast::SeasonalSnow::DefaultIntensityPercent;
    int _framesPerSecond = DefaultFramesPerSecond;
    bool _enabled = false;
    bool _snowEnabled = true;
    bool _seasonAvailable = false;
};

#include "SeasonalSnowPlugin.moc"
