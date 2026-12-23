#include "plugins/api/MainWindowOverlayInterface.h"
#include "plugins/api/PluginInterface.h"

#include <QCursor>
#include <QMainWindow>
#include <QPluginLoader>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#endif

// Deliver through the desktop so native hit testing can intercept the click.
static bool clickAtCursor()
{
#ifdef Q_OS_WIN
    INPUT events[2] = {};
    events[0].type = events[1].type = INPUT_MOUSE;
    events[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    events[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    return SendInput(2, events, sizeof(INPUT)) == 2;
#else
    Display* display = XOpenDisplay(nullptr);
    if (!display)
        return false;
    const bool pressed = XTestFakeButtonEvent(display, 1, True, CurrentTime);
    const bool released = XTestFakeButtonEvent(display, 1, False, CurrentTime);
    XSync(display, False);
    XCloseDisplay(display);
    return pressed && released;
#endif
}

class SnowInput : public QObject
{
    Q_OBJECT
private slots:
    void clickThrough()
    {
#ifdef Q_OS_WIN
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
#else
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("xcb"));
#endif
        QPluginLoader loader(qEnvironmentVariable("SNOW_PLUGIN_PATH"));
        auto* instance = loader.instance();
        QVERIFY2(instance, qPrintable(loader.errorString()));
        auto* plugin = qobject_cast<MatterLeast::PluginApi::PluginInterface*>(instance);
        auto* extension = qobject_cast<MatterLeast::PluginApi::MainWindowOverlayInterface*>(instance);
        QVERIFY(plugin && extension);

        QMainWindow window;
        auto* panel = new QWidget;
        window.setCentralWidget(panel);
        auto* layout = new QVBoxLayout(panel);
        auto* button = new QPushButton(QStringLiteral("Click"));
        layout->addWidget(button, 0, Qt::AlignCenter);
        QSignalSpy clicks(button, &QPushButton::clicked);
        window.resize(420, 300);
        window.show();
        window.raise();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        auto click = [&](const char* stage) {
            qInfo() << stage;
            const QPoint target = button->mapToGlobal(button->rect().center());
            QCursor::setPos(target);
            QTRY_COMPARE(QCursor::pos(), target);
            const int before = clicks.count();
            QVERIFY(clickAtCursor());
            QTRY_COMPARE_WITH_TIMEOUT(clicks.count(), before + 1, 2000);
        };
        click("baseline");
        QVERIFY(plugin->enable());
        extension->attachToMainWindow(&window);
        QPointer<QWidget> overlay = window.findChild<QWidget*>(QStringLiteral("seasonalSnowOverlay"));
        QVERIFY(overlay);
        QTRY_VERIFY(overlay->isVisible());
        auto* timer = overlay->findChild<QTimer*>();
        QVERIFY(timer);
        QSignalSpy frames(timer, &QTimer::timeout);
        QTRY_VERIFY(frames.count() >= 2);
        QCOMPARE(overlay->geometry(), window.rect());
        click("snow active");
        window.resize(600, 420);
        QTRY_COMPARE(overlay->geometry(), window.rect());
        QTRY_VERIFY(overlay->isVisible() && timer->isActive());
        click("snow after resize");
        QVERIFY(plugin->disable());
        QVERIFY(overlay.isNull());
        click("snow disabled");
        QCOMPARE(clicks.count(), 4);
    }
};

QTEST_MAIN(SnowInput)
#include "SnowInput.moc"
