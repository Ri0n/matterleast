#include <QtTest>

#include <QBuffer>
#include <QImage>

#include "graphics/AvatarImage.h"
#include "AvatarTestData.h"

using namespace Mattermost;

class AvatarImageTest : public QObject
{
    Q_OBJECT
private slots:
    void cachedPixmapUsesEncodedContentIdentity()
    {
        const auto blue = makeAvatarTestData(Qt::blue, 24);
        const auto sameBlue = makeAvatarTestData(Qt::blue, 24);
        const auto red = makeAvatarTestData(Qt::red, 24);
        QVERIFY(!blue.isNull());
        QCOMPARE(blue.contentDigest(), sameBlue.contentDigest());
        QVERIFY(blue.contentDigest() != red.contentDigest());
        const auto first = avatarPixmap(blue);
        QVERIFY(!first.isNull());
        QCOMPARE(avatarPixmap(sameBlue).cacheKey(), first.cacheKey());
        QCOMPARE(avatarPixmap(red).toImage().pixelColor(0, 0), QColor(Qt::red));
        QVERIFY(avatarPixmap(AvatarData(QByteArrayLiteral("invalid image"))).isNull());
        QVERIFY(avatarPixmap(AvatarData()).isNull());
    }

    void decodeKeepsSourceResolution()
    {
        QImage source(320, 180, QImage::Format_ARGB32_Premultiplied);
        source.fill(QColor(QStringLiteral("#4b7bec")));
        QByteArray bytes;
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(source.save(&buffer, "PNG"));

        const QPixmap decoded = decodeAvatarImage(bytes);
        QVERIFY(!decoded.isNull());
        QCOMPARE(decoded.size(), source.size());
        QVERIFY(decoded.width() > 128);
    }
};

QTEST_MAIN(AvatarImageTest)
#include "AvatarImageTest.moc"
