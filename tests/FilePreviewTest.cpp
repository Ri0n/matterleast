#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QScreen>
#include <QImage>
#include <QFile>
#include <QHash>
#include <QTemporaryDir>
#include <QLabel>
#include <QKeySequence>
#include <QToolButton>
#include <QWheelEvent>
#include <QtTest>

#include "preview-window/MediaViewer.h"

namespace {
class TestSource final : public MediaNavigationSource
{
public:
    void start() override { publish(); }
    void setFilter(MediaFilter value) override { filter = value; ++filterChanges; }
    MediaFilter filter;
    int filterChanges = 0;
    bool saveAs(QWidget*) override { ++saves; return true; }
    void complete()
    {
        loading = false;
        publish();
    }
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
        view.revision = loading ? 1 : 2;
        view.state = loading ? State::Loading : State::Ready;
        view.imageSize = metadataSize;
        view.path = savedPaths.value(index);
        if (!loading) {
            const QSize imageSize = varyingSizes
                ? (index == 0 ? QSize(80, 50) : index == 1 ? QSize(1200, 600) : QSize(1800, 1400))
                : QSize(1200, 600);
            view.image = QImage(imageSize, QImage::Format_RGB32);
            view.image.fill(Qt::white);
        }
        emit changed(view);
    }
    int index = 1;
    int saves = 0;
    bool loading = false;
    bool varyingSizes = false;
    QSize metadataSize;
    QHash<int, QString> savedPaths;
};
}

class FilePreviewTest : public QObject
{
    Q_OBJECT
private slots:
    void openingImageGrowsWithoutChangingAspectRatio()
    {
        MediaViewer viewer({}, QString());
        const QSize base(720, 400);
        viewer.resize(base);
        auto* small = new TestSource;
        small->varyingSizes = true;
        small->index = 0;
        viewer.setNavigationSource(small);
        QCOMPARE(viewer.size(), base);
        auto* remote = viewer.findChild<QToolButton*>("mediaFilter1_1");
        QVERIFY(remote && remote->isChecked());
        remote->click();
        QCOMPARE(small->filter.availability, int(MediaFilter::Complete));

        auto* large = new TestSource;
        large->varyingSizes = true;
        large->index = 2;
        viewer.setNavigationSource(large);
        QCOMPARE(large->filterChanges, 1);
        QCOMPARE(large->filter.availability, int(MediaFilter::Remote | MediaFilter::Complete));
        QCOMPARE(large->filter.types, int(MediaFilter::Images | MediaFilter::Videos));
        const QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        const QSize work = screen->availableGeometry().size();
        const QSize cap(int(work.width() * 0.75), int(work.height() * 0.75));
        if (cap.width() > base.width() && cap.height() > base.height()) {
            QVERIFY(viewer.width() > base.width());
            QVERIFY(viewer.height() > base.height());
            QVERIFY(viewer.width() <= cap.width());
            QVERIFY(viewer.height() <= cap.height());
            QVERIFY(qAbs(qreal(viewer.width()) / viewer.height()
                         - qreal(base.width()) / base.height()) < 0.02);
        }
    }

    void doubleClickTogglesFullscreenOnlyOnImage()
    {
        MediaViewer viewer(QImage(120, 80, QImage::Format_RGB32));
        viewer.show();
        QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, QPoint(8, 8));
        QVERIFY(!viewer.isFullScreen());
        const auto center = [&] { return viewer.displayedImageRect().center().toPoint(); };
        QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, center());
        QTRY_VERIFY(viewer.isFullScreen());
        QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, center());
        QTRY_VERIFY(!viewer.isFullScreen());
    }

    void knownImageDimensionsFitBeforeFirstShow()
    {
        MediaViewer viewer({}, QString());
        auto* source = new TestSource;
        source->loading = true;
        source->metadataSize = QSize(2400, 1600);
        viewer.setNavigationSource(source);
        QVERIFY(!viewer.isVisible());
        const QSize initial = viewer.size();
        QVERIFY(initial.width() >= 680);
        const QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        const QSize cap = screen->availableGeometry().size() * 0.75;
        if (cap.width() > 680 && cap.height() > 360)
            QVERIFY(initial.width() > 680 && initial.height() > 360);
        viewer.show();
        QApplication::processEvents();
        const QSize shown = viewer.size();
        source->complete();
        QCOMPARE(viewer.size(), shown);
    }

    void firstGalleryImageOnlyMayResize()
    {
        MediaViewer viewer({}, QString());
        auto* source = new TestSource;
        source->loading = true;
        source->varyingSizes = true;
        viewer.setNavigationSource(source);
        viewer.show();
        QApplication::processEvents();
        const QSize base = viewer.size();
        source->complete();
        QApplication::processEvents();
        const QSize initial = viewer.size();
        QVERIFY(initial.width() >= base.width() && initial.height() >= base.height());
        if (initial != base) {
            QVERIFY(qAbs(qreal(initial.width()) / initial.height()
                         - qreal(base.width()) / base.height()) < 0.02);
        }
        auto* next = viewer.findChild<QToolButton*>(QStringLiteral("mediaNext"));
        auto* previous = viewer.findChild<QToolButton*>(QStringLiteral("mediaPrevious"));
        QVERIFY(next && previous);
        next->click();
        QCOMPARE(viewer.size(), initial);
        previous->click();
        previous->click();
        QCOMPARE(viewer.size(), initial);
    }

    void pendingOpeningFitRespectsUserResizeAndNavigation()
    {
        MediaViewer viewer({}, QString());
        auto* source = new TestSource;
        source->loading = true;
        viewer.setNavigationSource(source);
        viewer.show();
        QApplication::processEvents();
        viewer.resize(viewer.width() + 30, viewer.height() + 20);
        QApplication::processEvents();
        const QSize manual = viewer.size();
        source->complete();
        QCOMPARE(viewer.size(), manual);

        auto* pending = new TestSource;
        pending->loading = true;
        viewer.setNavigationSource(pending);
        auto* next = viewer.findChild<QToolButton*>(QStringLiteral("mediaNext"));
        QVERIFY(next && next->isEnabled());
        const QSize beforeNavigation = viewer.size();
        next->click();
        pending->complete();
        QCOMPARE(viewer.size(), beforeNavigation);
    }

    void shortcutsUseExistingActionsWithToolbarFocus()
    {
        MediaViewer viewer({}, QString());
        auto* source = new TestSource;
        viewer.setNavigationSource(source);
        viewer.show();
        viewer.activateWindow();
        auto* copy = viewer.findChild<QToolButton*>(QStringLiteral("mediaCopy"));
        QVERIFY(copy && copy->isEnabled());
        copy->setFocus();
        QTRY_VERIFY(viewer.isActiveWindow());
        QGuiApplication::clipboard()->clear();
        const int copyKey = QKeySequence(QKeySequence::Copy)[0]
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            .toCombined()
#endif
            ;
        const int saveKey = QKeySequence(QKeySequence::Save)[0]
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            .toCombined()
#endif
            ;
        QTest::keyClick(copy, Qt::Key(copyKey & ~int(Qt::KeyboardModifierMask)),
                       Qt::KeyboardModifiers(copyKey & int(Qt::KeyboardModifierMask)));
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(1200, 600));
        QTest::keyClick(copy, Qt::Key(saveKey & ~int(Qt::KeyboardModifierMask)),
                       Qt::KeyboardModifiers(saveKey & int(Qt::KeyboardModifierMask)));
        QCOMPARE(source->saves, 1);
        QTest::keyClick(copy, Qt::Key_R, Qt::ControlModifier);
        QTest::keyClick(copy, Qt::Key(copyKey & ~int(Qt::KeyboardModifierMask)),
                       Qt::KeyboardModifiers(copyKey & int(Qt::KeyboardModifierMask)));
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(600, 1200));
    }

    void savedFileReplacesToolbarSaveWithoutChangingClipboard()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("1.png"));
        MediaViewer viewer({}, QString());
        auto* source = new TestSource;
        viewer.setNavigationSource(source);
        viewer.show();
        QApplication::processEvents();
        auto* button = viewer.findChild<QToolButton*>(QStringLiteral("mediaSave"));
        auto* next = viewer.findChild<QToolButton*>(QStringLiteral("mediaNext"));
        auto* previous = viewer.findChild<QToolButton*>(QStringLiteral("mediaPrevious"));
        QVERIFY(button && next && previous);
        const QString saveLabel = button->accessibleName();
        QGuiApplication::clipboard()->setText(QStringLiteral("unchanged"));
        button->click();
        QCOMPARE(source->saves, 1);
        QCOMPARE(button->accessibleName(), saveLabel);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        source->savedPaths.insert(1, path);
        source->publish();
        QCOMPARE(button->accessibleName(), MediaViewer::tr("Show in file manager"));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("unchanged"));

        // An asynchronous save of the old selection must not affect the next.
        next->click();
        QCOMPARE(button->accessibleName(), saveLabel);
        source->publish();
        QCOMPARE(button->accessibleName(), saveLabel);
        previous->click();
        QCOMPARE(button->accessibleName(), MediaViewer::tr("Show in file manager"));

        // A removed destination falls back to saving, not a stale reveal.
        QVERIFY(QFile::remove(path));
        button->click();
        QCOMPARE(source->saves, 2);
        QCOMPARE(button->accessibleName(), saveLabel);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("unchanged"));
    }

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
