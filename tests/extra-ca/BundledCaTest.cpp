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

#ifdef Q_OS_MACOS
#include <QProcess>
#include <QTemporaryDir>
#endif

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
#ifdef Q_OS_MACOS
    void diagnoseMacTrust()
    {
        // Keep the actual trustAndTransport() assertions unchanged. These
        // probes compare Apple trust evaluation with a real Qt HTTPS handshake.
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto run = [&](const QString& program, const QStringList& args) {
            QProcess process;
            process.setWorkingDirectory(temp.path());
            process.setProcessChannelMode(QProcess::MergedChannels);
            process.start(program, args);
            if (!process.waitForStarted() || !process.waitForFinished(30000)) {
                qWarning() << program << args << process.errorString();
                return false;
            }
            qInfo().noquote() << program << args << "exit:" << process.exitCode()
                              << QString::fromLocal8Bit(process.readAll());
            return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        };

        const auto probe = [&](const QString& label, const QString& caPath,
                               const QString& leafPath, const QString& keyPath) {
            qInfo() << "macOS trust probe:" << label;
            const auto native = [&](const QString& policy, const QStringList& extra) {
                return run(QStringLiteral("/usr/bin/security"),
                           QStringList{QStringLiteral("verify-cert"), QStringLiteral("-c"), leafPath,
                                       QStringLiteral("-r"), caPath, QStringLiteral("-p"), policy,
                                       QStringLiteral("-N"), QStringLiteral("-L"), QStringLiteral("-v")} + extra);
            };
            const bool basic = native(QStringLiteral("basic"), {});
            const bool ssl = native(QStringLiteral("ssl"),
                                    {QStringLiteral("-n"), QStringLiteral("localhost")});

            const QSslCertificate ca(fixture(caPath));
            const QSslCertificate leaf(fixture(leafPath));
            const QSslKey key(fixture(keyPath), QSsl::Rsa);
            QVERIFY(!ca.isNull());
            QVERIFY(!leaf.isNull());
            QVERIFY(!key.isNull());
            auto serverConfig = QSslConfiguration::defaultConfiguration();
            serverConfig.setLocalCertificate(leaf);
            serverConfig.setPrivateKey(key);
            serverConfig.setPeerVerifyMode(QSslSocket::VerifyNone);
            HttpsServer server;
            server.config = serverConfig;
            QVERIFY(server.listen(QHostAddress::LocalHost));

            // Explicit root only, matching security verify-cert -r/-N.
            // The existing test also covers default trust plus bundled roots.
            auto clientConfig = QSslConfiguration::defaultConfiguration();
            clientConfig.setCaCertificates({ca});
            QNetworkRequest request(QUrl(QStringLiteral("https://localhost:%1/").arg(server.serverPort())));
            request.setSslConfiguration(clientConfig);
            QNetworkAccessManager manager;
            manager.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
            auto* reply = manager.get(request);
            connect(reply, &QNetworkReply::sslErrors, this, [](const QList<QSslError>& errors) {
                for (const auto& error : errors)
                    qInfo() << "Qt explicit CA TLS error:" << error.error() << error.errorString()
                            << error.certificate().subjectInfo(QSslCertificate::CommonName);
            });
            QSignalSpy finished(reply, &QNetworkReply::finished);
            const bool completed = reply->isFinished() || finished.wait(10000);
            const bool https = completed && reply->error() == QNetworkReply::NoError
                && reply->readAll() == QByteArray("OK");
            qInfo() << "macOS trust comparison:" << label << "native basic:" << basic
                    << "native SSL:" << ssl << "Qt HTTPS:" << https
                    << "completed:" << completed << reply->error() << reply->errorString();
        };

        probe(QStringLiteral("checked-in 2020-2045"),
              QFINDTESTDATA("ca.pem"), QFINDTESTDATA("leaf.pem"), QFINDTESTDATA("leaf-key.pem"));

        // The checked-in CA signing key was discarded. Generate a fresh
        // synthetic CA and one shared leaf key/CSR. Only the leaf validity and
        // unique certificate serial differ; no system trust settings are changed.
        QFile config(temp.filePath(QStringLiteral("openssl.cnf")));
        QVERIFY(config.open(QIODevice::WriteOnly));
        const QByteArray configData = R"(
[req]
distinguished_name = dn
[dn]
commonName = Local TLS diagnostic
[root]
basicConstraints = critical,CA:TRUE,pathlen:0
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
[leaf]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature,keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = DNS:localhost
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
)";
        QCOMPARE(config.write(configData), qint64(configData.size()));
        config.close();

        const QString openssl = QStringLiteral("/usr/bin/openssl");
        QVERIFY(run(openssl, {QStringLiteral("req"), QStringLiteral("-new"),
                             QStringLiteral("-x509"), QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
                             QStringLiteral("-nodes"), QStringLiteral("-sha256"),
                             QStringLiteral("-config"), QStringLiteral("openssl.cnf"),
                             QStringLiteral("-extensions"), QStringLiteral("root"),
                             QStringLiteral("-subj"), QStringLiteral("/CN=Local TLS diagnostic CA"),
                             QStringLiteral("-days"), QStringLiteral("10000"),
                             QStringLiteral("-set_serial"), QStringLiteral("1"),
                             QStringLiteral("-keyout"), QStringLiteral("ca.key"),
                             QStringLiteral("-out"), QStringLiteral("ca.pem")}));
        QVERIFY(run(openssl, {QStringLiteral("req"), QStringLiteral("-new"),
                             QStringLiteral("-newkey"), QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
                             QStringLiteral("-config"), QStringLiteral("openssl.cnf"),
                             QStringLiteral("-subj"), QStringLiteral("/CN=localhost"),
                             QStringLiteral("-keyout"), QStringLiteral("leaf.key"),
                             QStringLiteral("-out"), QStringLiteral("leaf.csr")}));
        const auto sign = [&](const QString& days, const QString& serial, const QString& path) {
            return run(openssl, {QStringLiteral("x509"), QStringLiteral("-req"),
                                 QStringLiteral("-in"), QStringLiteral("leaf.csr"),
                                 QStringLiteral("-CA"), QStringLiteral("ca.pem"),
                                 QStringLiteral("-CAkey"), QStringLiteral("ca.key"),
                                 QStringLiteral("-set_serial"), serial, QStringLiteral("-days"), days,
                                 QStringLiteral("-sha256"), QStringLiteral("-extfile"),
                                 QStringLiteral("openssl.cnf"), QStringLiteral("-extensions"),
                                 QStringLiteral("leaf"), QStringLiteral("-out"), path});
        };
        QVERIFY(sign(QStringLiteral("90"), QStringLiteral("2"), QStringLiteral("short.pem")));
        QVERIFY(sign(QStringLiteral("9125"), QStringLiteral("3"), QStringLiteral("long.pem")));
        for (const auto& name : {QStringLiteral("short.pem"), QStringLiteral("long.pem")})
            probe(name, temp.filePath(QStringLiteral("ca.pem")), temp.filePath(name),
                  temp.filePath(QStringLiteral("leaf.key")));
    }
#endif

    void trustAndTransport()
    {
        QVERIFY2(QSslSocket::supportsSsl(), "Qt TLS backend required");
        const QSslCertificate ca(fixture(QFINDTESTDATA("ca.pem")));
        const QSslCertificate leaf(fixture(QFINDTESTDATA("leaf.pem")));
        const QSslKey key(fixture(QFINDTESTDATA("leaf-key.pem")), QSsl::Rsa);
        QVERIFY(!ca.isNull());
        QVERIFY(!leaf.isNull());
        QVERIFY(!key.isNull());
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
        qInfo() << "TLS backend:" << QSslSocket::activeBackend()
                << "available:" << QSslSocket::availableBackends();
#endif
        qInfo() << "TLS build:" << QSslSocket::sslLibraryBuildVersionString()
                << "runtime:" << QSslSocket::sslLibraryVersionString();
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
