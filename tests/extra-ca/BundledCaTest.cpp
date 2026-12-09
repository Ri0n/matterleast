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
#include <QSslSocket>
#include <QTcpServer>
#include <QWebSocket>
#include <QWebSocketServer>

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
        const QSslCertificate ca(fixture(QFINDTESTDATA("ca.pem")));
        const QSslCertificate leaf(fixture(QFINDTESTDATA("leaf.pem")));
        const QSslKey key(fixture(QFINDTESTDATA("leaf-key.pem")), QSsl::Rsa);
        QVERIFY(!ca.isNull());
        QVERIFY(!leaf.isNull());
        QVERIFY(!key.isNull());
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
            QTRY_VERIFY(reply->isFinished());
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
