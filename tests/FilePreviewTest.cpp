#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QWheelEvent>
#include <QtTest>

#include "preview-window/FilePreview.h"

using namespace Mattermost;

namespace {

QSize displayedPixmapSize(const QLabel* label)
{
    if (!label) {
        return {};
    }

    return label->pixmap(Qt::ReturnByValue).size();
}

bool sameAspectRatio(const QSize& size, const QSize& source)
{
    if (size.isEmpty() || source.isEmpty()) {
        return false;
    }

    const qint64 lhs = qint64(size.width()) * source.height();
    const qint64 rhs = qint64(size.height()) * source.width();
    return qAbs(lhs - rhs) <= source.width() + source.height();
}

} // namespace

class FilePreviewTest : public QObject
{
    Q_OBJECT

private slots:
    void resizeFitsOriginalWithoutProgressiveShrink()
    {
        const QSize sourceSize(1200, 600);
        QImage image(sourceSize, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);

        FilePreview preview(
            image,
            QStringLiteral("preview.png"),
            QStringLiteral("Alice"));

        auto* imageLabel =
            preview.findChild<QLabel*>(QStringLiteral("fileContents"));
        QVERIFY(imageLabel);
        QCOMPARE(imageLabel->frameShape(), QFrame::NoFrame);

        preview.show();
        QApplication::processEvents();

        const QSize initial = displayedPixmapSize(imageLabel);
        QVERIFY(initial.width() > 1);
        QVERIFY(initial.height() > 1);
        QVERIFY(sameAspectRatio(initial, sourceSize));
        QVERIFY(initial.width() <= sourceSize.width());
        QVERIFY(initial.height() <= sourceSize.height());

        preview.resize(500, 320);
        QApplication::processEvents();
        QCOMPARE(imageLabel->size(), preview.size());
        const QSize small = displayedPixmapSize(imageLabel);
        QVERIFY(small.width() > 1);
        QVERIFY(small.height() > 1);
        QVERIFY(sameAspectRatio(small, sourceSize));
        QCOMPARE(small, QSize(500, 250));

        preview.resize(900, 600);
        QApplication::processEvents();
        QCOMPARE(imageLabel->size(), preview.size());
        const QSize large = displayedPixmapSize(imageLabel);
        QVERIFY(large.width() > small.width());
        QVERIFY(large.height() > small.height());
        QVERIFY(sameAspectRatio(large, sourceSize));
        QCOMPARE(large, QSize(900, 450));

        // Re-applying the same window size must produce the same image size.
        // This guards against the old feedback loop where every resize scaled
        // an already-shrunk geometry again.
        preview.resize(900, 600);
        QApplication::processEvents();
        QCOMPARE(displayedPixmapSize(imageLabel), large);

        const auto wheel = [imageLabel](int delta, Qt::KeyboardModifiers modifiers) {
            const QPointF center(imageLabel->rect().center());
            QWheelEvent event(center, imageLabel->mapToGlobal(center.toPoint()),
                              QPoint(), QPoint(0, delta), Qt::NoButton, modifiers,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(imageLabel, &event);
        };
        wheel(-120, Qt::NoModifier);
        QCOMPARE(displayedPixmapSize(imageLabel), large);
        wheel(-120, Qt::ControlModifier);
        QVERIFY(displayedPixmapSize(imageLabel).width() < large.width());
        QVERIFY(sameAspectRatio(displayedPixmapSize(imageLabel), sourceSize));
        wheel(120, Qt::ControlModifier);
        QCOMPARE(displayedPixmapSize(imageLabel), large);
        wheel(120, Qt::ControlModifier);
        QCOMPARE(imageLabel->cursor().shape(), Qt::OpenHandCursor);
        QTest::keyClick(&preview, Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(displayedPixmapSize(imageLabel), large);
        QCOMPARE(imageLabel->cursor().shape(), Qt::ArrowCursor);
    }
};

QTEST_MAIN(FilePreviewTest)
#include "FilePreviewTest.moc"
