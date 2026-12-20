#include <QtTest/QtTest>
#include <memory>

#include <QDate>
#include <QImage>
#include <QLibrary>
#include <QPluginLoader>
#include <QPalette>
#include <QPaintEvent>
#include <QTimer>
#include <QAbstractButton>
#include <QPushButton>
#include <QPointer>
#include "ui/WindowVisibilityMonitor.h"
#include "plugins/api/WindowVisibilityAccessor.h"
#include <QWidget>
#include <QWindow>
#include <QTimeZone>

#include "plugins/api/HeaderMenuInterface.h"
#include "plugins/api/MainWindowOverlayInterface.h"
#include "plugins/api/PluginInterface.h"
#include "plugins/api/ProfileAvatarOverlayInterface.h"
#include "plugins/api/PluginSettingsInterface.h"
#include "plugins/api/PluginSettingsAccessor.h"
#include "plugins/seasonal-snow/SnowSeason.h"
#include "plugins/seasonal-snow/SnowSettings.h"
#include "plugins/seasonal-snow/SnowSprites.h"

namespace {

// Inspect actual animation invalidation, not an independently implemented
// approximation of the dirty area. Ignore the initial full paint.
class SnowPaintProbe final : public QObject
{
public:
    bool sawPartialFrame = false;

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Paint) {
            const auto* widget = static_cast<QWidget*>(object);
            const auto* paint = static_cast<QPaintEvent*>(event);
            qint64 area = 0;
            for (const auto& rect : paint->region())
                area += qint64(rect.width()) * rect.height();
            const qint64 full = qint64(widget->width()) * widget->height();
            sawPartialFrame |= area > 0 && area < full / 4;
        }
        return false;
    }
};

} // namespace

class FakeVisibilityHost final : public QObject,
    public MatterLeast::PluginApi::WindowVisibilityAccessingHost
{
    Q_OBJECT
public:
    using Visibility = MatterLeast::PluginApi::WindowVisibility;
    QMetaObject::Connection observeWindow(QWidget*, QObject* context, Observer observer) override
    {
        auto connection = connect(this, &FakeVisibilityHost::changed, context, observer,
                                  Qt::DirectConnection);
        observer(Visibility::Visible);
        return connection;
    }
signals:
    void changed(Visibility visibility);
};

class FakeSettingsHost final : public MatterLeast::PluginApi::PluginSettingsAccessingHost
{
public:
    explicit FakeSettingsHost(MatterLeast::PluginApi::PluginSettingsInterface& settings)
        : settings_(settings) {}
    bool setValues(const QVariantHash& values) override
    {
        if (!accept)
            return false;
        for (auto it = values.cbegin(); it != values.cend(); ++it)
            if (!settings_.setSettingValue(it.key(), it.value()))
                return false;
        persisted = values;
        ++writes;
        return true;
    }
    bool accept = true;
    QVariantHash persisted;
    int writes = 0;
private:
    MatterLeast::PluginApi::PluginSettingsInterface& settings_;
};

class SeasonalSnowTest final : public QObject
{
    Q_OBJECT

private slots:
    void activatesOnlyDuringHolidaySeason()
    {
        using MatterLeast::SeasonalSnow::activeOn;
        QVERIFY(!activeOn(QDate(2026, 12, 23)));
        QVERIFY(activeOn(QDate(2026, 12, 24)));
        QVERIFY(activeOn(QDate(2026, 12, 31)));
        QVERIFY(activeOn(QDate(2027, 1, 1)));
        QVERIFY(activeOn(QDate(2027, 1, 7)));
        QVERIFY(!activeOn(QDate(2027, 1, 8)));
        QVERIFY(!activeOn(QDate(2026, 10, 14)));
        QVERIFY(!activeOn(QDate()));
    }

    void schedulesDailyLocalDateCheck()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const QDateTime now(QDate(2026, 12, 24), QTime(11, 30),
                            QTimeZone::systemTimeZone());
#else
        const QDateTime now(QDate(2026, 12, 24), QTime(11, 30),
                            Qt::LocalTime);
#endif
        const int remaining =
            MatterLeast::SeasonalSnow::untilNextLocalMidnight(now);
        QVERIFY(remaining > 11 * 3600 * 1000);
        QVERIFY(remaining <= 13 * 3600 * 1000);
    }

    void snowSettingsScaleSizeAndPopulation()
    {
        using namespace MatterLeast::SeasonalSnow;
        QCOMPARE(DefaultSizePercent, 150);
        QCOMPARE(DefaultIntensityPercent, 100);
        QCOMPARE(radiusScale(DefaultSizePercent), 1.5);
        QCOMPARE(flakeCountForArea(800, 600, 100), 9);
        QCOMPARE(flakeCountForArea(800, 600, 200), 18);
        QCOMPARE(flakeCountForArea(800, 600, 25), 2);
        QCOMPARE(flakeCountForArea(0, 600, 250), 0);
    }

    void spritesRepeatAndReuseExactlyOneRotationSector()
    {
        using namespace MatterLeast::SeasonalSnow;
        QCOMPARE(SpriteSizeCount, 3);
        QCOMPARE(SpriteAngleCount, 60);
        QCOMPARE(spriteAngle(0), 0);
        QCOMPARE(spriteAngle(59.6), 0);
        QCOMPARE(spriteAngle(-1), 59);
        for (int angle = 0; angle < SpriteAngleCount; ++angle) {
            QCOMPARE(spriteAngle(angle + 60), angle);
            QCOMPARE(spriteAngle(angle - 360), angle);
        }

        SnowSprites sprites;
        const QColor frost(235, 245, 255, 90);
        QVERIFY(sprites.configure(150, 1.0, frost));
        QVERIFY(!sprites.configure(150, 1.0, frost));
        QSize previousSize;
        for (int size = 0; size < SpriteSizeCount; ++size) {
            const auto& first = sprites.frame(size, 0);
            QVERIFY(!first.isNull());
            if (size > 0)
                QVERIFY(first.width() > previousSize.width());
            previousSize = first.size();
            const auto key = first.cacheKey();
            QCOMPARE(sprites.frame(size, spriteAngle(60)).cacheKey(), key);
            for (int angle = 0; angle < SpriteAngleCount; ++angle) {
                const auto& frame = sprites.frame(size, angle);
                QCOMPARE(frame.size(), previousSize);
                QCOMPARE(sprites.frame(size, angle).cacheKey(), frame.cacheKey());
                const auto image = frame.toImage();
                // Every edge remains transparent at every rotation.
                for (int x = 0; x < image.width(); ++x) {
                    QCOMPARE(image.pixelColor(x, 0).alpha(), 0);
                    QCOMPARE(image.pixelColor(x, image.height() - 1).alpha(), 0);
                }
                for (int y = 0; y < image.height(); ++y) {
                    QCOMPARE(image.pixelColor(0, y).alpha(), 0);
                    QCOMPARE(image.pixelColor(image.width() - 1, y).alpha(), 0);
                }
            }
        }
        const auto oldKey = sprites.frame(2, 0).cacheKey();
        QVERIFY(sprites.configure(150, 1.5, frost));
        const auto& hiDpi = sprites.frame(2, 0);
        QCOMPARE(hiDpi.devicePixelRatioF(), qreal(1.5));
        QVERIFY(hiDpi.cacheKey() != oldKey);
        const auto target = sprites.rect(2, QPointF(10.2, 20.1));
        QCOMPARE(qRound(target.width() * 1.5), hiDpi.width());
        QCOMPARE(qRound(target.height() * 1.5), hiDpi.height());
        QVERIFY(qAbs(target.x() * 1.5 - qRound(target.x() * 1.5)) < 0.0001);
        QVERIFY(qAbs(target.y() * 1.5 - qRound(target.y() * 1.5)) < 0.0001);
        const auto hiDpiKey = hiDpi.cacheKey();
        QVERIFY(sprites.configure(150, 1.5, QColor(75, 100, 130, 66)));
        QVERIFY(sprites.frame(2, 0).cacheKey() != hiDpiKey);
        const auto previousWidth = sprites.frame(2, 0).width();
        QVERIFY(sprites.configure(300, 1.5, frost));
        QVERIFY(sprites.frame(2, 0).width() > previousWidth);
    }

    void sharedVisibilityMonitorTracksWindowWithoutPolling()
    {
        using Mattermost::WindowVisibilityMonitor;
        using MatterLeast::PluginApi::WindowVisibility;
        QWidget window;
        auto& monitor = WindowVisibilityMonitor::forWindow(window);
        QCOMPARE(&monitor, &WindowVisibilityMonitor::forWindow(window));
        WindowVisibility current = WindowVisibility::Unknown;
        auto observer = std::make_unique<QObject>();
        int changes = 0;
        monitor.observe(observer.get(), [&](WindowVisibility visibility) {
            current = visibility;
            ++changes;
        });
        QCOMPARE(current, WindowVisibility::Hidden);
        window.show();
        QTRY_COMPARE(current, WindowVisibility::Visible);
        window.hide();
        QTRY_COMPARE(current, WindowVisibility::Hidden);
        observer.reset();
        const int before = changes;
        window.show();
        QTRY_COMPARE(monitor.visibility(), WindowVisibility::Visible);
        QCOMPARE(changes, before);
    }

    void overlayStaysClickThroughAndCanBeUnloaded()
    {
        const QString path =
            qEnvironmentVariable("MATTERLEAST_SNOW_TEST_PLUGIN_PATH");
        QVERIFY2(!path.isEmpty(), "Missing snow plugin test path");

        qputenv("MATTERLEAST_SNOW_PREVIEW", "1");
        QPluginLoader loader(path);
        loader.setLoadHints(loader.loadHints() & ~QLibrary::PreventUnloadHint);
        QObject* object = loader.instance();
        QVERIFY2(object, qPrintable(loader.errorString()));

        auto* plugin = qobject_cast<
            MatterLeast::PluginApi::PluginInterface*>(object);
        auto* overlayExtension = qobject_cast<
            MatterLeast::PluginApi::MainWindowOverlayInterface*>(object);
        auto* settings = qobject_cast<
            MatterLeast::PluginApi::PluginSettingsInterface*>(object);
        auto* menu = qobject_cast<MatterLeast::PluginApi::HeaderMenuInterface*>(object);
        auto* avatarExtension = qobject_cast<MatterLeast::PluginApi::ProfileAvatarOverlayInterface*>(object);
        QVERIFY(avatarExtension);
        QVERIFY(plugin);
        QVERIFY(overlayExtension);
        QVERIFY(settings);
        QVERIFY(menu);
        const QVariantHash sidebar{{QStringLiteral("location"), QStringLiteral("sidebar")}};
        const QVariantHash chat{{QStringLiteral("location"), QStringLiteral("chat")}};
        const QVariantHash thread{{QStringLiteral("location"), QStringLiteral("thread")}};
        const auto off = QStringLiteral("snow.off");
        const auto light = QStringLiteral("snow.light");
        const auto heavy = QStringLiteral("snow.heavy");
        const auto checkedAction = [&] {
            QStringList checked;
            for (const auto& action : menu->headerMenuActions(sidebar))
                if (action.value(QStringLiteral("checked")).toBool())
                    checked.append(action.value(QStringLiteral("id")).toString());
            return checked;
        };
        FakeSettingsHost settingsHost(*settings);
        auto* settingsAccessor = qobject_cast<MatterLeast::PluginApi::PluginSettingsAccessor*>(object);
        QVERIFY(settingsAccessor);
        settingsAccessor->setPluginSettingsAccessingHost(&settingsHost);
        QVERIFY(menu->headerMenuActions(sidebar).isEmpty()); // Not enabled.
        FakeVisibilityHost visibilityHost;
        auto* visibilityAccessor = qobject_cast<MatterLeast::PluginApi::WindowVisibilityAccessor*>(object);
        QVERIFY(visibilityAccessor);
        visibilityAccessor->setWindowVisibilityAccessingHost(&visibilityHost);
        const auto descriptors = settings->settingDescriptors();
        QCOMPARE(descriptors.size(), 3);
        QCOMPARE(descriptors.at(0).value(QStringLiteral("key")).toString(),
                 QStringLiteral("sizePercent"));
        QCOMPARE(descriptors.at(0).value(QStringLiteral("default")).toInt(), 150);
        QCOMPARE(descriptors.at(1).value(QStringLiteral("key")).toString(),
                 QStringLiteral("intensityPercent"));
        QCOMPARE(descriptors.at(1).value(QStringLiteral("default")).toInt(), 100);
        const auto frameRateKey = QStringLiteral("framesPerSecond");
        QCOMPARE(descriptors.at(2).value(QStringLiteral("key")).toString(), frameRateKey);
        QCOMPARE(descriptors.at(2).value(QStringLiteral("default")).toInt(), 15);
        QCOMPARE(descriptors.at(2).value(QStringLiteral("minimum")).toInt(), 15);
        QCOMPARE(descriptors.at(2).value(QStringLiteral("maximum")).toInt(), 30);
        QVERIFY(plugin->enable());
        QVERIFY(menu->headerMenuActions(chat).isEmpty());
        QVERIFY(menu->headerMenuActions(thread).isEmpty());
        const auto initialActions = menu->headerMenuActions(sidebar);
        QCOMPARE(initialActions.size(), 3);
        QCOMPARE(initialActions.first().value(QStringLiteral("id")).toString(), off);
        QCOMPARE(initialActions.at(1).value(QStringLiteral("text")).toString(), QStringLiteral("Light snow"));
        QCOMPARE(initialActions.at(2).value(QStringLiteral("text")).toString(), QStringLiteral("Heavy snow"));
        for (const auto& action : initialActions) {
            const auto submenu = action.value(QStringLiteral("submenu")).toHash();
            QCOMPARE(submenu.value(QStringLiteral("text")).toString(), QStringLiteral("Snow"));
            QVERIFY(submenu.value(QStringLiteral("exclusive")).toBool());
            QVERIFY(action.value(QStringLiteral("checkable")).toBool());
        }
        QCOMPARE(checkedAction(), QStringList{light});

        // Preview is the only way the menu is available outside the season.
        qunsetenv("MATTERLEAST_SNOW_PREVIEW");
        QCOMPARE(!menu->headerMenuActions(sidebar).isEmpty(),
                 MatterLeast::SeasonalSnow::activeOn(QDate::currentDate()));
        qputenv("MATTERLEAST_SNOW_PREVIEW", "1");

        QWidget mainWindow;
        mainWindow.resize(800, 600);
        QPalette windowPalette = mainWindow.palette();
        windowPalette.setColor(QPalette::Window, QColor(31, 122, 79));
        mainWindow.setPalette(windowPalette);
        mainWindow.setAutoFillBackground(true);

        // Model the real 68px sidebar header and 48px own-profile avatar.
        QWidget header(&mainWindow);
        header.setGeometry(0, 0, 280, 68);
        QPushButton avatar(QStringLiteral("A"), &header);
        avatar.setGeometry(6, 10, 48, 48);
        avatar.show();
        header.show();

        // Two different surfaces emulate a styled chat panel over a window
        // background. The overlay must not obscure either sibling content.
        QWidget chatPanel(&mainWindow);
        chatPanel.setGeometry(80, 75, 630, 435);
        QPalette panelPalette = chatPanel.palette();
        panelPalette.setColor(QPalette::Window, QColor(57, 85, 168));
        chatPanel.setPalette(panelPalette);
        chatPanel.setAutoFillBackground(true);
        chatPanel.show();
        mainWindow.show();
        const QImage beforeSnow = mainWindow.grab().toImage().convertToFormat(
            QImage::Format_RGB32);
        QVERIFY(!beforeSnow.isNull());

        overlayExtension->attachToMainWindow(&mainWindow);
        avatarExtension->attachToProfileAvatar(&avatar);
        avatarExtension->attachToProfileAvatar(&avatar); // Idempotent.
        auto* hat = header.findChild<QAbstractButton*>(QStringLiteral("seasonalSnowHat"));
        QVERIFY(hat);
        QTRY_VERIFY(hat->isVisible());
        QCOMPARE(header.findChildren<QAbstractButton*>(QStringLiteral("seasonalSnowHat")).size(), 1);
        QCOMPARE(header.height(), 68);
        QCOMPARE(avatar.geometry(), QRect(6, 10, 48, 48));
        QCOMPARE(hat->geometry(), QRect(0, 0, 70, 29));
        const auto overhang = [&avatar] {
            return avatar.property(MatterLeast::PluginApi::ProfileAvatarRightOverhangProperty)
                .toMap().value(QStringLiteral("io.github.Ri0n.MatterLeast.SeasonalSnow")).toInt();
        };
        QCOMPARE(overhang(), 16);
        QVERIFY(header.rect().contains(hat->geometry()));
        QVERIFY(!hat->mask().isEmpty());
        QCOMPARE(header.childAt(avatar.geometry().center()), static_cast<QWidget*>(&avatar));
        QCOMPARE(header.childAt(avatar.geometry().bottomRight()), static_cast<QWidget*>(&avatar));
        // The mask follows the full-width brim and the pom-pom outside
        // the circle, with transparent corners and no fabric beneath it.
        const auto hatHit = hat->geometry().topLeft() + QPoint(23, 7);
        QCOMPARE(header.childAt(QPoint(9, 22)), static_cast<QWidget*>(hat));
        QCOMPARE(header.childAt(QPoint(53, 24)), static_cast<QWidget*>(hat));
        QCOMPARE(header.childAt(QPoint(63, 22)), static_cast<QWidget*>(hat));
        QVERIFY(!hat->mask().contains(QPoint(28, 26)));
        QVERIFY(!hat->mask().contains(QPoint(0, 0)));
        const auto hatImage = hat->grab().toImage();
        for (const auto& point : {QPoint(9, 22), QPoint(53, 24), QPoint(63, 22)}) {
            const auto color = hatImage.pixelColor(qRound(point.x() * hatImage.devicePixelRatio()),
                                                   qRound(point.y() * hatImage.devicePixelRatio()));
            QVERIFY(color.red() > 180 && color.green() > 180 && color.blue() > 180);
        }
        QCOMPARE(header.childAt(hatHit), static_cast<QWidget*>(hat));
        QSignalSpy profileClicks(&avatar, &QPushButton::clicked);
        QTest::mouseClick(&avatar, Qt::LeftButton, Qt::NoModifier, avatar.rect().center());
        QCOMPARE(profileClicks.size(), 1);
        QCOMPARE(hat->toolTip(), QStringLiteral("Turn off snow"));

        // The decoration follows changes to the anchor, not the profile text,
        // and disappears whenever there is no usable own avatar.
        avatar.move(12, 10);
        QCOMPARE(hat->geometry(), QRect(6, 0, 70, 29));
        QCOMPARE(overhang(), 16);
        avatar.move(6, 10);
        avatar.setEnabled(false);
        QVERIFY(!hat->isVisible());
        QCOMPARE(overhang(), 0);
        avatar.setEnabled(true);
        QTRY_VERIFY(hat->isVisible());
        QCOMPARE(overhang(), 16);
        avatar.hide();
        QVERIFY(!hat->isVisible());
        QCOMPARE(overhang(), 0);
        avatar.show();
        QTRY_VERIFY(hat->isVisible());
        QCOMPARE(overhang(), 16);

        QWidget secondWindow;
        secondWindow.resize(640, 480);
        overlayExtension->attachToMainWindow(&secondWindow);
        secondWindow.show();
        auto* secondOverlay = secondWindow.findChild<QWidget*>(
            QStringLiteral("seasonalSnowOverlay"));
        QVERIFY(secondOverlay);
        // Reattaching an existing surface must not duplicate its widget.
        overlayExtension->attachToMainWindow(&mainWindow);
        QCOMPARE(mainWindow.findChildren<QWidget*>(
            QStringLiteral("seasonalSnowOverlay")).size(), 1);

        auto* overlay = mainWindow.findChild<QWidget*>(
            QStringLiteral("seasonalSnowOverlay"));
        QVERIFY(overlay);
        QVERIFY(overlay->testAttribute(Qt::WA_TransparentForMouseEvents));
        QCOMPARE(overlay->geometry(), mainWindow.rect());
        const bool usesSubsurface = QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            && QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
        const auto snowSurface = [&mainWindow] {
            auto* handle = mainWindow.windowHandle();
            return handle ? handle->findChild<QWindow*>(
                QStringLiteral("seasonalSnowSurface"), Qt::FindDirectChildrenOnly) : nullptr;
        };
        if (usesSubsurface) {
            QTRY_VERIFY(snowSurface() && snowSurface()->isExposed());
            QVERIFY(!overlay->isVisible());
            QCOMPARE(snowSurface()->geometry(), mainWindow.rect());
            QVERIFY(snowSurface()->format().hasAlpha());
            QVERIFY(snowSurface()->flags().testFlag(Qt::WindowTransparentForInput));
            QVERIFY(snowSurface()->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        } else {
            QTRY_VERIFY(overlay->isVisible());
            QVERIFY(!snowSurface());
        }
        QCOMPARE(overlay->property("snowflakeSizePercent").toInt(), 150);
        const int originalCount = overlay->property("snowflakeCount").toInt();
        QCOMPARE(originalCount, MatterLeast::SeasonalSnow::flakeCountForArea(800, 600, 100));
        QVERIFY(settings->setSettingValue(QStringLiteral("sizePercent"), 225));
        QCOMPARE(overlay->property("snowflakeSizePercent").toInt(), 225);
        QCOMPARE(secondOverlay->property("snowflakeSizePercent").toInt(), 225);
        QVERIFY(settings->setSettingValue(QStringLiteral("intensityPercent"), 200));
        QCOMPARE(overlay->property("snowflakeCount").toInt(), originalCount * 2);
        QVERIFY(!settings->setSettingValue(QStringLiteral("sizePercent"), 999));
        QVERIFY(!settings->setSettingValue(QStringLiteral("unknown"), 100));

        // Regress the black-window bug: clearing alpha in the shared QWidget
        // backing store used to blank the entire main window behind the snow.
        // A sparse animated flake may change individual pixels, but almost all
        // of the parent and chat panel must remain identical to the baseline.
        const QImage withSnow = mainWindow.grab().toImage().convertToFormat(
            QImage::Format_RGB32);
        QCOMPARE(withSnow.size(), beforeSnow.size());
        int samples = 0;
        int unchanged = 0;
        for (int y = 8; y < withSnow.height(); y += 17) {
            for (int x = 8; x < withSnow.width(); x += 17) {
                ++samples;
                if (withSnow.pixel(x, y) == beforeSnow.pixel(x, y)) {
                    ++unchanged;
                }
            }
        }
        QVERIFY2(unchanged * 100 >= samples * 90,
                 "Snow overlay blanked or repainted the underlying window");

        if (!usesSubsurface) {
            SnowPaintProbe probe;
            overlay->installEventFilter(&probe);
            QTRY_VERIFY(probe.sawPartialFrame);
        }
        const auto frameTimer = [](QWidget* widget) -> QTimer* {
            for (auto* timer : widget->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly)) {
                if (!timer->isSingleShot())
                    return timer;
            }
            return nullptr;
        };
        auto* frames = frameTimer(overlay);
        auto* secondFrames = frameTimer(secondOverlay);
        QVERIFY(frames && secondFrames);
        QTRY_VERIFY(frames->isActive() && secondFrames->isActive());
        QCOMPARE(frames->interval(), 67);
        QCOMPARE(secondFrames->interval(), 67);

        // The effect toggle is independent of plugin enablement and window
        // visibility. Both existing windows stop and a new window stays paused.
        menu->headerMenuActionTriggered(off, chat, true);
        QVERIFY(frames->isActive() && secondFrames->isActive());
        QVERIFY(checkedAction().isEmpty()); // Manually tuned parameters.
        const auto sizeKey = QStringLiteral("sizePercent");
        const auto intensityKey = QStringLiteral("intensityPercent");
        settingsHost.accept = false;
        menu->headerMenuActionTriggered(heavy, sidebar, true);
        QCOMPARE(settingsHost.writes, 0);
        QCOMPARE(overlay->property("snowflakeSizePercent").toInt(), 225);
        settingsHost.accept = true;
        menu->headerMenuActionTriggered(heavy, sidebar, true);
        QCOMPARE(checkedAction(), QStringList{heavy});
        QCOMPARE(settingsHost.persisted.value(sizeKey).toInt(), 300);
        QCOMPARE(settingsHost.persisted.value(intensityKey).toInt(), 250);
        QCOMPARE(settingsHost.writes, 1);
        QCOMPARE(overlay->property("snowflakeSizePercent").toInt(), 300);
        QCOMPARE(secondOverlay->property("snowflakeSizePercent").toInt(), 300);
        QCOMPARE(overlay->property("snowflakeCount").toInt(),
                 MatterLeast::SeasonalSnow::flakeCountForArea(800, 600, 250));
        QCOMPARE(frames->interval(), 67);
        const auto capColor = [hat] {
            const auto image = hat->grab().toImage();
            return image.pixelColor(qRound(18 * image.devicePixelRatio()),
                                    qRound(5 * image.devicePixelRatio()));
        };
        const auto runningRed = capColor();
        QVERIFY(runningRed.red() > runningRed.green() + 50);
        menu->headerMenuActionTriggered(off, sidebar, true);
        QVERIFY(!frames->isActive() && !secondFrames->isActive());
        const auto pausedRed = capColor();
        QVERIFY(pausedRed.red() - pausedRed.green() < runningRed.red() - runningRed.green());
        QVERIFY(!overlay->isVisible() && !secondOverlay->isVisible());
        QVERIFY(!snowSurface());
        const auto pausedActions = menu->headerMenuActions(sidebar);
        QCOMPARE(pausedActions.size(), 3);
        QCOMPARE(checkedAction(), QStringList{off});
        QCOMPARE(settingsHost.writes, 1); // Off does not overwrite the preset.
        QVERIFY(hat->isVisible());
        QCOMPARE(overhang(), 16);
        QCOMPARE(hat->toolTip(), QStringLiteral("Turn on snow"));
        QCOMPARE(pausedActions.first().value(QStringLiteral("text")).toString(),
                 QStringLiteral("Off"));
        QWidget thirdWindow;
        thirdWindow.resize(500, 400);
        thirdWindow.show();
        overlayExtension->attachToMainWindow(&thirdWindow);
        auto* thirdOverlay = thirdWindow.findChild<QWidget*>(QStringLiteral("seasonalSnowOverlay"));
        QVERIFY(thirdOverlay);
        auto* thirdFrames = frameTimer(thirdOverlay);
        QVERIFY(thirdFrames && !thirdFrames->isActive());
        mainWindow.hide();
        mainWindow.show();
        QCoreApplication::processEvents();
        QVERIFY(!frames->isActive());
        // Clicking a paused hat always selects Light snow, not the old
        // Heavy snow preset, and persists the default parameters.
        QTRY_VERIFY(hat->isVisible());
        QTest::mouseClick(hat, Qt::LeftButton, Qt::NoModifier, QPoint(63, 22));
        QTRY_VERIFY(frames->isActive() && secondFrames->isActive() && thirdFrames->isActive());
        QCOMPARE(hat->toolTip(), QStringLiteral("Turn off snow"));
        QCOMPARE(checkedAction(), QStringList{light});
        QCOMPARE(settingsHost.writes, 2);
        QCOMPARE(settingsHost.persisted.value(sizeKey).toInt(), 150);
        QCOMPARE(settingsHost.persisted.value(intensityKey).toInt(), 100);
        QCOMPARE(overlay->property("snowflakeSizePercent").toInt(), 150);
        QCOMPARE(secondOverlay->property("snowflakeSizePercent").toInt(), 150);
        QCOMPARE(thirdOverlay->property("snowflakeSizePercent").toInt(), 150);
        QCOMPARE(profileClicks.size(), 1);
        menu->headerMenuActionTriggered(heavy, sidebar, true);
        QCOMPARE(checkedAction(), QStringList{heavy});
        QTest::mouseClick(hat, Qt::LeftButton, Qt::NoModifier, QPoint(63, 22));
        QCOMPARE(checkedAction(), QStringList{off});
        QVERIFY(!frames->isActive());
        menu->headerMenuActionTriggered(light, sidebar, true);
        QCOMPARE(checkedAction(), QStringList{light});
        QTRY_VERIFY(frames->isActive() && secondFrames->isActive() && thirdFrames->isActive());
        QCOMPARE(settingsHost.persisted.value(sizeKey).toInt(), 150);
        QCOMPARE(settingsHost.persisted.value(intensityKey).toInt(), 100);

        QSignalSpy ticks(frames, &QTimer::timeout);
        QVERIFY(settings->setSettingValue(frameRateKey, 30));
        QVERIFY(!settings->setSettingValue(frameRateKey, 14));
        QVERIFY(!settings->setSettingValue(frameRateKey, 31));
        QCOMPARE(frames->interval(), 33);
        QCOMPARE(secondFrames->interval(), 33);
        QVERIFY(frames->isActive() && secondFrames->isActive());
        QCOMPARE(overlay->property("snowflakeCount").toInt(), originalCount);
        QTRY_VERIFY(ticks.size() >= 2);

        emit visibilityHost.changed(FakeVisibilityHost::Visibility::Occluded);
        QVERIFY(!frames->isActive());
        QVERIFY(usesSubsurface ? snowSurface() && snowSurface()->isVisible() : overlay->isVisible());
        QVERIFY(settings->setSettingValue(frameRateKey, 15));
        QCOMPARE(frames->interval(), 67);
        QCOMPARE(secondFrames->interval(), 67);
        QVERIFY(!frames->isActive() && !secondFrames->isActive());
        emit visibilityHost.changed(FakeVisibilityHost::Visibility::Unknown);
        QVERIFY(frames->isActive()); // Fail open on unsupported platforms.
        ticks.clear();
        QTRY_VERIFY(ticks.size() >= 2);

        // A transparent overlay must never be the recipient of a mouse hit.
        QCOMPARE(mainWindow.childAt(QPoint(200, 200)), &chatPanel);

        mainWindow.resize(950, 700);
        QTRY_COMPARE(overlay->geometry(), mainWindow.rect());
        if (usesSubsurface)
            QTRY_VERIFY(snowSurface() && snowSurface()->geometry() == mainWindow.rect());

        mainWindow.hide();
        QVERIFY(!frames->isActive());
        QVERIFY(!snowSurface());
        mainWindow.show();
        QTRY_VERIFY(frames->isActive());
        if (usesSubsurface)
            QTRY_VERIFY(snowSurface() && snowSurface()->isExposed());

        // Simulate the plugin calendar tick without depending on the actual
        // runner's date: the preview override and the season gate use one timer.
        auto* calendarTimer = object->findChild<QTimer*>(QStringLiteral("seasonalSnowCalendarTimer"));
        QVERIFY(calendarTimer && calendarTimer->isActive());
        if (!MatterLeast::SeasonalSnow::activeOn(QDate::currentDate())) {
            qunsetenv("MATTERLEAST_SNOW_PREVIEW");
            calendarTimer->start(1);
            QTRY_VERIFY(!hat->isVisible() && !frames->isActive());
            QCOMPARE(overhang(), 0);
            QVERIFY(menu->headerMenuActions(sidebar).isEmpty());
            QVERIFY(!frames->isActive());
            qputenv("MATTERLEAST_SNOW_PREVIEW", "1");
            calendarTimer->start(1);
            QTRY_VERIFY(hat->isVisible() && frames->isActive());
            QCOMPARE(overhang(), 16);
        }

        // The decoration is a sibling and must also disappear if its avatar
        // is destroyed independently of the header.
        auto* temporaryAvatar = new QPushButton(&header);
        temporaryAvatar->setGeometry(72, 10, 48, 48);
        temporaryAvatar->show();
        avatarExtension->attachToProfileAvatar(temporaryAvatar);
        QCOMPARE(header.findChildren<QAbstractButton*>(QStringLiteral("seasonalSnowHat")).size(), 2);
        delete temporaryAvatar;
        QCOMPARE(header.findChildren<QAbstractButton*>(QStringLiteral("seasonalSnowHat")).size(), 1);

        const QPointer<QAbstractButton> hatGuard(hat);
        QVERIFY(plugin->disable());
        QVERIFY(hatGuard.isNull());
        QCOMPARE(overhang(), 0);
        QVERIFY(!calendarTimer->isActive());
        QVERIFY(menu->headerMenuActions(sidebar).isEmpty());
        QVERIFY(!snowSurface());
        QVERIFY(mainWindow.findChild<QWidget*>(
            QStringLiteral("seasonalSnowOverlay")) == nullptr);
        QVERIFY(secondWindow.findChild<QWidget*>(
            QStringLiteral("seasonalSnowOverlay")) == nullptr);
        QVERIFY(loader.unload());
        emit visibilityHost.changed(FakeVisibilityHost::Visibility::Visible); // No stale plugin callback.
        qunsetenv("MATTERLEAST_SNOW_PREVIEW");
    }
};

QTEST_MAIN(SeasonalSnowTest)
#include "SeasonalSnowTest.moc"
