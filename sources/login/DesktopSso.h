// SPDX-License-Identifier: MIT
#pragma once
#include "backend/BrowserSso.h"
#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>

namespace Mattermost {
class DesktopSso final : public BrowserSso {
public:
    explicit DesktopSso(QObject* parent) : BrowserSso(parent)
    {
        listener.setSocketOptions(QLocalServer::UserAccessOption);
        connect(&listener, &QLocalServer::newConnection, this, [this] {
            while (auto* peer = listener.nextPendingConnection()) {
                peer->setReadBufferSize(8193);
                connect(peer, &QLocalSocket::disconnected, peer, &QObject::deleteLater);
                const auto read = [this, peer] {
                    if (peer->canReadLine()) {
                        const auto line = peer->readLine(8193).trimmed();
                        if (receive(QUrl::fromEncoded(line, QUrl::StrictMode)))
                            peer->write("ok");
                        peer->disconnectFromServer();
                    } else if (peer->bytesAvailable() > 8192) {
                        peer->abort();
                    }
                };
                connect(peer, &QLocalSocket::readyRead, peer, read);
                QTimer::singleShot(3000, peer, &QObject::deleteLater);
                read();
            }
        });
    }

    // Only route callbacks to an already listening attempt. Never start an account from a URL.
    static bool forward(const QString& argument)
    {
        if (!argument.startsWith("mattermost://", Qt::CaseInsensitive)) return false;
        const QUrl url(argument, QUrl::StrictMode);
        if (!url.path().endsWith("/login/desktop")) return false;
        const auto state = QUrlQuery(url).queryItemValue("client_token");
        static const QRegularExpression valid(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (!valid.match(state).hasMatch() || url.toEncoded().size() > 8192) return true;
        QLocalSocket socket;
        socket.connectToServer(socketName(state));
        if (socket.waitForConnected(1000)) {
            socket.write(url.toEncoded() + '\n');
            // Closing a Windows pipe immediately after writing may discard an
            // unread callback. Keep the sender alive until the receiver replies.
            socket.waitForBytesWritten(1000);
            if (!socket.bytesAvailable()) socket.waitForReadyRead(3000);
        }
        return true;
    }

private:
    void callbackStateChanged(const QString& nonce) override
    {
        listener.close();
        if (!nonce.isEmpty()) listener.listen(socketName(nonce));
    }
    static QString socketName(const QString& state)
    {
        return "ml-sso-" + QString::fromLatin1(QCryptographicHash::hash(state.toLatin1(),
            QCryptographicHash::Sha256).toHex().left(32));
    }
    QLocalServer listener;
};
} // namespace Mattermost
