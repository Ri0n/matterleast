#pragma once

#include <QList>
#include <QNetworkCookie>
#include <QNetworkRequest>
#include <QString>

namespace Mattermost {

// The HTTP identity of exactly one authenticated server session. No global
// credentials, shared cookie jar, or implicit current-server lookup.
//
// Multiple Backends must use different instances. Account requests must
// explicitly bind to their owner's context; unbound transports are anonymous.
class NetworkSessionContext final
{
public:
    void setHost(const QString& host);
    const QString& host() const { return host_; }

    void setToken(const QString& token) { token_ = token; }
    const QString& token() const { return token_; }
    void clearToken();
    bool retired() const { return retired_; }
    void retire() { retired_ = true; clearToken(); }
    // Stable opaque disk-cache namespace; never use a raw URL or login as a path.
    QString cachePartitionId(const QString& accountIdentity) const;
    void updateSessionCookies(const QList<QNetworkCookie>& cookies);
    // Ignore Set-Cookie from a redirect or response on another origin.
    bool updateSessionCookiesFrom(const QUrl& responseUrl,
                                  const QList<QNetworkCookie>& cookies);

    QNetworkRequest request(const QString& urlRoot, const QString& path,
                            bool useCache = false) const;
    // Stateless transport policy for callers with no authenticated account.
    // Never synthesizes Cookie, Authorization or CSRF credentials.
    static void applyClientProfile(QNetworkRequest& request);
    void applyDesktopProfile(QNetworkRequest& request) const;
    void applyDesktopMutationProfile(QNetworkRequest& request) const;

private:
    bool isMattermostOrigin(const QUrl& url) const;
    QByteArray cookieHeaderValue() const;
    QByteArray csrfToken() const;

    QString host_;
    QString token_;
    QList<QNetworkCookie> cookies_;
    bool retired_ = false;
};

} // namespace Mattermost
