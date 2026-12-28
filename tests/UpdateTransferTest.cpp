// SPDX-License-Identifier: MIT
#include <QtTest>
#include <QNetworkReply>
#include "update/UpdateTransfer.h"
#include "update/UpdateTrustPolicy.h"

using namespace Mattermost;

// Use a synthetic signed feed. The real verifier is exercised by UpdateTrustPolicyTest.
namespace Mattermost {
QString updateManifestUrl(UpdateChannel) { return QStringLiteral("https://updates.invalid/feed"); }
bool updateManifestSignatureRequired() { return true; }
bool authenticateUpdateManifest(const QByteArray& data, const QByteArray& signature)
{
    return !data.isEmpty() && signature == "accepted";
}
}

class Reply final : public QNetworkReply
{
    QByteArray _bytes;
public:
    Reply(const QUrl& url, QByteArray bytes, QObject* parent)
        : QNetworkReply(parent), _bytes(bytes)
    {
        setUrl(url);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
        open(ReadOnly | Unbuffered);
        QTimer::singleShot(0, this, [this] {
            emit readyRead();
            if (!isFinished()) {
                setFinished(true);
                emit finished();
            }
        });
    }
    void abort() override
    {
        setError(OperationCanceledError, QStringLiteral("cancelled"));
        setFinished(true);
        emit finished();
    }
    qint64 readData(char* dest, qint64 max) override
    {
        if (_bytes.isEmpty()) return -1;
        const auto n = qMin<qint64>(max, _bytes.size());
        memcpy(dest, _bytes.constData(), n);
        _bytes.remove(0, n);
        return n;
    }
};

class Feed final : public QNetworkAccessManager
{
public:
    QByteArray payload = QByteArray(2048, 'x');
    QByteArray signature = "accepted";
    QByteArray manifest = QByteArray("{\"schema\":1,\"channel\":\"stable\",\"version\":\"2.0\",\"releaseTag\":\"v2.0\","
        "\"platform\":\"android-arm64\",\"package\":{\"format\":\"apk\",\"url\":\"https://updates.invalid/test.apk\","
        "\"sha256\":\"HASH\",\"size\":2048}}").replace("HASH",
            QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
    int downloads = 0;
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override
    {
        const auto url = request.url();
        if (url.path() == QStringLiteral("/feed")) return new Reply(url, manifest, this);
        if (url.path() == QStringLiteral("/feed.sig")) return new Reply(url, signature, this);
        ++downloads;
        return new Reply(url, payload, this);
    }
};

class UpdateTransferTest final : public QObject
{
    Q_OBJECT
private slots:
    void asynchronousDownload_data()
    {
        QTest::addColumn<QString>("scenario");
        for (const char* name : {"valid", "signature", "platform", "format", "tamper", "overflow", "arm", "intel", "wrongArch"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void asynchronousDownload()
    {
        QFETCH(QString, scenario);
        Feed feed;
        if (scenario == "signature") feed.signature.clear();
        if (scenario == "platform") feed.manifest.replace("android-arm64", "windows-x64");
        if (scenario == "format") feed.manifest.replace("\"apk\"", "\"portable-zip\"");
        if (scenario == "tamper") feed.payload[0] = 'y';
        if (scenario == "overflow") feed.payload.append('y');
        using Target = UpdateTransfer::Target;
        Target target = Target::AndroidArm64;
        if (scenario == "arm" || scenario == "intel" || scenario == "wrongArch") {
            target = scenario == "arm" ? Target::MacArm64 : Target::MacX64;
            feed.manifest.replace("android-arm64", scenario == "intel" ? "macos-x86_64" : "macos-arm64");
            feed.manifest.replace("apk", "dmg");
        }
        UpdateTransfer transfer(target, &feed);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("test.apk"));
        connect(&transfer, &UpdateTransfer::offered, this, [&] { transfer.download(path); });
        QSignalSpy verified(&transfer, &UpdateTransfer::verified);
        QSignalSpy failed(&transfer, &UpdateTransfer::failed);
        transfer.check(QStringLiteral("stable"));
        QVERIFY(QTest::qWaitFor([&] { return !verified.isEmpty() || !failed.isEmpty(); }));
        QCOMPARE(verified.size() + failed.size(), 1);
        const bool valid = scenario == "valid" || scenario == "arm" || scenario == "intel";
        QCOMPARE(feed.downloads, int(valid || scenario == "tamper" || scenario == "overflow"));
        QCOMPARE(verified.size(), int(valid));
        QCOMPARE(QFile::exists(path), valid);
        QVERIFY(!QFile::exists(path + QStringLiteral(".part")));
    }
};
QTEST_GUILESS_MAIN(UpdateTransferTest)
#include "UpdateTransferTest.moc"
