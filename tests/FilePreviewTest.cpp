#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QToolButton>
#include <QWheelEvent>
#include <QtTest>

#include "preview-window/MediaViewer.h"

namespace {
class TestSource final : public MediaNavigationSource
{
public:
    void start() override { publish(); }
    void adjacent(int direction) override
    {
        index = qBound(0, index + direction, 2);
        publish();
    }
    void publish()
    {
        View view;
        view.key = QString::number(index);
        view.name = view.key + QStringLiteral(".png");
        view.index = index + 1;
        view.total = 3;
        view.revision = 1;
        view.image = QImage(1200, 600, QImage::Format_RGB32);
        view.image.fill(Qt::white);
        emit changed(view);
    }
    int index = 1;
};
}

class FilePreviewTest : public QObject
{
    Q_OBJECT
private slots:
    void fitZoomAndNavigation()
    {
        MediaViewer viewer({}, QString());
        viewer.setNavigationSource(new TestSource);
        viewer.resize(900, 600);
        viewer.show();
        QApplication::processEvents();
        auto* position = viewer.findChild<QLabel*>(QStringLiteral("mediaPosition"));
        auto* next = viewer.findChild<QToolButton*>(QStringLiteral("mediaNext"));
        auto* previous = viewer.findChild<QToolButton*>(QStringLiteral("mediaPrevious"));
        QVERIFY(position && next && previous);
        QCOMPARE(position->text(), QStringLiteral("2 / 3"));
        const qreal fit = viewer.currentScale();
        QVERIFY(fit > 0 && fit <= 1);
        const auto wheel = [&viewer](int delta, Qt::KeyboardModifiers modifiers) {
            const QPointF center(viewer.rect().center());
            QWheelEvent event(center, viewer.mapToGlobal(center.toPoint()),
                              QPoint(), QPoint(0, delta), Qt::NoButton, modifiers,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(&viewer, &event);
        };
        wheel(120, Qt::ControlModifier);
        QVERIFY(viewer.currentScale() > fit);
        QCOMPARE(position->text(), QStringLiteral("2 / 3"));
        QTest::keyClick(&viewer, Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(viewer.currentScale(), fit);
        wheel(-120, Qt::NoModifier);
        QCOMPARE(position->text(), QStringLiteral("3 / 3"));
        QVERIFY(!next->isEnabled());
        previous->click();
        QCOMPARE(position->text(), QStringLiteral("2 / 3"));
        QTest::keyClick(&viewer, Qt::Key_Left);
        QCOMPARE(position->text(), QStringLiteral("1 / 3"));
        QVERIFY(!previous->isEnabled());
        viewer.resize(1000, 650);
        QApplication::processEvents();
        QVERIFY(viewer.currentScale() > fit);
    }
};

QTEST_MAIN(FilePreviewTest)
#include "FilePreviewTest.moc"
