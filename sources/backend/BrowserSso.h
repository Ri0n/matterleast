// SPDX-License-Identifier: MIT
#pragma once

#include "backend/types/BackendLoginData.h"
#include "LoginHintProbe.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkCookie>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QTimer>
#include <QUrlQuery>
#include <functional>

namespace Mattermost {

// A login belongs to one dialog, one HTTPS base URL and one browser round trip.
class BrowserSso : public QObject {
public:
    explicit BrowserSso(QObject* parent) : QObject(parent)
    {
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, this, [this] { finish({}); });
    }

    ~BrowserSso() override { stop(); }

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

    static bool autoStart(const QJsonObject& config, const QStringList& paths)
    {
        return paths.size() == 1 && !LoginHintProbe::passwordMethods(config).available();
    }

    static QString providerName(const QString& route)
    {
        if (route.endsWith("/saml")) return QStringLiteral("SAML");
        if (route.endsWith("/openid/login")) return QStringLiteral("OpenID Connect");
        if (route.endsWith("/office365/login")) return QStringLiteral("Microsoft 365");
        if (route.endsWith("/gitlab/login")) return QStringLiteral("GitLab");
        if (route.endsWith("/google/login")) return QStringLiteral("Google");
        return {};
    }

    static QString code(const QUrl& base, const QString& state, QUrl url)
    {
        if (url.toEncoded().size() > 8192 || base.isEmpty() || state.isEmpty() || !url.isValid() || url.hasFragment()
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

    bool awaitingReturn() const { return !state.isEmpty(); }

    QUrl begin(const QUrl& server, const QString& path, std::function<void(BackendLoginData)> completed)
    {
        stop();
        base = server;
        done = std::move(completed);
        quint32 random[8];
        QRandomGenerator::system()->fillRange(random);
        state = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(random), sizeof random).toHex());
        callbackStateChanged(state);
        deadline.start(180000);
        auto url = endpoint(base, path);
        url.setQuery("desktop_token=" + state);
        return url;
    }

    void stop()
    {
        done = {};
        state.clear();
        callbackStateChanged({});
        deadline.stop();
        if (auto* reply = pending.data()) {
            pending = nullptr;
            reply->abort();
        }
    }

    bool receive(const QUrl& url)
    {
        const auto token = code(base, state, url);
        if (token.isEmpty()) return false;
        state.clear();
        callbackStateChanged({});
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
    virtual void callbackStateChanged(const QString&) {}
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
    QTimer deadline;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> pending;
    std::function<void(BackendLoginData)> done;
};
} // namespace Mattermost
