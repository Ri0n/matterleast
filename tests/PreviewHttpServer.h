// SPDX-License-Identifier: MIT
#pragma once

#include <QBuffer>
#include <QHostAddress>
#include <QImage>
#include <QPointer>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QVariant>

namespace Mattermost::Test {

// A tiny real HTTP endpoint for automatic image-preview demand tests.
class PreviewHttpServer final : public QTcpServer
{
public:
    explicit PreviewHttpServer(QSize size = QSize(12, 8))
    {
        QImage raster(size, QImage::Format_ARGB32);
        raster.fill(Qt::blue);
        QBuffer buffer(&png_);
        if (!buffer.open(QIODevice::WriteOnly) || !raster.save(&buffer, "PNG"))
            return;
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    if (socket->property("replied").toBool()) return;
                    auto bytes = socket->property("incoming").toByteArray() + socket->readAll();
                    socket->setProperty("incoming", bytes);
                    if (!bytes.contains("\r\n\r\n")) return;
                    socket->setProperty("replied", true);
                    requests.append(QString::fromLatin1(bytes.split(' ').value(1)));
                    if (!holdPath.isEmpty() && requests.last() == holdPath) {
                        held = socket;
                        return;
                    }
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                                  "Cache-Control: no-store\r\nConnection: close\r\nContent-Length: "
                                  + QByteArray::number(png_.size()) + "\r\n\r\n" + png_);
                    socket->disconnectFromHost();
                });
            }
        });
        listen(QHostAddress::LocalHost);
    }

    QString host() const
    {
        return QStringLiteral("http://127.0.0.1:%1/").arg(serverPort());
    }

    void failHeld()
    {
        if (!held) return;
        held->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
        held->disconnectFromHost();
        held.clear();
    }

    QStringList requests;
    QString holdPath;
    QPointer<QTcpSocket> held;

private:
    QByteArray png_;
};

} // namespace Mattermost::Test
