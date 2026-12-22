// SPDX-License-Identifier: MIT
#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSocketNotifier>
#include <QWebSocket>
#include <QWebSocketServer>
#include <cstdio>
#include <unistd.h>

// Control via pipes only. Never print authentication messages.
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QWebSocketServer server(QStringLiteral("fixture"), QWebSocketServer::NonSecureMode);
    if (!server.listen(QHostAddress::LocalHost, 0)) return 1;
    std::printf("%u\n", unsigned(server.serverPort()));
    std::fflush(stdout);
    QPointer<QWebSocket> active;
    int generation = 0;
    const auto hello = [&] {
        const QJsonObject data{{"connection_id", generation < 3 ? "stream-a" : "stream-b"}};
        const QJsonObject event{{"event", "hello"}, {"seq", generation == 2 ? 1 : 0}, {"data", data}};
        active->sendTextMessage(QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
    };
    QObject::connect(&server, &QWebSocketServer::newConnection, &app, [&] {
        auto* socket = server.nextPendingConnection();
        active = socket;
        ++generation;
        QObject::connect(socket, &QWebSocket::disconnected, socket, &QObject::deleteLater);
        QObject::connect(socket, &QWebSocket::textMessageReceived, socket, [&, socket](const QString& text) {
            const auto request = QJsonDocument::fromJson(text.toUtf8()).object();
            if (socket != active || request.value("action").toString() != "authentication_challenge") return;
            const QJsonObject ack{{"seq_reply", request.value("seq")}, {"status", "OK"}};
            socket->sendTextMessage(QString::fromUtf8(QJsonDocument(ack).toJson(QJsonDocument::Compact)));
            if (generation == 1) hello();
            std::puts("challenge");
            std::fflush(stdout);
        });
    });
    QSocketNotifier input(STDIN_FILENO, QSocketNotifier::Read);
    QObject::connect(&input, &QSocketNotifier::activated, &app, [&] {
        char command = 0;
        if (::read(STDIN_FILENO, &command, 1) != 1) return app.quit();
        if (!active) return app.exit(2);
        if (command == 'd') active->abort();
        else if (command == 'h') hello();
        else app.exit(3);
    });
    return app.exec();
}
