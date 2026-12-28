// SPDX-License-Identifier: MIT
#pragma once

#include "backend/types/BackendLoginData.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QNetworkAccessManager>
#include <QNetworkCookie>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <functional>

namespace Mattermost {

// A login belongs to one dialog, one HTTPS base URL and one browser round trip.
class DesktopSso final : public QObject {
public:
    explicit DesktopSso(QObject* parent) : QObject(parent)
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
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, this, [this] { finish({}); });
    }

    static QUrl baseUrl(const QString& input)
    {
        QUrl url(input.trimmed(), QUrl::StrictMode);
        if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty()
            || url.authority().contains('@') || url.hasQuery() || url.hasFragment()
            || url.path().contains('\\') || url.adjusted(QUrl::NormalizePathSegments) != url)
            return {};
        url = url.adjusted(QUrl::StripTrailingSlash);
        if (url.path() == "/") url.setPath(QString());
        return url;
    }

    static QStringList providers(const QJsonObject& config)
    {
        QStringList paths;
        const auto add = [&](const char* flag, const char* path) {
            const auto value = config.value(QLatin1String(flag));
            if (value.toBool() || value.toString() == "true") paths.append(QString::fromLatin1(path));
        };
        add("EnableSaml", "/login/sso/saml");
        add("EnableSignUpWithOpenId", "/oauth/openid/login");
        add("EnableSignUpWithOffice365", "/oauth/office365/login");
        add("EnableSignUpWithGitLab", "/oauth/gitlab/login");
        add("EnableSignUpWithGoogle", "/oauth/google/login");
        return paths;
    }

    static QString code(const QUrl& base, const QString& state, QUrl url)
    {
        if (base.isEmpty() || state.isEmpty() || !url.isValid() || url.hasFragment()
            || (url.scheme() != "mattermost" && url.scheme() != "https")) return {};
        const QUrlQuery query(url);
        url.setScheme("https");
        url.setQuery(QString());
        if (url != endpoint(base, "/login/desktop")
            || query.allQueryItemValues("client_token") != QStringList{state}) return {};
        const auto values = query.allQueryItemValues("server_token", QUrl::FullyDecoded);
        if (values.size() != 1 || values.first().size() > 1024) return {};
        return values.first();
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

    QUrl begin(const QUrl& server, const QString& path, std::function<void(BackendLoginData)> completed)
    {
        stop();
        base = server;
        done = std::move(completed);
        quint32 random[8];
        QRandomGenerator::system()->fillRange(random);
        state = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(random), sizeof random).toHex());
        // A pasted return URL still works on systems without a registered protocol handler.
        listener.listen(socketName(state));
        deadline.start(180000);
        auto url = endpoint(base, path);
        url.setQuery("desktop_token=" + state);
        return url;
    }

    void stop()
    {
        done = {};
        state.clear();
        listener.close();
        deadline.stop();
        if (pending) pending->abort();
    }

    bool receive(const QUrl& url)
    {
        const auto token = code(base, state, url);
        if (token.isEmpty()) return false;
        state.clear();
        listener.close();
        deadline.start(15000);
        QNetworkRequest request(endpoint(base, "/api/v4/users/login/desktop_token"));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        auto* reply = network.post(request, QJsonDocument(QJsonObject{{"token", token}}).toJson(QJsonDocument::Compact));
        pending = reply;
        reply->setReadBufferSize(256 * 1024);
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            reply->deleteLater();
            if (pending != reply || !done) return;
            pending = nullptr;
            BackendLoginData credentials;
            if (reply->error() == QNetworkReply::NoError
                && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
                const auto user = QJsonDocument::fromJson(reply->readAll()).object();
                credentials.domain = base.toString();
                credentials.username = user.value("username").toString();
                credentials.token = QString::fromLatin1(reply->rawHeader("Token"));
                if (credentials.token.isEmpty()) {
                    for (const auto& cookie : reply->header(QNetworkRequest::SetCookieHeader).value<QList<QNetworkCookie>>())
                        if (cookie.name() == "MMAUTHTOKEN") credentials.token = QString::fromLatin1(cookie.value());
                }
                if (user.value("id").toString().isEmpty() || credentials.username.isEmpty()
                    || credentials.token.isEmpty()) credentials = {};
            }
            finish(credentials);
        });
        return true;
    }

private:
    static QString socketName(const QString& state)
    {
        return "ml-sso-" + QString::fromLatin1(QCryptographicHash::hash(state.toLatin1(),
            QCryptographicHash::Sha256).toHex().left(32));
    }
    static QUrl endpoint(QUrl url, const QString& path)
    {
        url.setPath(url.path() + path);
        return url;
    }
    void finish(const BackendLoginData& credentials)
    {
        auto callback = std::move(done);
        stop();
        if (callback) callback(credentials);
    }
    QUrl base;
    QString state;
    QLocalServer listener;
    QTimer deadline;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> pending;
    std::function<void(BackendLoginData)> done;
};
} // namespace Mattermost
