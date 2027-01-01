#include <QtTest>

#include <QHttpMultiPart>
#include <QNetworkCookie>
#include <QSslConfiguration>
#include <QUrlQuery>
#include "backend/ExternalImagePolicy.h"

#include "backend/NetworkRequest.h"
#include "backend/NetworkSessionContext.h"

using namespace Mattermost;

class NetworkRequestTest : public QObject
{
    Q_OBJECT
    NetworkSessionContext session;

private slots:
    void init()
    {
        session.clearToken();
        session.setHost(QStringLiteral("https://chat.example.test/"));
    }

    void formDataUsesMatchingTokenBoundary()
    {
        QByteArray previous;
        for (const auto& path : {QStringLiteral("files"), QStringLiteral("uploads/session")}) {
            NetworkRequest request(session, path);
            QHttpMultiPart body(QHttpMultiPart::FormDataType);
            request.setFormDataBoundary(body);
            const auto boundary = body.boundary();
            QVERIFY(boundary.size() >= 27 && boundary.size() <= 70);
            QVERIFY(boundary != previous);
            for (const char c : boundary)
                QVERIFY(c == '-' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'));
            QCOMPARE(request.rawHeader("Content-Type"), QByteArray("multipart/form-data; boundary=") + boundary);
            previous = boundary;
        }
    }

    void appliesOfficialDesktopProfile()
    {
        NetworkRequest request(session, QStringLiteral("users/me"));

        QCOMPARE(request.rawHeader("X-Requested-With"),
                 QByteArray("XMLHttpRequest"));
        QCOMPARE(request.rawHeader("Accept"), QByteArray("*/*"));
        QVERIFY(!request.rawHeader("Accept-Language").isEmpty());

        const QByteArray userAgent = request.rawHeader("User-Agent");
        QVERIFY(userAgent.contains("Mattermost/6.3.0"));
        QVERIFY(userAgent.contains("Electron/43.0.0"));
        QVERIFY(userAgent.contains("Chrome/150.0.7871.46"));

        QVERIFY(request.attribute(QNetworkRequest::Http2AllowedAttribute)
                    .toBool());
        QCOMPARE(
            request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
            static_cast<int>(QNetworkRequest::NoLessSafeRedirectPolicy));
        QCOMPARE(request.sslConfiguration().protocol(),
                 QSsl::TlsV1_2OrLater);
    }

    void externalImageTransportRespectsServerModeAndCredentialBoundary()
    {
        using namespace ExternalImagePolicy;
        const auto image = url(QStringLiteral("https://image.example.test/picture.png?first=a%2Bb&second=2"));
        QVERIFY(!image.isEmpty());
        QVERIFY(url(QStringLiteral("file:///private.png")).isEmpty());
        QVERIFY(url(QStringLiteral("data:image/png;base64,AAAA")).isEmpty());
        QVERIFY(url(QStringLiteral("https://user@image.example.test/picture.png")).isEmpty());
        QVERIFY(url(QStringLiteral("https://chat.example.test/api/v4/files/unknown")).isEmpty());
        const auto enabled = proxyMode(QJsonValue(QStringLiteral("true")));
        const auto disabled = proxyMode(QJsonValue(QStringLiteral("false")));
        QVERIFY(!directAllowed(image, enabled, true));
        QVERIFY(!directAllowed(image, ProxyMode::Unknown, true));
        QVERIFY(!directAllowed(image, disabled, false));
        QVERIFY(directAllowed(image, disabled, true));
        QVERIFY(!directAllowed(url(QStringLiteral("http://image.example.test/picture.png")), disabled, true));
        session.setHost(QStringLiteral("https://chat.example.test/prefix/"));
        session.setToken(QStringLiteral("synthetic-session-token"));
        const auto proxy = proxyRequest(session, image);
        QCOMPARE(proxy.url().path(), QStringLiteral("/prefix/api/v4/image"));
        QCOMPARE(QUrlQuery(proxy.url()).queryItemValue(QStringLiteral("url"), QUrl::FullyDecoded),
                 image.toString(QUrl::FullyEncoded));
        QCOMPARE(proxy.rawHeader("Cookie"), QByteArray("MMAUTHTOKEN=synthetic-session-token"));
        QCOMPARE(proxy.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::ManualRedirectPolicy));
        const auto direct = directRequest(image);
        QCOMPARE(direct.url(), image);
        QVERIFY(!direct.hasRawHeader("Cookie"));
        QVERIFY(!direct.hasRawHeader("Authorization"));
        QVERIFY(!direct.hasRawHeader("Referer"));
        QCOMPARE(direct.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::SameOriginRedirectPolicy));
        QCOMPARE(direct.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(),
                 int(QNetworkRequest::Manual));
    }

    void callsPluginRequestUsesServerRootNotApiV4()
    {
        const QString relative = QStringLiteral("plugins/com.mattermost.calls/config");
        NetworkRequest request(session, QString(), relative);
        QCOMPARE(request.url(),
                 QUrl(QStringLiteral(
                     "https://chat.example.test/plugins/com.mattermost.calls/config")));
        session.setHost(QStringLiteral("https://chat.example.test/mattermost/"));
        NetworkRequest prefixed(session, QString(), relative);
        QCOMPARE(prefixed.url(), QUrl(QStringLiteral(
                     "https://chat.example.test/mattermost/plugins/com.mattermost.calls/config")));
    }

    void preservesEndpointSpecificHeaders()
    {
        QNetworkRequest request(
            QUrl(QStringLiteral("https://chat.example.test/api/v4/files")));
        request.setRawHeader("Accept", "application/json");
        request.setRawHeader("User-Agent", "custom-agent");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::SameOriginRedirectPolicy);

        session.applyDesktopProfile(request);

        QCOMPARE(request.rawHeader("Accept"), QByteArray("application/json"));
        QCOMPARE(request.rawHeader("User-Agent"), QByteArray("custom-agent"));
        QCOMPARE(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 static_cast<int>(QNetworkRequest::SameOriginRedirectPolicy));
    }

    void mirrorsSessionCookiesAndCsrf()
    {
        session.setToken(QStringLiteral("session-token"));
        session.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMUSERID"),
                           QByteArrayLiteral("user-id")),
            QNetworkCookie(QByteArrayLiteral("MMCSRF"),
                           QByteArrayLiteral("csrf-value")),
        });

        QNetworkRequest request(
            QUrl(QStringLiteral("https://chat.example.test/api/v4/posts")));
        session.applyDesktopMutationProfile(request);

        const QByteArray cookie = request.rawHeader("Cookie");
        QVERIFY(cookie.contains("MMAUTHTOKEN=session-token"));
        QVERIFY(cookie.contains("MMUSERID=user-id"));
        QVERIFY(cookie.contains("MMCSRF=csrf-value"));
        QCOMPARE(request.rawHeader("X-CSRF-Token"),
                 QByteArray("csrf-value"));
    }

    void isolatedSessionsNeverShareTokensOrCookies()
    {
        NetworkSessionContext first;
        NetworkSessionContext second;
        first.setHost(QStringLiteral("https://one.example.test/mattermost/"));
        second.setHost(QStringLiteral("https://two.example.test/"));
        first.setToken(QStringLiteral("first-secret"));
        second.setToken(QStringLiteral("second-secret"));
        first.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMCSRF"), QByteArrayLiteral("first-csrf")),
            QNetworkCookie(QByteArrayLiteral("MMUSERID"), QByteArrayLiteral("first-user"))
        });
        second.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMCSRF"), QByteArrayLiteral("second-csrf"))
        });

        NetworkRequest fromFirst(first, QStringLiteral("posts"));
        NetworkRequest fromSecond(second, QStringLiteral("posts"));
        QCOMPARE(fromFirst.url(), QUrl(QStringLiteral(
            "https://one.example.test/mattermost/api/v4/posts")));
        QCOMPARE(fromSecond.url(), QUrl(QStringLiteral(
            "https://two.example.test/api/v4/posts")));

        first.applyDesktopMutationProfile(fromFirst);
        second.applyDesktopMutationProfile(fromSecond);
        QVERIFY(fromFirst.rawHeader("Cookie").contains("first-secret"));
        QVERIFY(fromFirst.rawHeader("Cookie").contains("first-user"));
        QVERIFY(!fromFirst.rawHeader("Cookie").contains("second-secret"));
        QCOMPARE(fromFirst.rawHeader("X-CSRF-Token"), QByteArray("first-csrf"));
        QVERIFY(fromSecond.rawHeader("Cookie").contains("second-secret"));
        QVERIFY(!fromSecond.rawHeader("Cookie").contains("first-secret"));
        QCOMPARE(fromSecond.rawHeader("X-CSRF-Token"), QByteArray("second-csrf"));

        // A third independent context cannot change either request identity.
        NetworkSessionContext unrelated;
        unrelated.setHost(QStringLiteral("https://legacy.example.test/"));
        unrelated.setToken(QStringLiteral("legacy-secret"));
        NetworkRequest later(first, QStringLiteral("users/me"));
        QCOMPARE(later.url(), QUrl(QStringLiteral(
            "https://one.example.test/mattermost/api/v4/users/me")));
        QVERIFY(later.rawHeader("Cookie").contains("first-secret"));
        QVERIFY(!later.rawHeader("Cookie").contains("legacy-secret"));
    }

    void perSessionLogoutAndOriginChecksRemainIsolated()
    {
        NetworkSessionContext first;
        NetworkSessionContext second;
        first.setHost(QStringLiteral("https://one.example.test/"));
        second.setHost(QStringLiteral("https://two.example.test/"));
        first.setToken(QStringLiteral("first-secret"));
        second.setToken(QStringLiteral("second-secret"));

        QNetworkRequest foreign(QUrl(QStringLiteral(
            "https://two.example.test/api/v4/posts")));
        first.applyDesktopMutationProfile(foreign);
        QVERIFY(foreign.rawHeader("Cookie").isEmpty());
        QVERIFY(foreign.rawHeader("X-CSRF-Token").isEmpty());

        first.clearToken();
        QVERIFY(NetworkRequest(first, QStringLiteral("users/me"))
                    .rawHeader("Cookie").isEmpty());
        QVERIFY(NetworkRequest(second, QStringLiteral("users/me"))
                    .rawHeader("Cookie").contains("second-secret"));

        first.setHost(QStringLiteral("https://other.example.test/"));
        first.setToken(QStringLiteral("new-secret"));
        QVERIFY(NetworkRequest(first, QStringLiteral("users/me"))
                    .rawHeader("Cookie").contains("new-secret"));
        QVERIFY(NetworkRequest(second, QStringLiteral("users/me"))
                    .rawHeader("Cookie").contains("second-secret"));
    }

    void perSessionCookieReplacementAndRemoval()
    {
        NetworkSessionContext cookieSession;
        cookieSession.setHost(QStringLiteral("https://example.test/"));
        cookieSession.setToken(QStringLiteral("login-token"));
        cookieSession.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMCSRF"), QByteArrayLiteral("old")),
            QNetworkCookie(QByteArrayLiteral("MMUSERID"), QByteArrayLiteral("user"))
        });
        cookieSession.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("mmcsrf"), QByteArrayLiteral("new"))
        });
        QNetworkRequest request = cookieSession.request(
            QStringLiteral("api/v4/"), QStringLiteral("posts"));
        cookieSession.applyDesktopMutationProfile(request);
        QCOMPARE(request.rawHeader("X-CSRF-Token"), QByteArray("new"));
        QVERIFY(!request.rawHeader("Cookie").contains("old"));
        cookieSession.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMCSRF"), QByteArray())
        });
        QNetworkRequest afterRemoval = cookieSession.request(
            QStringLiteral("api/v4/"), QStringLiteral("posts"));
        cookieSession.applyDesktopMutationProfile(afterRemoval);
        QVERIFY(afterRemoval.rawHeader("X-CSRF-Token").isEmpty());
        QVERIFY(afterRemoval.rawHeader("Cookie").contains("MMAUTHTOKEN=login-token"));
    }

    void accountCacheNamespaceIsStableAndScoped()
    {
        NetworkSessionContext first;
        NetworkSessionContext second;
        first.setHost(QStringLiteral("https://one.example.test/"));
        second.setHost(QStringLiteral("https://two.example.test/"));
        const QString firstKey = first.cachePartitionId(QStringLiteral("alice"));
        QVERIFY(!firstKey.isEmpty());
        QCOMPARE(firstKey, first.cachePartitionId(QStringLiteral("Alice")));
        QVERIFY(firstKey != first.cachePartitionId(QStringLiteral("bob")));
        QVERIFY(firstKey != second.cachePartitionId(QStringLiteral("alice")));
        QVERIFY(!firstKey.contains(QStringLiteral("alice")));
        QVERIFY(!firstKey.contains(QStringLiteral("example.test")));
    }

    void unauthenticatedClientProfileDoesNotSynthesizeCredentials()
    {
        session.setToken(QStringLiteral("private-token"));
        session.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMCSRF"), QByteArrayLiteral("private-csrf"))
        });
        QNetworkRequest request(QUrl(QStringLiteral("https://chat.example.test/api/v4/posts")));
        NetworkSessionContext::applyClientProfile(request);
        QVERIFY(request.rawHeader("Cookie").isEmpty());
        QVERIFY(request.rawHeader("Authorization").isEmpty());
        QVERIFY(request.rawHeader("X-CSRF-Token").isEmpty());
        QCOMPARE(request.rawHeader("X-Requested-With"), QByteArray("XMLHttpRequest"));
    }

    void neverLeaksSessionHeadersToAnotherOrigin()
    {
        session.setToken(QStringLiteral("session-token"));
        session.updateSessionCookies({
            QNetworkCookie(QByteArrayLiteral("MMCSRF"),
                           QByteArrayLiteral("csrf-value")),
        });

        QNetworkRequest request(
            QUrl(QStringLiteral("https://example.org/resource")));
        session.applyDesktopMutationProfile(request);

        QVERIFY(request.rawHeader("Cookie").isEmpty());
        QVERIFY(request.rawHeader("X-CSRF-Token").isEmpty());
        QVERIFY(!request.rawHeader("User-Agent").isEmpty());
    }
};

QTEST_APPLESS_MAIN(NetworkRequestTest)
#include "NetworkRequestTest.moc"
