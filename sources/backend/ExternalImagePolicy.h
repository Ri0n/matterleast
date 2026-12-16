// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QUrl>
#include <QString>
#include <QJsonValue>
#include <QVariant>
#include <QNetworkRequest>
#include "NetworkRequest.h"

namespace Mattermost::ExternalImagePolicy {

enum class ProxyMode { Unknown, Enabled, Disabled };
inline ProxyMode proxyMode(const QJsonValue& value)
{
    const QString setting = value.toVariant().toString();
    if (setting == QLatin1String("true")) return ProxyMode::Enabled;
    if (setting == QLatin1String("false")) return ProxyMode::Disabled;
    return ProxyMode::Unknown;
}

// A message URL is not a file ID, a local resource or an authorized emoji.
// The server's image proxy enforces its own destination admission policy.
inline QUrl url(const QString& source)
{
    QUrl result(source, QUrl::StrictMode);
    if (source.size() > 4096 || !result.isValid() || result.host().isEmpty()
        || !result.userInfo().isEmpty()
        || (result.scheme() != QLatin1String("https") && result.scheme() != QLatin1String("http"))
        || result.path().startsWith(QLatin1String("/api/v4/files/")))
        return {};
    result.setFragment(QString());
    return result;
}

inline QString proxyPath(const QUrl& source)
{
    return QStringLiteral("image?url=") + QString::fromLatin1(
        QUrl::toPercentEncoding(source.toString(QUrl::FullyEncoded)));
}

inline QNetworkRequest proxyRequest(const NetworkSessionContext& session, const QUrl& source)
{
    QNetworkRequest request = NetworkRequest(session, proxyPath(source), false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    return request;
}

inline bool directAllowed(const QUrl& source, ProxyMode mode, bool optIn)
{
    return mode == ProxyMode::Disabled && optIn && source.scheme() == QLatin1String("https");
}

inline QNetworkRequest directRequest(const QUrl& source)
{
    QNetworkRequest request(source);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    return request;
}
}
