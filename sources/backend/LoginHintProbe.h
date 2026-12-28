// SPDX-License-Identifier: MIT
#pragma once
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>
#include <functional>

namespace Mattermost {
class LoginHintProbe final : public QObject
{
public:
    explicit LoginHintProbe(QObject* parent = nullptr) : QObject(parent) {}
    static QString genericHint() { return QCoreApplication::translate("LoginHintProbe", "Username or email"); }
    struct PasswordMethods {
        bool email, username, ldap;
        bool available() const { return email || username || ldap; }
    };
    static PasswordMethods passwordMethods(const QJsonObject& config)
    {
        const auto flag = [&config](const char* key) {
            const auto value = config.value(QLatin1String(key));
            return value.toBool() || value.toString().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
        };
        return {flag("EnableSignInWithEmail"), flag("EnableSignInWithUsername"),
                flag("EnableLdap") || flag("EnableSignInWithLDAP")};
    }
    static QString hint(const QJsonObject& config)
    {
        const auto [email, username, ldap] = passwordMethods(config);
        if (ldap && !email && !username) {
            const QString label = config.value(QStringLiteral("LdapLoginFieldName")).toString().simplified();
            return label.isEmpty() ? QCoreApplication::translate("LoginHintProbe", "LDAP login") : label.left(80);
        }
        if (email && !username && !ldap && config.contains(QStringLiteral("EnableSignInWithUsername")))
            return QCoreApplication::translate("LoginHintProbe", "Email");
        if (username && !email && !ldap && config.contains(QStringLiteral("EnableSignInWithEmail")))
            return QCoreApplication::translate("LoginHintProbe", "Username");
        return genericHint();
    }
    void cancel()
    {
        ++generation_;
        if (reply_) reply_->abort();
    }
    void request(const QString& server, std::function<void(const QString&)> done,
                 std::function<void(const QJsonObject&)> configReady = {})
    {
        cancel();
        done(genericHint());
        auto url = QUrl(server.trimmed());
        if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
            || (url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")))
            return;
        auto path = url.path();
        while (path.endsWith(QLatin1Char('/'))) path.chop(1);
        url.setPath(path + QStringLiteral("/api/v4/config/client"));
        url.setQuery(QStringLiteral("format=old"));
        url.setFragment(QString());
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setRawHeader("Accept", "application/json");
        const auto generation = generation_;
        auto* reply = manager_.get(request);
        reply_ = reply;
        reply->setReadBufferSize(128 * 1024 + 1);
        connect(reply, &QNetworkReply::readyRead, this, [reply] {
            if (reply->bytesAvailable() > 128 * 1024) reply->abort();
        });
        QTimer::singleShot(5000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
        connect(reply, &QNetworkReply::finished, this, [this, reply, generation, done = std::move(done), configReady] {
            if (generation == generation_ && reply->error() == QNetworkReply::NoError
                && reply->bytesAvailable() <= 128 * 1024) {
                const auto config = QJsonDocument::fromJson(reply->readAll()).object();
                done(hint(config));
                if (configReady && generation == generation_) configReady(config);
            }
            reply->deleteLater();
        });
    }
private:
    QNetworkAccessManager manager_;
    QPointer<QNetworkReply> reply_;
    quint64 generation_ = 0;
};
} // namespace Mattermost
