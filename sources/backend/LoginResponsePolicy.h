#pragma once

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QString>
#include <QStringList>
#include <QMetaEnum>

namespace Mattermost {

struct LoginFailure {
    QString summary;
    QString details;
    QString duplicateAccountId = {};
    bool unavailable = false;
};

inline LoginFailure describeLoginFailure(QNetworkReply::NetworkError error,
                                         int httpStatus, const QJsonDocument& document,
                                         const QStringList& tlsErrors = {},
                                         const QStringList& secrets = {})
{
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("LoginResponsePolicy", text);
    };
    QString summary;
    if (error == QNetworkReply::SslHandshakeFailedError)
        summary = tlsErrors.isEmpty() ? tr("Secure connection failed.")
                                      : tr("TLS certificate verification failed.");
    else if (httpStatus == 401)
        summary = tr("Authentication failed.");
    else if (httpStatus == 403)
        summary = tr("Access denied.");
    else if (httpStatus == 400)
        summary = tr("Server rejected the request.");
    else if (httpStatus >= 500)
        summary = tr("Server error.");
    else if (httpStatus == 408 || error == QNetworkReply::TimeoutError)
        summary = tr("Server connection timed out.");
    else if (httpStatus >= 400)
        summary = tr("Unexpected server error.");
    else if (error != QNetworkReply::NoError && httpStatus == 0)
        summary = tr("Unable to connect to server.");
    else
        summary = tr("Invalid server response.");

    QStringList lines;
    if (httpStatus > 0)
        lines.append(QStringLiteral("HTTP %1").arg(httpStatus));
    if (error != QNetworkReply::NoError) {
        const auto key = QMetaEnum::fromType<QNetworkReply::NetworkError>().valueToKey(error);
        lines.append(key ? QString::fromLatin1(key) : QString::number(int(error)));
    }
    lines.append(tlsErrors);
    if (httpStatus >= 400 && document.isObject()) {
        const auto body = document.object();
        // Never dump a response body or headers; only recognized API fields.
        const auto id = body.value(QStringLiteral("id")).toString();
        if (id.startsWith(QStringLiteral("api."))) {
            lines.append(id);
            lines.append(body.value(QStringLiteral("message")).toString());
        }
    }
    QString details = lines.join(QLatin1Char('\n'));
    for (const auto& secret : secrets) {
        if (!secret.isEmpty())
            details.replace(secret, QStringLiteral("[redacted]"));
    }
    return {summary, details.left(4096), {},
            httpStatus != 401 || error == QNetworkReply::SslHandshakeFailedError};
}

struct LoginResponseValidation {
    bool accepted = false;
    bool retryable = false;
};

// A saved token is *not* proof that /users/me succeeded. In particular,
// QJsonDocument::object() returns an empty object after an offline response.
inline LoginResponseValidation validateLoginResponse(
    QNetworkReply::NetworkError error,
    int httpStatus,
    const QJsonDocument& document,
    bool savedToken = false)
{
    const bool validIdentity = document.isObject()
        && !document.object().value(QStringLiteral("id")).toString().isEmpty();
    if (error == QNetworkReply::NoError && httpStatus >= 200 && httpStatus < 300
        && validIdentity) {
        return {true, false};
    }

    // A lost route, timeout or transient server failure may recover without
    // user input. Expired/invalid credentials are never retried indefinitely.
    const bool transientHttp = httpStatus == 408 || httpStatus == 429
        || httpStatus >= 500;
    const bool transportFailure = httpStatus == 0
        && error != QNetworkReply::NoError;

    // Outside a corporate VPN the proxy/filter may generate 403/404 even
    // though the saved session is valid. Those statuses cannot prove token
    // expiry; keep retrying rather than replacing the login UI with a prompt.
    // A 401 is authoritative only with a recognizable Mattermost API error,
    // not an HTML login page or a generic JSON response from a gateway.
    const QJsonObject body = document.isObject() ? document.object()
                                                 : QJsonObject();
    const bool mattermostAuthError = httpStatus == 401
        && body.value(QStringLiteral("status_code")).toInt() == 401
        && body.value(QStringLiteral("id")).toString()
               .startsWith(QStringLiteral("api."));
    // Even a nominal HTTP 200 can be a gateway landing page with no valid
    // Mattermost identity. While restoring an existing saved token, only a
    // recognizable Mattermost authentication rejection is definitive.
    // Everything else remains Unavailable until the VPN/route recovers.
    if (savedToken)
        return {false, !mattermostAuthError};
    return {false, transientHttp || transportFailure};
}

} // namespace Mattermost
