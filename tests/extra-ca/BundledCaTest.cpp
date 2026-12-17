// SPDX-License-Identifier: MIT
#include "../../sources/application/BundledCaCertificates.h"

#include <QtTest>
#include <QFile>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslError>
#include <QSslSocket>
#include <QTcpServer>
#include <QWebSocket>
#include <QWebSocketServer>

#include <QProcess>
#include <QTemporaryDir>
#include <QUuid>

namespace {
QByteArray fixture(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

class HttpsServer : public QTcpServer {
public:
    QSslConfiguration config;
protected:
    void incomingConnection(qintptr descriptor) override
    {
        auto* socket = new QSslSocket(this);
        socket->setSslConfiguration(config);
        if (!socket->setSocketDescriptor(descriptor)) {
            delete socket;
            return;
        }
        connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QSslSocket::readyRead, socket, [socket] {
            if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                return;
            socket->readAll();
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK");
            socket->disconnectFromHost();
        });
        connect(socket, &QSslSocket::errorOccurred, socket, [socket](QAbstractSocket::SocketError error) {
            qInfo() << "HTTPS server socket error:" << error << socket->errorString();
        });
        connect(socket, QOverload<const QList<QSslError>&>::of(&QSslSocket::sslErrors),
                socket, [](const QList<QSslError>& errors) {
            for (const auto& error : errors)
                qInfo() << "HTTPS server TLS error:" << error.error() << error.errorString();
        });
        socket->startServerEncryption();
    }
};
}

class BundledCaTest : public QObject {
    Q_OBJECT
private slots:
    void trustAndTransport()
    {
        QVERIFY2(QSslSocket::supportsSsl(), "Qt TLS backend required");
        const QString caPath = QString::fromUtf8(MATTERLEAST_CA_TEST_FIXTURE_DIR "/ca.pem");
        const QString caKeyPath = QString::fromUtf8(MATTERLEAST_CA_TEST_FIXTURE_DIR "/ca.key");
        const QString profile = QString::fromUtf8(MATTERLEAST_CA_TEST_PROFILE);
        const QString openssl = QString::fromUtf8(MATTERLEAST_CA_TEST_OPENSSL);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto run = [&](const QStringList& args) {
            QProcess process;
            process.setWorkingDirectory(temp.path());
            process.setProcessChannelMode(QProcess::MergedChannels);
            process.start(openssl, args);
            if (!process.waitForStarted() || !process.waitForFinished(30000)
                || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
                qWarning() << "Could not generate test leaf:" << process.errorString()
                           << QString::fromLocal8Bit(process.readAll());
                return false;
            }
            return true;
        };
        // Apple enforces leaf lifetime limits even for an explicitly trusted
        // fixture root. Issue a new 90-day localhost leaf for every run.
        QVERIFY(run({QStringLiteral("req"), QStringLiteral("-new"),
                     QStringLiteral("-newkey"), QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
                     QStringLiteral("-config"), profile,
                     QStringLiteral("-subj"), QStringLiteral("/CN=localhost"),
                     QStringLiteral("-keyout"), QStringLiteral("leaf.key"),
                     QStringLiteral("-out"), QStringLiteral("leaf.csr")}));
        const QString serial = QStringLiteral("0x")
            + QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
        QVERIFY(run({QStringLiteral("x509"), QStringLiteral("-req"),
                     QStringLiteral("-in"), QStringLiteral("leaf.csr"),
                     QStringLiteral("-CA"), caPath, QStringLiteral("-CAkey"), caKeyPath,
                     QStringLiteral("-set_serial"), serial, QStringLiteral("-days"), QStringLiteral("90"),
                     QStringLiteral("-sha256"), QStringLiteral("-extfile"), profile,
                     QStringLiteral("-extensions"), QStringLiteral("leaf"),
                     QStringLiteral("-out"), QStringLiteral("leaf.pem")}));
        const QSslCertificate ca(fixture(caPath));
        const QSslCertificate leaf(fixture(temp.filePath(QStringLiteral("leaf.pem"))));
        const QSslKey key(fixture(temp.filePath(QStringLiteral("leaf.key"))), QSsl::Rsa);
        QVERIFY(!ca.isNull());
        QVERIFY(!leaf.isNull());
        QVERIFY(!key.isNull());
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
        qInfo() << "TLS backend:" << QSslSocket::activeBackend()
                << "available:" << QSslSocket::availableBackends();
#endif
        qInfo() << "TLS build:" << QSslSocket::sslLibraryBuildVersionString()
                << "runtime:" << QSslSocket::sslLibraryVersionString();
        const QString expectedOpenSsl = qEnvironmentVariable("MATTERLEAST_TEST_OPENSSL_VERSION");
        if (!expectedOpenSsl.isEmpty()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
            QCOMPARE(QSslSocket::activeBackend(), QStringLiteral("openssl"));
            QVERIFY(QSslSocket::isProtocolSupported(QSsl::TlsV1_3));
            QVERIFY(QSslSocket::sslLibraryVersionString().startsWith(
                QStringLiteral("OpenSSL ") + expectedOpenSsl + QLatin1Char(' ')));
#else
            QFAIL("The pinned macOS OpenSSL test requires Qt 6");
#endif
        }
        for (const auto& cert : {ca, leaf}) {
            qInfo() << "Certificate:" << cert.subjectInfo(QSslCertificate::CommonName)
                    << "issuer:" << cert.issuerInfo(QSslCertificate::CommonName)
                    << "valid:" << cert.effectiveDate() << cert.expiryDate()
                    << "SAN:" << cert.subjectAlternativeNames();
        }
        const auto previous = QSslConfiguration::defaultConfiguration();
        const auto system = QSslConfiguration::systemCaCertificates();
        QVERIFY(!previous.caCertificates().contains(ca));

        auto serverConfig = previous;
        if (!expectedOpenSsl.isEmpty())
            serverConfig.setProtocol(QSsl::TlsV1_3);
        serverConfig.setLocalCertificate(leaf);
        serverConfig.setPrivateKey(key);
        serverConfig.setPeerVerifyMode(QSslSocket::VerifyNone);
        HttpsServer https;
        https.config = serverConfig;
        QVERIFY(https.listen(QHostAddress::LocalHost));
        QWebSocketServer wss(QStringLiteral("local TLS fixture"), QWebSocketServer::SecureMode);
        wss.setSslConfiguration(serverConfig);
        connect(&wss, &QWebSocketServer::sslErrors, this, [](const QList<QSslError>& errors) {
            for (const auto& error : errors)
                qInfo() << "WSS server TLS error:" << error.error() << error.errorString();
        });
        connect(&wss, &QWebSocketServer::serverError, this, [&wss](QWebSocketProtocol::CloseCode error) {
            qInfo() << "WSS server error:" << error << wss.errorString();
        });
        QVERIFY(wss.listen(QHostAddress::LocalHost));

        const auto checkHttps = [&](const QString& host, bool expected) {
            QNetworkAccessManager manager;
            manager.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
            QUrl url;
            url.setScheme(QStringLiteral("https"));
            url.setHost(host);
            url.setPort(https.serverPort());
            url.setPath(QStringLiteral("/"));
            auto* reply = manager.get(QNetworkRequest(url));
            qInfo() << "HTTPS attempt:" << host << "expected:" << expected
                    << "CA present:" << reply->sslConfiguration().caCertificates().contains(ca);
            connect(reply, &QNetworkReply::sslErrors, this, [](const QList<QSslError>& errors) {
                for (const auto& error : errors)
                    qInfo() << "HTTPS client TLS error:" << error.error() << error.errorString();
            });
            connect(reply, &QNetworkReply::errorOccurred, this, [reply](QNetworkReply::NetworkError error) {
                qInfo() << "HTTPS client error:" << error << reply->errorString();
            });
            QTRY_VERIFY(reply->isFinished());
            qInfo() << "HTTPS result:" << reply->error() << reply->errorString();
            QCOMPARE(reply->error() == QNetworkReply::NoError, expected);
            if (expected)
                QCOMPARE(reply->readAll(), QByteArray("OK"));
            else
                QCOMPARE(reply->error(), QNetworkReply::SslHandshakeFailedError);
        };
        const auto checkWss = [&](const QString& host, bool expected) {
            QWebSocket client;
            client.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
            QSignalSpy connected(&client, &QWebSocket::connected);
            QSignalSpy sslErrors(&client, &QWebSocket::sslErrors);
            QUrl url;
            url.setScheme(QStringLiteral("wss"));
            url.setHost(host);
            url.setPort(wss.serverPort());
            url.setPath(QStringLiteral("/"));
            qInfo() << "WSS attempt:" << host << "expected:" << expected
                    << "CA present:" << client.sslConfiguration().caCertificates().contains(ca);
            connect(&client, &QWebSocket::sslErrors, this, [](const QList<QSslError>& errors) {
                for (const auto& error : errors)
                    qInfo() << "WSS client TLS error:" << error.error() << error.errorString();
            });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
            const auto errorSignal = &QWebSocket::errorOccurred;
#else
            const auto errorSignal = QOverload<QAbstractSocket::SocketError>::of(&QWebSocket::error);
#endif
            connect(&client, errorSignal, this, [&client](QAbstractSocket::SocketError error) {
                qInfo() << "WSS client error:" << error << client.errorString();
            });
            client.open(url);
            if (expected) {
                QTRY_COMPARE(connected.size(), 1);
                QTRY_VERIFY(wss.hasPendingConnections());
                auto* peer = wss.nextPendingConnection();
                peer->close();
                peer->deleteLater();
            } else {
                QTRY_VERIFY(!sslErrors.isEmpty());
                QVERIFY(connected.isEmpty());
            }
        };
        const auto localhost = QStringLiteral("localhost");
        const auto wrongHost = QStringLiteral("127.0.0.1");
        checkHttps(localhost, false);
        checkWss(localhost, false);

        QVERIFY(Mattermost::installBundledCaCertificates());
        const auto config = QSslConfiguration::defaultConfiguration();
        QCOMPARE(config.caCertificates().count(ca), 1);
        QCOMPARE(config.peerVerifyMode(), previous.peerVerifyMode());
        for (const auto& certificate : system)
            QVERIFY(config.caCertificates().contains(certificate));
        for (const auto& certificate : previous.caCertificates())
            QVERIFY(config.caCertificates().contains(certificate));

        checkHttps(localhost, true);
        checkWss(localhost, true);
        checkHttps(wrongHost, false);
        checkWss(wrongHost, false);
    }
};

QTEST_GUILESS_MAIN(BundledCaTest)
#include "BundledCaTest.moc"
