/**
 * @file Backend.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Dec 11, 2021
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. If not, see https://www.gnu.org/licenses/.
 */

#include "Backend.h"
#include "backend/ChannelUnreadPostSelection.h"
#include "LoginResponsePolicy.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <limits>
#include <QSharedPointer>
#include <QtWebSockets/QWebSocket>
#include <QNetworkCookie>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QPointer>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include "QByteArrayCreator.h"
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QMimeDatabase>
#include <QStandardPaths>
#include <QUuid>
#include <QUrl>
#include <QDebug>
#include <QList>

#include "NetworkRequest.h"
#include "AttachmentUploadService.h"
#include "PostCreateService.h"
#include "ReadReceiptService.h"
#include "UserPreferencesSync.h"
#include "UserProfileService.h"
#include "CustomEmojiService.h"
#include "UploadTrace.h"
#include "PublicChannelPaging.h"
#include "ChannelNamePolicy.h"
#include "types/BackendPoll.h"
#include "types/BackendNewPollData.h"
#include "log.h"

namespace Mattermost {

namespace RequestTrackerID {
enum type {
	channelMember,
	teamMember,
};
}

bool Backend::sendCallsSdp(const QJsonObject& description)
{
    return loggedIn() && webSocketConnector.sendCallsSdp(description);
}

bool Backend::sendCallsPluginAction(const QString& action, const QJsonObject& data)
{
    return loggedIn() && webSocketConnector.sendCallsPluginAction(action, data);
}

void Backend::checkCallsSupport()
{
    if (!loggedIn() || _sessionEndingNotified || _callsSupport != CallsSupport::Unknown)
        return;

    _callsSupport = CallsSupport::Checking;
    const auto generation = ++_callsProbeGeneration;
    NetworkRequest request(_networkSession, QString(),
                           QStringLiteral("plugins/com.mattermost.calls/config"));
    request.setTransferTimeout(8000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    httpConnector.get(request, HttpResponseCallback(
        [this, generation](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (generation != _callsProbeGeneration || !loggedIn() || _sessionEndingNotified)
                return;
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto config = doc.object();
            // A reverse proxy may return the login page or a JSON error with HTTP 200.
            const bool supported = reply.error() == QNetworkReply::NoError && status == 200
                && (config.contains(QStringLiteral("ICEServers"))
                    || config.contains(QStringLiteral("ICEServersConfigs"))
                    || config.contains(QStringLiteral("DefaultEnabled"))
                    || config.contains(QStringLiteral("AllowScreenSharing"))
                    || config.contains(QStringLiteral("EnableVideo")));
            if (status == 0 || status == 408 || status == 429 || status >= 500) {
                // Retry on the next conversation activation or realtime recovery.
                _callsSupport = CallsSupport::Unknown;
                return;
            }
            _callsSupport = supported ? CallsSupport::Available : CallsSupport::Unavailable;
            emit callsSupportChanged();
        }));
}

void Backend::requestCallsPlugin(const QString& method,
                                 const QString& relativePath,
                                 const QJsonObject& body,
                                 QObject* context,
                                 CallsRequestCompletion completion)
{
    if (!context || !completion) {
        return;
    }
    const QPointer<QObject> lifetime(context);
    // An HTTP request may outlive the native plugin. Merely checking a
    // QPointer is insufficient: destroying a std::function whose target was
    // compiled inside an unloaded .so can still execute unloaded code.
    // Clear the callback synchronously as QObject is destroyed, while
    // QPluginLoader still has the provider library resident.
    const auto pending = std::make_shared<CallsRequestCompletion>(
        std::move(completion));
    QObject::connect(context, &QObject::destroyed, this,
                     [pending] { *pending = {}; });
    auto reject = [lifetime, pending](const QString& reason) {
        if (lifetime && *pending) {
            (*pending)(0, QJsonObject{{QStringLiteral("error"), reason}});
        }
    };

    // Official Calls-plugin paths and a narrowly scoped call-post GET are
    // permitted. The latter returns only call metadata, not message content.
    // URL, host, headers,
    // token, and cookies are constructed by the main client's network layer.
    if (!loggedIn()) {
        reject(QStringLiteral("Mattermost session is not authenticated"));
        return;
    }
    static const QRegularExpression callPostPath(
        QStringLiteral("^api/v4/posts/[a-z0-9]{26}$"));
    const bool callPost = method == QLatin1String("GET")
        && callPostPath.match(relativePath).hasMatch();
    if ((!callPost && !relativePath.startsWith(QStringLiteral("plugins/com.mattermost.calls/")))
        || relativePath.contains(QStringLiteral(".."))
        || relativePath.contains(QLatin1Char('\\'))
        || relativePath.contains(QLatin1Char('#'))
        || relativePath.contains(QStringLiteral("://"))) {
        reject(QStringLiteral("Unsupported Calls API path"));
        return;
    }
    if (method != QLatin1String("GET") && method != QLatin1String("POST")
        && method != QLatin1String("PUT")) {
        reject(QStringLiteral("Unsupported Calls API method"));
        return;
    }

    // Calls is a server plugin served at /plugins/..., not /api/v4/.
    // Retain the backend authentication while selecting the correct route.
    NetworkRequest request(_networkSession, QString(), relativePath);
    if (callPost) {
        request.setTransferTimeout(5000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::SameOriginRedirectPolicy);
    }
    const HttpResponseCallback handler(
        [lifetime, pending, method, callPost, relativePath](QVariant, QByteArray payload,
                                    const QNetworkReply& reply) {
            if (!lifetime || !*pending) {
                return; // Callbacks were cleared before plugin unload.
            }
            const int status = reply.attribute(
                QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status < 200 || status >= 300) {
                // Do not log deployment URLs, post/channel IDs or bodies.
                qWarning().noquote()
                    << "MatterLeast Calls HTTP request failed:"
                    << method << (callPost ? "call post" : "plugin route")
                    << "status=" << status
                    << "networkError=" << static_cast<int>(reply.error())
                    << "contentType=" << reply.header(
                           QNetworkRequest::ContentTypeHeader).toString();
            }
            const auto object = QJsonDocument::fromJson(payload).object();
            if (!callPost) {
                (*pending)(status, object);
                return;
            }
            if (status < 200 || status >= 300
                || object.value(QStringLiteral("type")).toString() != QLatin1String("custom_calls")
                || object.value(QStringLiteral("id")).toString() != relativePath.section('/', -1)) {
                (*pending)(status, {});
                return;
            }
            const auto props = object.value(QStringLiteral("props")).toObject();
            (*pending)(status, {
                {QStringLiteral("id"), object.value(QStringLiteral("id"))},
                {QStringLiteral("channel_id"), object.value(QStringLiteral("channel_id"))},
                {QStringLiteral("type"), object.value(QStringLiteral("type"))},
                {QStringLiteral("props"), QJsonObject {
                    {QStringLiteral("end_at"), props.value(QStringLiteral("end_at"))},
                    {QStringLiteral("call_status"), props.value(QStringLiteral("call_status"))}
                }}
            });
        });
    if (method == QLatin1String("GET")) {
        httpConnector.get(request, handler);
    } else if (method == QLatin1String("POST")) {
        httpConnector.post(request, QJsonDocument(body), handler);
    } else {
        httpConnector.put(request, QJsonDocument(body), handler);
    }
}

void Backend::handleEphemeralMessage(const QJsonObject& data)
{
    // Mattermost encodes websocket "post" as a JSON string. Decode at the
    // backend boundary rather than the event/transport adapter.
    const QJsonValue postValue = data.value(QStringLiteral("post"));
    QJsonObject post;
    if (postValue.isString()) {
        post = QJsonDocument::fromJson(postValue.toString().toUtf8()).object();
    } else if (postValue.isObject()) {
        post = postValue.toObject();
    }
    if (!post.isEmpty())
        emit serverEphemeralPost(post);
}

void Backend::noteUserTyping(const QString& channelId, const QString& parentId,
                             const QString& userId)
{
    if (!isLoggedIn || !storage.loginUser || channelId.isEmpty() || userId.isEmpty()
        || userId == storage.loginUser->id)
        return;
    emit userTyping(channelId, parentId, userId,
                    std::max(5000, webSocketConnector.typingIntervalMs() + 1800));

    // Typing can precede the user's first post or member-list load. Resolve
    // the author with the existing batched session profile service, without
    // turning completion into a second typing event or extending its lifetime.
    if (_sessionEndingNotified || !loggedIn() || _networkSession.retired()
        || storage.getUserById(userId) || !storage.getChannelById(channelId)
        || storage.channelMembershipUnconfirmed(channelId))
        return;
    auto& channels = _typingProfileRequests[userId];
    const bool pending = !channels.isEmpty();
    channels.insert(channelId);
    if (pending)
        return;
    const QPointer<Backend> guard(this);
    UserProfileService::instance(*this).ensureUser(userId, [guard, userId](const BackendUser* user) {
        if (!guard)
            return;
        const auto destinations = guard->_typingProfileRequests.take(userId);
        if (!user || guard->_sessionEndingNotified || !guard->loggedIn()
            || guard->_networkSession.retired())
            return;
        for (const auto& id : destinations) {
            if (!guard)
                return;
            if (guard->getStorage().getChannelById(id)
                && !guard->getStorage().channelMembershipUnconfirmed(id))
                emit guard->typingUserResolved(id, userId);
        }
    });
}

void Backend::noteUserPosted(const QString& channelId, const QString& parentId,
                             const QString& userId)
{
    emit userPosted(channelId, parentId, userId);
}

void Backend::publishUserTyping(const QString& channelId, const QString& parentId,
                                int channelMemberCount)
{
    if (!isLoggedIn || !storage.loginUser || channelId.isEmpty()
        || !webSocketConnector.typingEnabled()
        || (channelMemberCount >= 0
            && channelMemberCount >= webSocketConnector.typingMaximumMembers())) {
        return;
    }
    const QString key = channelId + QLatin1Char('/') + parentId;
    const qint64 now = _typingClock.elapsed();
    const int interval = webSocketConnector.typingIntervalMs();
    for (auto it = _lastTypingSentMs.begin(); it != _lastTypingSentMs.end();) {
        if (now - it.value() >= interval)
            it = _lastTypingSentMs.erase(it);
        else
            ++it;
    }
    if (_lastTypingSentMs.contains(key)
        && now - _lastTypingSentMs.value(key) < interval) {
        return;
    }
    if (webSocketConnector.sendUserTyping(channelId, parentId)) {
        _lastTypingSentMs.insert(key, now);
    }
}

Backend::Backend(QObject *parent)
    : Backend(parent, {}, {})
{
}

Backend::Backend(QObject* parent, std::shared_ptr<Storage> accountStorage, IdentityCheck checkIdentity)
:QObject (parent)
,_storage(accountStorage ? accountStorage : std::make_shared<Storage>(&_networkSession))
,_checkIdentity(std::move(checkIdentity))
,storage(*_storage)
,serverDialogsMap (*this)
,httpConnector(&_networkSession, &storage.localPostDeleteTracker)
,webSocketEventHandler (*this)
,webSocketConnector (webSocketEventHandler)
,_preferences(std::make_unique<UserPreferencesSync>(_networkSession, httpConnector))
,isLoggedIn (false)
,autoLoginEnabledFlag (true)
,avatarsLoaded(0)
{
    _savedLoginRetryTimer.setSingleShot(true);
    connect(&_savedLoginRetryTimer, &QTimer::timeout, this, &Backend::retrySavedLogin);
    _webSocketRetryTimer.setSingleShot(true);
    connect(&_webSocketRetryTimer, &QTimer::timeout, this, [this] {
        if (isLoggedIn && webSocketConnectionState()
                == WebSocketConnector::ConnectionState::WaitingForReconnect) {
            LOG_DEBUG("WebSocket retry timer expired");
            retryWebSocketConnectionNow();
        }
    });
    _typingClock.start();
    connect(_preferences.get(), &UserPreferencesSync::snapshotReceived, this, [this](const QJsonArray& values) {
        QSet<QString> known;
        for (const auto& entry : values) {
            const auto pref = entry.toObject();
            if (pref.value("category").toString() == QLatin1String("flagged_post")
                && pref.value("value").toString().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
                known.insert(pref.value("name").toString());
        }
        known.remove(QString());
        const auto previous = _flaggedPostIds;
        for (const auto& id : known)
            if (!previous.contains(id)) emit onFlaggedPostChanged(id, true);
        for (const auto& id : previous)
            if (!known.contains(id)) emit onFlaggedPostChanged(id, false);
    });
    connect(_preferences.get(), &UserPreferencesSync::changed, this, [this](const QJsonArray& values, bool deleted) {
        for (const auto& entry : values) {
            const auto pref = entry.toObject();
            if (pref.value("category").toString() != QLatin1String("flagged_post"))
                continue;
            const auto id = pref.value("name").toString();
            const bool flagged = !deleted && pref.value("value").toString().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
            if (!id.isEmpty() && isPostFlagged(id) != flagged)
                emit onFlaggedPostChanged(id, flagged);
        }
    });
    connect(&webSocketConnector, &WebSocketConnector::onConnect, this,
            [this](bool isReconnect, bool needsHttpResync) {
        if (!isLoggedIn)
            return;
        stopWebSocketRetry();
        emit realtimeStreamConfirmed(isReconnect, !needsHttpResync);
        if (!isLoggedIn)
            return;
        if (needsHttpResync || _gapRecoveryPending) {
            reconcileAfterEventGap();
            return;
        }
        if (isReconnect) {
            reconcileAfterReliableReplay();
            if (!isLoggedIn)
                return;
        }
        CustomEmojiService::instance(*this).resetSession();
        emit onWebSocketConnect();
    });

    connect(&webSocketConnector, &WebSocketConnector::catalogEventReceived, this,
            [this] { ++_catalogEventRevision; });
    connect(&webSocketConnector, &WebSocketConnector::onDisconnect, this, [this] {
        if (_gapRecoveryPending)
            ++_gapRecoveryGeneration;
    });

    connect(this, &Backend::onFlaggedPostChanged, this,
            [this](const QString& postId, bool flagged) {
                if (flagged) _flaggedPostIds.insert(postId);
                else _flaggedPostIds.remove(postId);
            });
    connect(this, &Backend::onAllTeamChannelsPopulated, this,
            [this] { _accountCatalogReady = true; });

	//these signals are proxied
	connect (&webSocketConnector, &WebSocketConnector::onDisconnect, this, &Backend::onWebSocketDisconnect);
    connect(&webSocketConnector, &WebSocketConnector::connectionStateChanged,
            this, &Backend::onWebSocketConnectionStateChanged);
    connect(&webSocketConnector, &WebSocketConnector::serverVersionChanged,
            this, &Backend::serverVersionChanged);
    connect(this, &Backend::onRealtimeRecovered, this, &Backend::scheduledPostsChanged);
    connect(&webSocketConnector, &WebSocketConnector::clientConfigReceived, this,
            [this](const QJsonObject& config) {
                const auto mode = ExternalImagePolicy::proxyMode(config.value(QStringLiteral("HasImageProxy")));
                if (_imageProxyMode != mode) {
                    _imageProxyMode = mode;
                    emit imageProxyModeChanged();
                }
                const bool enabled = config.value(QStringLiteral("EnableUserAccessTokens")).toVariant().toBool();
                if (_accessTokensEnabled != enabled) {
                    _accessTokensEnabled = enabled;
                    emit personalAccessTokenAvailabilityChanged();
                }
                storage.applyClientLimits(config);
                postCreator().applyScheduledConfig(config);
            });
    connect(&webSocketConnector, &WebSocketConnector::connectionStateChanged,
            this, [this](WebSocketConnector::ConnectionState state) {
        if (state == WebSocketConnector::ConnectionState::Connecting
            && _imageProxyMode != ExternalImagePolicy::ProxyMode::Unknown) {
            _imageProxyMode = ExternalImagePolicy::ProxyMode::Unknown;
            emit imageProxyModeChanged();
        }
        if (state != WebSocketConnector::ConnectionState::Connected) {
            _lastTypingSentMs.clear();
        }
        if (!isLoggedIn)
            return;
        if (state == WebSocketConnector::ConnectionState::WaitingForReconnect)
            scheduleWebSocketRetry();
        else if (state == WebSocketConnector::ConnectionState::Connecting)
            stopWebSocketRetry(false);
        else if (state == WebSocketConnector::ConnectionState::Disconnected)
            stopWebSocketRetry();
    });
	connect (&httpConnector, &HTTPConnector::onNetworkError, this, &Backend::onNetworkError);

    connect(&httpConnector, &HTTPConnector::onHttpError, this,
            [this](uint32_t errorNumber, const QString& errorText) {
        emit onHttpError(errorNumber, errorText);
        if (errorNumber != 401)
            return;

        if (!isLoggedIn) {
            // Saved-session login may have been rejected; never carry its
            // cookie token into a following password-login attempt.
            _networkSession.clearToken();
            return;
        }
        if (_authVerificationInFlight || _authExpiryNotified)
            return;

        // A 401 from one restricted endpoint is not sufficient evidence to
        // destroy the whole account. Validate this Backend's existing token
        // against /users/me before notifying its presentation owner.
        _authVerificationInFlight = true;
        NetworkRequest verification(_networkSession, QStringLiteral("users/me"));
        httpConnector.get(verification, HttpResponseCallback(
            [this](const QJsonDocument& doc, const QNetworkReply& reply) {
                _authVerificationInFlight = false;
                if (!isLoggedIn)
                    return;
                const int status = reply.attribute(
                    QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (validateLoginResponse(reply.error(), status, doc).accepted)
                    return;
                if (status != 401)
                    return; // Transient verification failure; preserve session.

                _authExpiryNotified = true;
                // Deliver outside the HTTP finished callback: the owner may
                // synchronously begin logout and cancel its network manager.
                QMetaObject::invokeMethod(this, [this] {
                    if (_authExpiryNotified && isLoggedIn)
                        emit authenticationExpired();
                }, Qt::QueuedConnection);
            }));
    });

}

Backend::~Backend()
{
    stopWebSocketRetry();
    // Consumers revoke their scoped connections and callbacks themselves,
    // before the transport and its QObject children are destroyed.
    notifySessionEnding();
    // QObject children (account services) normally outlive Backend members
    // until QObject's base destructor. Destroy them while the session, Storage
    // and shared transport still exist, so their own transport destructors
    // cannot reference an already-destroyed NetworkSessionContext.
    if (!_networkSession.retired())
        HTTPConnector::resetSessionTransports(&_networkSession);
    const auto ownedChildren = children();
    for (auto it = ownedChildren.crbegin(); it != ownedChildren.crend(); ++it) {
        delete *it;
    }
    storage.detachSession(&_networkSession);
}

// Full HTTP header diagnostics are a compile-time opt-in. They may contain
// private server-specific fields even after known authentication headers are
// redacted; never enable this in production builds.
#ifdef MATTERLEAST_DEBUG_UPLOAD_HEADERS
// Legacy detailed request dumper, deliberately excluded from normal builds.
// This can expose credentials and request bodies: use only in local debugging.
void debugRequest(const QNetworkRequest& request, QByteArray data = QByteArray())
{
    qDebug() << request.url().toString();
    const QList<QByteArray> rawHeaderList = request.rawHeaderList();
    for (const QByteArray& rawHeader : rawHeaderList) {
        qDebug() << rawHeader << ":" << request.rawHeader(rawHeader);
    }
    qDebug() << data;
}

namespace {

bool isSensitiveHttpHeader(const QByteArray& name)
{
    const QByteArray lower = name.toLower();
    return lower == "cookie"
        || lower == "set-cookie"
        || lower == "authorization"
        || lower == "proxy-authorization"
        || lower == "x-csrf-token"
        || lower == "x-auth-token"
        || lower == "x-api-key"
        || lower.contains("token")
        || lower.contains("secret")
        || lower.contains("api-key");
}

QString requestHeadersForUploadTrace(const QNetworkRequest& request)
{
    QStringList fields;
    const QList<QByteArray> names = request.rawHeaderList();
    fields.reserve(names.size());
    for (const QByteArray& name : names) {
        const QString value = isSensitiveHttpHeader(name)
            ? QStringLiteral("<redacted>")
            : QString::fromUtf8(request.rawHeader(name));
        fields.push_back(QString::fromLatin1(name) + QLatin1Char('=')
                         + value);
    }
    return fields.join(QStringLiteral("; "));
}

QString replyHeadersForUploadTrace(const QNetworkReply& reply)
{
    QStringList fields;
    const QList<QByteArray> names = reply.rawHeaderList();
    fields.reserve(names.size());
    for (const QByteArray& name : names) {
        const QString value = isSensitiveHttpHeader(name)
            ? QStringLiteral("<redacted>")
            : QString::fromUtf8(reply.rawHeader(name));
        fields.push_back(QString::fromLatin1(name) + QLatin1Char('=')
                         + value);
    }
    return fields.join(QStringLiteral("; "));
}

} // namespace
#endif

void Backend::login (const BackendLoginData& credentials, std::function<void(const QString&)> callback)
{
    stopSavedLoginRetry();
    loginAttempt(credentials, std::move(callback));
}

void Backend::restoreLogin(const BackendLoginData& credentials,
                           std::function<void(const QString&)> callback)
{
    stopSavedLoginRetry();
    if (credentials.token.isEmpty() || isLoggedIn || _networkSession.retired()) {
        if (callback) callback({});
        return;
    }
    loginData = credentials;
    _savedLoginCompletion = std::move(callback);
    _restoringLogin = true;
    retrySavedLogin();
}

void Backend::retrySavedLogin()
{
    if (!_restoringLogin || isLoggedIn)
        return;
    _savedLoginRetryTimer.stop();
    const auto credentials = loginData;
    const auto generation = _savedLoginGeneration;
    loginAttempt(credentials, [this, generation](const QString& token) {
        if (!_restoringLogin || generation != _savedLoginGeneration)
            return;
        if (token.isEmpty() && lastLoginFailureTransient()) {
            const int failures = ++_savedLoginFailures;
            const int delay = failures == 1 ? 1500 : failures == 2 ? 4000
                : qMin(120000, 15000 * (1 << qBound(0, failures - 3, 3)));
            _savedLoginRetryTimer.start(delay);
            return;
        }
        // Move completion out before invoking user code, which may retire us.
        auto completion = std::move(_savedLoginCompletion);
        stopSavedLoginRetry();
        if (completion) completion(token);
    });
}

void Backend::stopSavedLoginRetry()
{
    _savedLoginRetryTimer.stop();
    _restoringLogin = false;
    _savedLoginCompletion = {};
    _savedLoginFailures = 0;
    ++_savedLoginGeneration;
}

void Backend::loginAttempt(const BackendLoginData& credentials,
                           std::function<void(const QString&)> callback)
{
    if (_networkSession.retired()) {
        if (callback) callback({});
        return;
    }
    _sessionEndingNotified = false;
    const bool restartingAfterFailure = _lastLoginFailureTransient;
    _lastLoginFailureTransient = false;
    _lastLoginFailure = {};
    _authVerificationInFlight = false;
    _authExpiryNotified = false;
    loginData = credentials;
    _networkSession.setHost(credentials.domain);
    httpConnector.configureAccountCache(credentials.username);
    if (restartingAfterFailure) {
        // There is no WebSocket yet to signal a route change during offline
        // startup. Force fresh HTTP connections for each automatic retry.
        httpConnector.restartTransport();
    }

	if (!credentials.token.isEmpty()) {

		_networkSession.setToken(credentials.token);
		NetworkRequest request(_networkSession, "users/me");
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        request.setTransferTimeout(15000);
#endif
		httpConnector.get (request, HttpResponseCallback ([this, callback](const QJsonDocument& data, const QNetworkReply& reply) {
			loginSuccess (data, reply, callback);
		}));


#if 0
		NetworkRequest request1(_networkSession, "users/me/preferences");

		httpConnector.get (request1, [this, callback](QVariant, QByteArray data, const QNetworkReply& reply) {
			QJsonDocument doc = QJsonDocument::fromJson(data);

			QString jsonString = doc.toJson(QJsonDocument::Indented);
			LOG_DEBUG (jsonString);
		});
#endif

		return;
	}

	QJsonDocument  json;
	QJsonObject  jsonRoot;

	jsonRoot.insert("login_id", credentials.username);
	jsonRoot.insert("password", credentials.password);
	//jsonRoot.insert("device_id", "QT Client");
#if 0
	if (!token.isEmpty())
		jsonRoot.insert("token", token);
#endif
	json.setObject(jsonRoot);

    // A password login must not accidentally reuse a previously rejected
    // Bearer/cookie token from a failed saved-session attempt.
    _networkSession.clearToken();
	NetworkRequest request(_networkSession, "users/login");


	httpConnector.post (request, json, HttpResponseCallback ([this, callback](const QJsonDocument& data, const QNetworkReply& reply) {
		loginSuccess (data, reply, callback);
	}));
}

void Backend::cancelPendingLogin()
{
    if (isLoggedIn) return;
    stopWebSocketRetry();
    notifySessionEnding();
    // Invalidate the HTTP generation before aborting replies so a late
    // /users/me response cannot initialize a session after cancellation.
    HTTPConnector::resetSessionTransports(&_networkSession);
    _networkSession.clearToken();
    _lastLoginFailureTransient = false;
    CustomEmojiService::instance(*this).setRegistry(nullptr);
}

WebSocketConnector::ConnectionState Backend::webSocketConnectionState() const
{
    return webSocketConnector.connectionState();
}

void Backend::scheduleWebSocketRetry()
{
    if (!isLoggedIn || _webSocketRetryTimer.isActive())
        return;
    const int failures = _webSocketRetryFailures = qMin(_webSocketRetryFailures + 1, 6);
    const int delay = failures == 1 ? 1500 : failures == 2 ? 4000
        : qMin(120000, 15000 * (1 << qBound(0, failures - 3, 3)));
    LOG_DEBUG("WebSocket retry scheduled in " << delay << " ms");
    _webSocketRetryTimer.start(delay);
}

void Backend::stopWebSocketRetry(bool resetFailures)
{
    _webSocketRetryTimer.stop();
    if (resetFailures) {
        _webSocketRetryFailures = 0;
        _webSocketNetworkHintClock.invalidate();
    }
}

void Backend::onNetworkChanged()
{
    if (_savedLoginRetryTimer.isActive()) {
        retrySavedLogin();
        return;
    }
    if (!isLoggedIn)
        return;
    const auto state = webSocketConnectionState();
    if (state == WebSocketConnector::ConnectionState::Connected)
        probeWebSocketConnection();
    else if (state == WebSocketConnector::ConnectionState::WaitingForReconnect) {
        // Connectivity notifications are hints, not proof of reachability.
        // A burst of them must not repeatedly cancel the current backoff.
        if (_webSocketNetworkHintClock.isValid()
            && _webSocketNetworkHintClock.elapsed() < qMax(1500, _webSocketRetryTimer.interval()))
            return;
        _webSocketNetworkHintClock.start();
        LOG_DEBUG("WebSocket retry accelerated by network change");
        HTTPConnector::restartSessionTransports(&_networkSession);
        retryWebSocketConnectionNow();
    }
}

void Backend::retryWebSocketConnectionNow()
{
    if (!isLoggedIn || webSocketConnectionState()
            != WebSocketConnector::ConnectionState::WaitingForReconnect)
        return;
    stopWebSocketRetry(false);
    webSocketConnector.reconnectNow();
}

void Backend::probeWebSocketConnection()
{
    webSocketConnector.probeNow();
}

void Backend::reconcileAfterReliableReplay()
{
    if (!isLoggedIn)
        return;
    HTTPConnector::restartSessionTransports(&_networkSession);
    retrieveUserPreferences();
    // Guaranteed event replay preserves Storage identity, but independent
    // REST-backed projections (materialized threads, visible timelines, etc.)
    // must still reconcile with the authoritative server.
    emit onRealtimeRecovered();
}

bool Backend::autoLoginEnabled ()
{
	return autoLoginEnabledFlag;
}

void Backend::loginSuccess (const QJsonDocument& doc, const QNetworkReply& reply, std::function<void (const QString&)> callback)
{
    const LoginResponseValidation validation = validateLoginResponse(
        reply.error(),
        reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
        doc, !loginData.token.isEmpty());
    _lastLoginFailureTransient = validation.retryable;
    if (!validation.accepted) {
        _lastLoginFailure = describeLoginFailure(reply.error(),
            reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), doc,
            reply.property("matterleastSslErrors").toStringList(),
            {loginData.password, loginData.token});
        qWarning() << "Login identity fetch failed, retryable="
                   << validation.retryable
                   << "networkError=" << reply.error()
                   << "status=" << reply.attribute(QNetworkRequest::HttpStatusCodeAttribute);
        if (callback) callback(QString());
        return;
    }
    QByteArray issuedToken = reply.rawHeader("Token");
    if (_networkSession.token().isEmpty() && issuedToken.isEmpty()) {
        _lastLoginFailure = {tr("Invalid server response."), tr("No session token returned."), {}, true};
        qWarning() << "Login rejected: server returned no session token";
        if (callback) callback(QString());
        return;
    }

    // Check both the expected user and account ownership before touching
    // retained data or starting any authenticated background requests.
    if (_checkIdentity) {
        _lastLoginFailure = _checkIdentity(_networkSession.host(),
                                          doc.object().value(QStringLiteral("id")).toString());
        if (!_lastLoginFailure.summary.isEmpty()) {
            _networkSession.clearToken();
            if (callback) callback({});
            return;
        }
    }
    loginData.password.clear();
    loginData.token.clear();
    storage.attachSession(&_networkSession);
    BackendUser* loginUser = storage.addUser(doc.object(), true);
    loginUser->isLoginUser = true;
    // Use the authenticated identity, even when Storage retains an older profile.
    const auto roles = doc.object().value(QStringLiteral("roles")).toString().split(QLatin1Char(' '));
    _hasTokenRole = roles.contains(QStringLiteral("system_admin"))
        || roles.contains(QStringLiteral("system_user_access_token"));

    if (_networkSession.token().isEmpty()) {
        _networkSession.setToken(QString::fromUtf8(issuedToken));
    }

    _authExpiryNotified = false;
	isLoggedIn = true;
    _preferences->start(loginUser->id);
	webSocketConnector.open (_networkSession.host() + "api/v4/", _networkSession.token());
    retrieveUserPreferences();

    if (callback)
        callback(_networkSession.token());
}

bool Backend::canCreatePersonalAccessToken() const
{
    return isLoggedIn && !_sessionEndingNotified && !_networkSession.retired()
        && _accessTokensEnabled && _hasTokenRole && storage.loginUser && !storage.loginUser->id.isEmpty();
}

void Backend::createPersonalAccessToken(const QString& description, TokenCallback callback)
{
    if (!canCreatePersonalAccessToken())
        return callback(TokenResult::Denied, {});
    const QString label = description.trimmed();
    if (label.isEmpty() || label.toUtf8().size() > 255)
        return callback(TokenResult::InvalidDescription, {});

    const QString userId = storage.loginUser->id;
    NetworkRequest request(_networkSession, QStringLiteral("users/") + userId + QStringLiteral("/tokens"));
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(30000);
#endif
    const QJsonDocument body(QJsonObject{{QStringLiteral("description"), label}});
    httpConnector.post(request, body, HttpResponseCallback(
        [this, userId, callback = std::move(callback)](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser
                || storage.loginUser->id != userId)
                return;
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 403)
                return callback(TokenResult::Denied, {});
            const auto result = doc.object();
            const QString secret = result.value(QStringLiteral("token")).toString();
            if (reply.error() != QNetworkReply::NoError || (status != 200 && status != 201)
                || result.value(QStringLiteral("user_id")).toString() != userId || secret.isEmpty())
                return callback(TokenResult::Failed, {});
            callback(TokenResult::Created, secret);
        }));
}

void Backend::reset ()
{
    if (!_networkSession.retired())
        resetSession(true);
}

void Backend::suspendSession()
{
    if (_networkSession.retired())
        return;
    resetSession(false);
    storage.detachSession(&_networkSession);
}

void Backend::retire()
{
    if (_networkSession.retired())
        return;
    _networkSession.retire();
    // Revoke all request generations and session subscriptions while the
    // retained application services still exist. Never clear the catalog.
    resetSession(false);
    timeoutTimer.stop();
    storage.detachSession(&_networkSession);
}

void Backend::notifySessionEnding()
{
    stopSavedLoginRetry();
    if (_sessionEndingNotified)
        return;
    _sessionEndingNotified = true;
    _accessTokensEnabled = false;
    _hasTokenRole = false;
    emit personalAccessTokenAvailabilityChanged();
    ++_callsProbeGeneration;
    _callsSupport = CallsSupport::Unknown;
    _typingProfileRequests.clear();
    _gapRecoveryPending = false;
    ++_gapRecoveryGeneration;
    _preferences->reset();
    emit sessionEnding();
}

void Backend::resetSession(bool clearStorage)
{
    stopWebSocketRetry();
    serverDialogsMap.clear();
    notifySessionEnding();
	isLoggedIn = false;
    _accountDataStarted = false;
    _accountCatalogReady = false;
    _authVerificationInFlight = false;
    _authExpiryNotified = false;
    CustomEmojiService::instance(*this).setRegistry(nullptr);

    // Permanent protocol connections survive reset. Session consumers use
    // sessionEnding and their own receiver contexts for cancellation.
    // Transport reset discards callbacks that normally release pending pins.
    _pendingPins.clear();
    _flaggedPostIds.clear();
    _networkSession.clearToken();

	//reinit all network connectors
	timeoutTimer.disconnect ();
    HTTPConnector::resetSessionTransports(&_networkSession);
    if (_attachmentUploads)
        _attachmentUploads->clear();
    webSocketConnector.close();
    _lastTypingSentMs.clear();
    if (clearStorage) {
        // Account-owned projections are cleared by their owner.
        storage.reset();
    } else
        storage.localPostDeleteTracker.clear();
}

void Backend::prepareForLogout()
{
    if (_networkSession.retired())
        return;
    stopWebSocketRetry();
    CustomEmojiService::instance(*this).setRegistry(nullptr);
    serverDialogsMap.clear();
    notifySessionEnding();
    isLoggedIn = false;
    _authVerificationInFlight = false;
    _authExpiryNotified = false;
    autoLoginEnabledFlag = false;

    // First stop the reconnect loop, then cancel outstanding HTTP work while
    // the old MainWindow and its callback targets still exist. HTTPConnector
    // increments its generation before destroying replies, so stale response
    // handlers are suppressed instead of touching destroyed post widgets.
    webSocketConnector.close();
    HTTPConnector::resetSessionTransports(&_networkSession);
    if (_attachmentUploads)
        _attachmentUploads->clear();
}

void Backend::logout(std::function<void()> callback)
{
    if (_networkSession.retired())
        return;
    stopWebSocketRetry();
    serverDialogsMap.clear();
    NetworkRequest request(_networkSession, QStringLiteral("users/logout"));
    notifySessionEnding();
    isLoggedIn = false;
    autoLoginEnabledFlag = false;

    // Logout must not race the WebSocket reconnect loop: a late reconnect
    // previously restarted the HTTP transport during session teardown.
    webSocketConnector.close();

    // The server reply and timeout are competing completion paths. The first
    // one owns reset() and callback; an aborted HTTP request may still invoke
    // its completion handler while reset() is in progress.
    const auto completed = QSharedPointer<bool>::create(false);
    const auto finish = [this, completed, callback = std::move(callback)] {
        if (*completed) {
            return;
        }
        *completed = true;
        timeoutTimer.stop();
        // Do not destroy the network manager (and its emitting reply) from
        // inside QNetworkReply::finished. Complete on the Backend event loop
        // after the transport callback has returned.
        QMetaObject::invokeMethod(this, [this, callback] {
            if (_networkSession.retired())
                return;
            reset();
            if (callback)
                callback();
        }, Qt::QueuedConnection);
    };

    timeoutTimer.stop();
    timeoutTimer.disconnect();
    timeoutTimer.setSingleShot(true);
    connect(&timeoutTimer, &QTimer::timeout, this, [finish] {
        LOG_DEBUG("Logout timeout");
        finish();
    });
    timeoutTimer.start(1000);

    httpConnector.post(request, QByteArray(), HttpResponseCallback(
        [finish](const QJsonDocument&) {
        LOG_DEBUG("Logout done");
        finish();
    }));
}

void Backend::retrieveUser (const QString & userID, std::function<void(const BackendUser&)> callback)
{
	NetworkRequest request (_networkSession, "users/" + userID);

	LOG_DEBUG ("retrieveUser " << userID);

	httpConnector.get (request, HttpResponseCallback ([this, callback](const QJsonDocument& doc) {

		LOG_DEBUG ("retrieveUser reply");


		BackendUser *user = storage.addUser (doc.object());
		callback (*user);
	}));
}

void Backend::retrieveUserPreferences()
{
    _preferences->refresh();
}

void Backend::setPostSaved(const QString& postId, bool saved)
{
    setPostSavedChecked(postId, saved, {});
}

void Backend::setPostSavedChecked(const QString& postId, bool saved, std::function<void(bool)> done)
{
    if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser
        || postId.isEmpty()) {
        if (done) done(false);
        return;
    }
    if (saved && isPostFlagged(postId)) {
        if (done) done(true);
        return;
    }
    const BackendUserPreferences preference{
        QStringLiteral("flagged_post"), postId, QStringLiteral("true")};
    if (saved) {
        updateUserPreferences(preference, done);
    } else {
        deleteUserPreferences(preference, done);
    }
}

void Backend::updateUserPreferences(const BackendUserPreferences& preferences, PreferenceWriteResult callback)
{
    _preferences->set(preferences, std::move(callback));
    if (preferences.category == QLatin1String("flagged_post"))
        emit onFlaggedPostChanged(preferences.name, preferences.value == QLatin1String("true"));
}

void Backend::deleteUserPreferences(const BackendUserPreferences& preferences, PreferenceWriteResult callback)
{
    _preferences->remove(preferences, std::move(callback));
    if (preferences.category == QLatin1String("flagged_post"))
        emit onFlaggedPostChanged(preferences.name, false);
}

void Backend::retrieveMultipleUsersStatus (const QVector<QString> & userIDs, std::function<void()> callback)
{
	if (userIDs.isEmpty()) {
		return; //nothing to do
	}

	QJsonArray userIDsJson;

	for (auto& id: userIDs) {
		userIDsJson.push_back (id);
	}

	NetworkRequest request (_networkSession, "users/status/ids");

	httpConnector.post (request, userIDsJson, HttpResponseCallback ([this, callback] (const QJsonDocument& doc) {

		LOG_DEBUG ("retrieveMultipleUsersStatus reply");

		for (const auto& element: doc.array()) {

			const QJsonObject& jsonObject = element.toObject();

			QString userId = jsonObject.value("user_id").toString();;

			BackendUser* user = storage.getUserById (userId);

			if (!user) {
				LOG_DEBUG ("retrieveMultipleUsersStatus: used with id '" << userId << "not found");
				continue;
			}

			user->status = jsonObject.value("status").toString();
			user->lastActivity = jsonObject.value("last_activity_at").toVariant().toULongLong();
			++user->statusRevision;
		}

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		qDebug() << "get user status reply: " << jsonString;
#endif
		callback ();
	}));
}

void Backend::retrieveTotalUsersCount (std::function<void(uint32_t)> callback)
{
	NetworkRequest request (_networkSession, "users/stats");

	httpConnector.get (request, HttpResponseCallback ([this, callback] (const QJsonDocument& doc) {

		LOG_DEBUG ("getTotalUsersCount reply");

		storage.totalUsersCount = doc.object().value("total_users_count").toInt();
		callback (storage.totalUsersCount);
	}));
}

void Backend::retrieveKnownUsers (std::function<void()> callback){
 	NetworkRequest requestKnown (_networkSession, "users/known");
 	httpConnector.get (requestKnown, HttpResponseCallback ([this, callback] (const QJsonDocument& doc) {
		storage.knownUsers = doc.array();
		callback();
	}));
}

void Backend::retrieveAllUsers ()
{
	constexpr uint32_t usersPerPage = 200;

	const uint32_t totalPages = storage.totalUsersCount / usersPerPage + 1;
    // A request's completion count must never be shared with another Backend
    // (or an overlapping retrieval on the same Backend).
    const auto obtainedPages = QSharedPointer<uint32_t>::create(0u);

	for (uint32_t page = 0; page < totalPages; ++page) {
		NetworkRequest request (_networkSession, "users?per_page=" + QString::number(usersPerPage) + "&active=true&page=" + QString::number(page));

		httpConnector.get (request, HttpResponseCallback ([this, page, totalPages, obtainedPages] (const QJsonDocument& doc) {

			LOG_DEBUG ("retrieveAllUsers reply");


			QVector<QString> userIds;
			userIds.reserve (usersPerPage);

			for (const auto &itemRef: doc.array()) {
				BackendUser *user = storage.addUser (itemRef.toObject());
				userIds.push_back (user->id);
			}

			// retrieveMultipleUsersStatus (userIds, [] {
			// });

			LOG_DEBUG ("Page " << page << " (" << *obtainedPages << " of " << totalPages
			           << "): users count: " << doc.array().size()
			           << " (total: " << storage.users.size() << ")");

			++*obtainedPages;
			if (*obtainedPages == totalPages) {
				emit onAllUsers ();
				LOG_DEBUG ("Get Users: Done ");
				auto it = storage.users.begin(), end = storage.users.end();
				//intersect active and known user sets, just to show correct total number,
				//save deleted known users, to load their info and avatars later
				for (; it != end; ++it){
					if (storage.knownUsers.contains(it->first))
						storage.knownActiveUsers.insert(it->first);
					else
						storage.knownDeletedUsers.insert(it->first);
				}
				storage.knownActiveUsersCount = storage.knownActiveUsers.size();
				storage.knownUsers = QJsonArray();

			}
		}));

	}
}

/**
 * Get a list of teams that a user is on.
 */
void Backend::retrieveOwnTeams (std::function<void(BackendTeam&)> callback)
{
    NetworkRequest request (_networkSession, "users/me/teams");
    //request.setRawHeader("X-Requested-With", "XMLHttpRequest");

    LOG_DEBUG ("retrieveOwnTeams request");

    httpConnector.get (request, HttpResponseCallback ([this, callback] (
            const QJsonDocument& doc, const QNetworkReply& reply) {
        if (reply.error() != QNetworkReply::NoError || !doc.isArray()) {
            LOG_DEBUG("retrieveOwnTeams failed; retrying in 5 seconds");
            QTimer::singleShot(5000, this, [this, callback] {
                if (isLoggedIn) retrieveOwnTeams(callback);
            });
            return;
        }
    	LOG_DEBUG ("retrieveOwnTeams reply");
        storage.reconcileOwnTeams(doc.array());

		for (auto& team: storage.teams) {
			callback (team.second);
		}
        // The full channel catalog (including DM/GM) is loaded once,
        // independently of how many team sidebar rows exist.
        retrieveOwnChannelMemberships();
    }));
}

void Backend::retrieveAllPublicTeams ()
{
    NetworkRequest request (_networkSession, "teams");

    LOG_DEBUG ("retrieveOwnTeams request");

    httpConnector.get (request, HttpResponseCallback ([] (const QJsonDocument& doc) {
        LOG_DEBUG ("retrieveAllPublicTeams reply: " << doc.array().size() << " teams");
    }));
}

void Backend::retrieveTeam (QString teamID)
{
	NetworkRequest request (_networkSession, "teams/" + teamID);

	LOG_DEBUG ("retrieveTeam '" << teamID << "'");

    httpConnector.get (request, HttpResponseCallback ([this] (const QJsonDocument& doc) {

        LOG_DEBUG ("retrieveTeam reply");

		auto object = doc.object();
		BackendTeam *team = storage.addTeam (doc.object());

		if (team) {
			emit onAddedToTeam (*team);
            // A team joined after login needs only its own memberships.
            // Startup still uses the single account-wide catalog request.
            retrieveNewTeamChannels(*team);
		}
    }));
}

void Backend::retrieveTeamPublicChannelsPage(
    QString teamID,
    int page,
    int perPage,
    std::function<void(QJsonArray)> callback,
    std::function<void()> failed)
{
    NetworkRequest request(_networkSession, publicChannelsPagePath(teamID, page, perPage));
    httpConnector.get(request, HttpResponseCallback(
        [callback = std::move(callback), failed = std::move(failed)]
        (const QJsonDocument& doc, const QNetworkReply& reply) {
            if (failed && (reply.error() != QNetworkReply::NoError || !doc.isArray())) {
                failed();
                return;
            }
            if (callback) callback(doc.array());
        }));
}

void Backend::searchTeamPublicChannels(
    QString teamID,
    QString term,
    std::function<void(QJsonArray)> callback,
    std::function<void()> failed)
{
    NetworkRequest request(_networkSession, QStringLiteral("teams/") + teamID
                           + QStringLiteral("/channels/search"));
    const QJsonObject payload {{QStringLiteral("term"), std::move(term)}};
    httpConnector.post(request, QByteArrayCreator(payload),
                       HttpResponseCallback(
        [callback = std::move(callback), failed = std::move(failed)]
        (const QJsonDocument& doc, const QNetworkReply& reply) {
            if (failed && (reply.error() != QNetworkReply::NoError || !doc.isArray())) {
                failed();
                return;
            }
            if (callback) callback(doc.array());
        }));
}

void Backend::retrieveChannelsMemberCounts(
    const QStringList& channelIds,
    std::function<void(QJsonObject)> callback)
{
    QJsonArray payload;
    for (const QString& channelId : channelIds) {
        if (!channelId.isEmpty()) {
            payload.append(channelId);
        }
    }

    if (payload.isEmpty()) {
        if (callback) {
            callback({});
        }
        return;
    }

    NetworkRequest request(_networkSession, QStringLiteral("channels/stats/member_count"));
    httpConnector.post(request, QByteArrayCreator(payload),
                       HttpResponseCallback(
        [callback = std::move(callback)](const QJsonDocument& doc) mutable {
            if (callback) {
                callback(doc.object());
            }
        }));
}

void Backend::retrieveNewTeamChannels(BackendTeam& team)
{
    const QPointer<BackendTeam> teamGuard(&team);
    NetworkRequest request(_networkSession,
                           QStringLiteral("users/me/teams/") + team.id
                           + QStringLiteral("/channels"));
    httpConnector.get(request, HttpResponseCallback(
        [this, teamGuard](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (!teamGuard || !isLoggedIn)
                return;
            if (reply.error() != QNetworkReply::NoError || !doc.isArray()) {
                QTimer::singleShot(5000, this, [this, teamGuard] {
                    if (isLoggedIn && teamGuard)
                        retrieveNewTeamChannels(*teamGuard);
                });
                return;
            }
            for (const QJsonValue& value : doc.array()) {
                const QJsonObject object = value.toObject();
                const QString channelId = object.value(QStringLiteral("id")).toString();
                if (channelId.isEmpty() || (storage.getChannelById(channelId)
                    && !storage.channelMembershipUnconfirmed(channelId)))
                    continue;
                BackendChannel* channel = storage.addOwnChannel(object);
                if (!channel)
                    continue;
                if (channel->type == BackendChannel::directChannel)
                    emit storage.directChannels.onNewChannel(*channel);
                else if (channel->type == BackendChannel::groupChannel)
                    emit storage.groupChannels.onNewChannel(*channel);
                else
                    emit teamGuard->onNewChannel(*channel);
            }
        }));
}

void Backend::fetchChannelMemberships(std::function<void(bool, const QJsonArray&)> callback)
{
    const QString userId = storage.loginUser ? storage.loginUser->id : QString();
    if (userId.isEmpty() || _sessionEndingNotified || _networkSession.retired()) {
        if (callback) callback(false, {});
        return;
    }
    fetchChannelMembershipPage(userId, 0, {}, std::move(callback));
}

void Backend::fetchChannelMembershipPage(const QString& userId, int page, QJsonArray accumulated,
                                         std::function<void(bool, const QJsonArray&)> callback)
{
    constexpr int perPage = 200;
    NetworkRequest request(_networkSession, QStringLiteral("users/") + userId
        + QStringLiteral("/channel_members?page=") + QString::number(page)
        + QStringLiteral("&per_page=") + QString::number(perPage));
    httpConnector.get(request, HttpResponseCallback(
        [this, userId, page, accumulated = std::move(accumulated), callback = std::move(callback)]
        (const QJsonDocument& doc, const QNetworkReply& reply) mutable {
            if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser
                || storage.loginUser->id != userId || reply.error() != QNetworkReply::NoError
                || !doc.isArray()) {
                if (callback) callback(false, {});
                return;
            }
            const QJsonArray members = doc.array();
            for (const auto& value : members)
                accumulated.append(value);
            if (members.size() == perPage) {
                fetchChannelMembershipPage(userId, page + 1, std::move(accumulated),
                                           std::move(callback));
            } else if (callback) {
                callback(true, accumulated);
            }
        }));
}

void Backend::retrieveOwnChannelMemberships()
{
    const QString userId = storage.loginUser ? storage.loginUser->id : QString();
    if (userId.isEmpty())
        return;

    // Keep the original team QObject identities while the response is in
    // flight. A team refresh may replace an object with the same remote ID.
    QVector<QPointer<BackendTeam>> teamGuards;
    teamGuards.reserve(static_cast<int>(storage.teams.size()));
    for (auto& team : storage.teams)
        teamGuards.push_back(&team.second);

    NetworkRequest request(_networkSession, QStringLiteral("users/me/channels"));
    httpConnector.get(request, HttpResponseCallback(
        [this, userId, teamGuards](const QJsonDocument& doc, const QNetworkReply& reply) {
            // Do not populate another login's storage from a stale response.
            // Widget tests use a local anonymous HTTP fixture with an explicit
            // Storage login user; startup itself is gated by the session owner.
            if (!storage.loginUser || storage.loginUser->id != userId)
                return;
            if (teamGuards.size() != static_cast<int>(storage.teams.size())) {
                retrieveOwnChannelMemberships();
                return;
            }
            for (const auto& team : teamGuards) {
                if (!team || storage.getTeamById(team->id) != team.data()) {
                    retrieveOwnChannelMemberships();
                    return;
                }
            }
            if (reply.error() != QNetworkReply::NoError || !doc.isArray()) {
                LOG_DEBUG("Account channel catalog failed; retrying in 5 seconds");
                QTimer::singleShot(5000, this, [this, userId] {
                    if (isLoggedIn && storage.loginUser
                        && storage.loginUser->id == userId)
                        retrieveOwnChannelMemberships();
                });
                return;
            }

            applyOwnChannelCatalog(doc.array());
            emit onAllTeamChannelsPopulated();
        }));
}

void Backend::retrieveTeamMembers (BackendTeam& team, int page)
{
	static constexpr int itemsPerPage = 60;
	NetworkRequest request (_networkSession, "teams/" + team.id + "/members?page=" + QString::number(page) + "&per_page=" + QString::number (itemsPerPage));

	//LOG_DEBUG ("retrieveTeamMembers " << team.display_name << " page " << page);

	httpConnector.get(request, HttpResponseCallback ([this, &team, page] (const QJsonDocument& doc) {

		auto root = doc.array();
		for (const auto &itemRef: std::as_const(root)) {
			team.addMember (storage, itemRef.toObject());
		}

		//there may be more pages
		if (root.size() == itemsPerPage) {
			retrieveTeamMembers (team, page + 1);
		}
	}));
}

void Backend::retrieveTeamMember (BackendTeam& team, const BackendUser& user)
{
	NetworkRequest request (_networkSession, "teams/" + team.id + "/members/" + user.id);
	RequestTrackerEntry trackedEntry (RequestTrackerID::teamMember, &team, &user);

	if (requestTracker.hasEntry (trackedEntry)) {
		LOG_DEBUG ("retrieveTeamMember for team '" << team.name << "', user '" << user.serverDisplayName() << "': skipped because of existing request");
		return;
	}

	LOG_DEBUG ("retrieveTeamMember for team '" << team.name << "', user '" << user.serverDisplayName() << "'");

	requestTracker.addEntry (trackedEntry);

	httpConnector.get (request, HttpResponseCallback ([this, &team, &user, trackedEntry](const QJsonDocument& doc) {

		team.addMember (storage, doc.object());
		requestTracker.eraseEntry (trackedEntry);
		emit (team.onUserAdded (user));
	}));
}

void Backend::retrieveChannel (BackendTeam& team,
                               QString channelID,
                               std::function<void(BackendChannel&)> callback,
                               bool membershipKnown, std::function<void()> failure)
{
    if (_sessionEndingNotified || _networkSession.retired()) {
        if (failure) failure();
        return;
    }
    NetworkRequest request(_networkSession, "channels/" + channelID);
    LOG_DEBUG("retrieveChannel '" << channelID << "' of team '" << team.name << "'");

    QPointer<BackendTeam> teamGuard(&team);
    httpConnector.get(request, HttpResponseCallback(
        [this, teamGuard, channelID, membershipKnown, callback = std::move(callback), failure = std::move(failure)]
        (const QJsonDocument& doc, const QNetworkReply& reply) mutable {
        if (!teamGuard || _sessionEndingNotified || _networkSession.retired()) {
            if (failure) failure();
            return;
        }

        const int httpStatus =
            reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply.error() != QNetworkReply::NoError
            || httpStatus < 200 || httpStatus >= 300 || !doc.isObject()) {
            qWarning() << "retrieveChannel failed:" << channelID
                       << "HTTP" << httpStatus << "network error" << reply.error();
            if (failure) failure();
            return;
        }

        const QJsonObject channelData = doc.object();
        const auto channelType = BackendChannel::getChannelType(channelData);
        if (channelData.value("id").toString() != channelID
            || (channelType != BackendChannel::publicChannel
                && channelType != BackendChannel::privateChannel)) {
            qWarning() << "retrieveChannel: invalid channel data for" << channelID;
            if (failure) failure();
            return;
        }

        if (channelData.value(QStringLiteral("team_id")).toString() != teamGuard->id) {
            if (failure) failure();
            return;
        }
        BackendChannel* channel = storage.getChannelById(channelID);
        if (channel && channel->type == BackendChannel::groupChannel
            && channelType == BackendChannel::privateChannel) {
            channel = applyConvertedGroupChannel(channelData);
            if (channel && callback)
                callback(*channel);
            else if (!channel && failure)
                failure();
            return;
        }
        if (!channel)
            channel = storage.addTeamChannel(*teamGuard, channelData, membershipKnown);
        if (!channel) {
            if (failure) failure();
            return;
        }

        LOG_DEBUG("\tChannel available: " << channel->id << " " << channel->display_name);
        if (membershipKnown) {
            storage.confirmChannelMembership(channelID);
            emit teamGuard->onNewChannel(*channel);
        }
        if (callback) {
            callback(*channel);
        }
    }));
}

void Backend::ensureChannelMembership(BackendChannel& channel, std::function<void(bool)> callback)
{
    if (!callback) return;
    if (&channel.storage != &storage || storage.getChannelById(channel.id) != &channel
        || _sessionEndingNotified || _networkSession.retired() || !storage.loginUser) {
        callback(false);
        return;
    }
    if (!storage.channelMembershipUnconfirmed(channel.id)) {
        callback(true);
        return;
    }

    const QString userId = storage.loginUser->id;
    const QString channelId = channel.id;
    const QPointer<BackendChannel> guard(&channel);
    const auto complete = [this, guard, channelId, userId, callback](bool success) {
        if (!guard || _sessionEndingNotified || _networkSession.retired()
            || !storage.loginUser || storage.loginUser->id != userId
            || storage.getChannelById(channelId) != guard.data()) {
            callback(false);
            return;
        }
        if (success && storage.confirmChannelMembership(channelId) && guard->team)
            emit guard->team->onNewChannel(*guard);
        callback(success);
    };
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channelId
        + QStringLiteral("/members/") + userId);
    httpConnector.get(request, HttpResponseCallback(
        [this, guard, channelId, userId, complete](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (!guard || _sessionEndingNotified || _networkSession.retired()
                || !storage.loginUser || storage.loginUser->id != userId) {
                complete(false);
                return;
            }
            if (!storage.channelMembershipUnconfirmed(channelId)) {
                complete(true);
                return;
            }
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply.error() == QNetworkReply::NoError && status >= 200 && status < 300
                && doc.isObject() && doc.object().value(QStringLiteral("channel_id")).toString() == channelId
                && doc.object().value(QStringLiteral("user_id")).toString() == userId) {
                complete(true);
                return;
            }
            // A cached sidebar row may represent a channel the user left
            // elsewhere. Opening that row must never silently rejoin it.
            if (storage.sidebarMembershipPending(channelId)
                || guard->type != BackendChannel::publicChannel || (status != 404 && status != 403)) {
                complete(false);
                return;
            }
            addUserToChannel(*guard, userId, [complete] { complete(true); },
                             [complete] { complete(false); });
        }));
}

void Backend::retrieveDirectChannel (QString channelID)
{
    NetworkRequest request(_networkSession, "channels/" + channelID);
    LOG_DEBUG("retrieveDirectChannel " << channelID);

    httpConnector.get(request, HttpResponseCallback(
        [this, channelID](const QJsonDocument& doc, const QNetworkReply& reply) {
        const int httpStatus =
            reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply.error() != QNetworkReply::NoError
            || httpStatus < 200 || httpStatus >= 300 || !doc.isObject()) {
            qWarning() << "retrieveDirectChannel failed:" << channelID
                       << "HTTP" << httpStatus << "network error" << reply.error();
            return;
        }

        const QJsonObject channelData = doc.object();
        if (channelData.value("id").toString() != channelID
            || BackendChannel::getChannelType(channelData)
                != BackendChannel::directChannel) {
            qWarning() << "retrieveDirectChannel: invalid channel data for" << channelID;
            return;
        }

        BackendChannel* channel = storage.addDirectChannel(channelData);
        if (!channel) {
            qWarning() << "retrieveDirectChannel: rejected invalid channel" << channelID;
            return;
        }

        LOG_DEBUG("\tNew Channel added: " << channel->id << " " << channel->display_name);
        emit storage.directChannels.onNewChannel(*channel);

        // Match official client visibility for opened direct messages.
        updateUserPreferences(BackendUserPreferences {"direct_channel_show", channel->name, "true"});
    }));
}

void Backend::retrieveChannelPosts (BackendChannel& channel, int page, int perPage)
{
    NetworkRequest request (_networkSession, "channels/" + channel.id + "/posts?page=" + QString::number(page) + "&per_page=" + QString::number(perPage));
    //LOG_DEBUG ("retrieveChannelPosts request for " << channel.display_name << " (" << channel.id << ")");

    httpConnector.get (request, HttpResponseCallback ([this, &channel](const QJsonDocument& doc) {

		//LOG_DEBUG ("retrieveChannelPosts reply for " << channel.display_name << " (" << channel.id << ")");


		QJsonObject root = doc.object();
		channel.addPosts (root.value("order").toArray(), root.value("posts").toObject());
		retrieveChannelPinnedPosts (channel);
    }));
}

void Backend::retrieveChannelPinnedPosts(BackendChannel& channel, std::function<void(bool)> completed)
{
    if (_sessionEndingNotified || _networkSession.retired()) {
        if (completed) completed(false);
        return;
    }
    const QPointer<BackendChannel> target(&channel);
    const auto id = channel.id;
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + id + QStringLiteral("/pinned"));
    httpConnector.get(request, HttpResponseCallback(
        [this, target, id, completed = std::move(completed)](const QJsonDocument& doc, const QNetworkReply& reply) {
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto root = doc.object();
            const bool success = !_sessionEndingNotified && !_networkSession.retired() && target
                && storage.getChannelById(id) == target.data()
                && reply.error() == QNetworkReply::NoError && status >= 200 && status < 300
                && root.value(QStringLiteral("order")).isArray()
                && root.value(QStringLiteral("posts")).isObject();
            if (success)
                target->addPinnedPosts(root.value(QStringLiteral("order")).toArray(),
                                       root.value(QStringLiteral("posts")).toObject());
            if (completed) completed(success);
        }));
}

void Backend::retrieveChannelOlderPosts (BackendChannel& channel, int perPage)
{
	if (channel.posts.empty()) {
		LOG_DEBUG ("retrieveChannelOlderPosts skipped for empty channel " << channel.display_name << " (" << channel.id << ")");
		return;
	}

    NetworkRequest request (_networkSession, "channels/" + channel.id + "/posts?page=" + QString::number(0) + "&per_page=" + QString::number(perPage) + "&before=" + channel.posts.front()->id);

    httpConnector.get (request, HttpResponseCallback ([&channel](const QJsonDocument& doc) {

		LOG_DEBUG ("retrieveChannelOlderPosts reply for " << channel.display_name << " (" << channel.id << ") - since " << channel.posts.front()->id);


		QJsonObject root = doc.object();
		channel.prependPosts (root.value("order").toArray(), root.value("posts").toObject());
    }));
}

void Backend::retrieveChannelUnreadPost(
    BackendChannel& channel,
    std::function<void(const QString&, const QJsonObject&)> responseHandler,
    bool rootsOnly, std::function<QHash<QString, quint64>()> readRoots)
{
    // Reading a root in a thread leaves the server's channel cursor intact.
    // Allow for those IDs in the same request, bounded to one page.
    constexpr int maxUnreadWindow = 200;
    const int limit = rootsOnly && readRoots
        ? 1 + std::min<int>(readRoots().size(), maxUnreadWindow - 1) : 1;
    const QString path = QStringLiteral("users/me/channels/") + channel.id
        + QStringLiteral("/posts/unread?limit_before=0&limit_after=") + QString::number(limit)
        + (rootsOnly ? QStringLiteral("&collapsedThreads=true&skipFetchThreads=true")
                     : QString());
    NetworkRequest request(_networkSession, path);

    const QPointer<Backend> ownerGuard(this);
    const QPointer<BackendChannel> channelGuard(&channel);
    const QString channelId = channel.id;
    httpConnector.get(request, HttpResponseCallback(
        [ownerGuard, channelGuard, channelId, responseHandler = std::move(responseHandler),
         rootsOnly, readRoots = std::move(readRoots)](
            const QJsonDocument& doc, const QNetworkReply& reply) {
            if (!ownerGuard)
                return;
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply.error() != QNetworkReply::NoError || status < 200 || status >= 300
                || !channelGuard
                || ownerGuard->getStorage().getChannelById(channelId) != channelGuard.data()) {
                if (responseHandler)
                    responseHandler({}, {});
                return;
            }

            // A concurrent read or manual rewind can change the exclusions
            // while the request is in flight.
            const auto excluded = rootsOnly && readRoots ? readRoots() : QHash<QString, quint64>{};
            const auto* user = ownerGuard->getStorage().loginUser;
            const QString firstUnreadPost = selectChannelUnreadPostId(doc.object(), rootsOnly, excluded,
                user && !excluded.isEmpty() ? user->id : QString());
            if (responseHandler) {
                const auto posts = doc.object().value(QStringLiteral("posts")).toObject();
                responseHandler(firstUnreadPost, posts.value(firstUnreadPost).toObject());
            }
            if (!firstUnreadPost.isEmpty() && ownerGuard && channelGuard
                && ownerGuard->getStorage().getChannelById(channelId) == channelGuard.data())
                emit ownerGuard->onUnreadPostsAtStartup(*channelGuard.data());
        }));
}

void Backend::retrieveChannelMember (BackendChannel& channel, const BackendUser& user)
{
	NetworkRequest request (_networkSession, "channels/" + channel.id + "/members/" + user.id);
	RequestTrackerEntry trackedEntry (RequestTrackerID::channelMember, &channel, &user);

	if (requestTracker.hasEntry (trackedEntry)) {
		LOG_DEBUG ("retrieveChannelMember for channel '" << channel.name << "', user '" << user.serverDisplayName() << "': skipped because of existing request");
		return;
	}

	LOG_DEBUG ("retrieveChannelMember for channel '" << channel.name << "', user '" << user.serverDisplayName() << "'");

	requestTracker.addEntry (trackedEntry);

	httpConnector.get (request, HttpResponseCallback ([this, &channel, &user, trackedEntry](const QJsonDocument& doc) {

		channel.addMember (storage, doc.object());
		requestTracker.eraseEntry (trackedEntry);
		emit (channel.onUserAdded (user));
	}));
}

void Backend::retrievePollMetadata(BackendPoll& poll, StatusUpdateResult callback)
{
    NetworkRequest request(_networkSession, NetworkRequest::matterpoll, "polls/" + poll.id + "/metadata");
    const QPointer<BackendPoll> pollGuard(&poll);
    const QPointer<Backend> session(this);
    httpConnector.get(request, HttpResponseCallback([pollGuard, session, callback](
        const QJsonDocument& doc, const QNetworkReply& reply) {
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool success = session && pollGuard && !session->_networkSession.retired()
            && reply.error() == QNetworkReply::NoError && status >= 200 && status < 300 && doc.isObject();
        if (success)
            pollGuard->fillMetadata(doc.object());
        if (callback)
            callback(success, success || reply.error() == QNetworkReply::OperationCanceledError
                ? QString() : reply.errorString());
    }));
}

void Backend::markChannelAsViewed (BackendChannel& channel)
{
	QJsonObject  json;

	json.insert ("channel_id", channel.id);

    // Advertise CRT support even when the user disables CRT. The server
    // checks that preference separately; without this capability it may
    // mark every followed thread in the channel read along with the roots.
    json.insert("collapsed_threads_supported", true);

	//maybe add prev_channel_id, the Mattermost API supports it
	//json.insert ("prev_channel_id", channel.id);

	NetworkRequest request (_networkSession, "channels/members/me/view");

    httpConnector.post(request, json, HttpResponseCallback(
        [this, channelId = channel.id](const QJsonDocument&, const QNetworkReply& reply) {
            if (!_sessionEndingNotified && loggedIn() && reply.error() == QNetworkReply::NoError
                && reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
                readReceipts().notifyDirect(channelId);
        }));
}

void Backend::addPost(BackendChannel& channel, const QString& message,
                      const QList<QString>& attachments, const QString& rootId)
{
    postCreator().createPost(channel, message, attachments, rootId);
}

void Backend::addPost(BackendChannel& channel, const QString& message,
                      const QList<QString>& attachments, const QString& rootId,
                      const QJsonObject& props)
{
    postCreator().createPost(channel, message, attachments, rootId, props);
}

void Backend::editPost(const QString& postId, const QString& message,
                       const QList<QString>& attachments)
{
    postCreator().editPost(postId, message, attachments);
}

static HttpResponseCallback postActionResponse(std::function<void(bool)> done)
{
    return HttpResponseCallback([done](const QJsonDocument&, const QNetworkReply& reply) {
        const int code = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (done) done(reply.error() == QNetworkReply::NoError && code >= 200 && code < 300);
    });
}

void Backend::deletePost (const QString postID)
{
    deletePostChecked(postID, {});
}

void Backend::deletePostChecked (const QString postID, std::function<void(bool)> done)
{
	NetworkRequest request (_networkSession, "posts/" + postID);

	httpConnector.del(request, QByteArrayCreator(QByteArray()), postActionResponse(done));
}

void Backend::pinPost(const QString& postId, const QString& channelId)
{
    setPostPinned(postId, channelId, true);
}

void Backend::unpinPost(const QString& postId, const QString& channelId)
{
    setPostPinned(postId, channelId, false);
}

void Backend::setPostPinned(const QString& postId, const QString& channelId, bool pinned)
{
    setPostPinnedChecked(postId, channelId, pinned, {});
}

void Backend::setPostPinnedChecked(const QString& postId, const QString& channelId, bool pinned, std::function<void(bool)> done)
{
    const QPointer<BackendChannel> target(storage.getChannelById(channelId));
    if (_sessionEndingNotified || _networkSession.retired() || postId.isEmpty()
        || !target || pinChangePending(postId)) {
        if (done) done(false);
        return;
    }
    _pendingPins.insert(postId);
    emit pinPendingChanged(postId);
    const auto finish = [this, postId] {
        _pendingPins.remove(postId);
        emit pinPendingChanged(postId);
    };
    NetworkRequest request(_networkSession, QStringLiteral("posts/") + postId
        + (pinned ? QStringLiteral("/pin") : QStringLiteral("/unpin")));
    httpConnector.post(request, QByteArray(), HttpResponseCallback(
        [this, target, postId, pinned, done = std::move(done), finish](const QJsonDocument&, const QNetworkReply& reply) {
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool success = !_sessionEndingNotified && !_networkSession.retired()
                && reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
            if (success && target) {
                target->setPostPinned(postId, pinned);
                retrieveChannelPinnedPosts(*target, [this, postId, pinned, target, finish](bool refreshed) {
                    // A pinned snapshot can outlive its resident post. Keep a
                    // confirmed unpin even when the follow-up GET fails.
                    if (!refreshed && !pinned && target && !_sessionEndingNotified) {
                        auto& posts = target->pinnedPosts;
                        const auto count = posts.size();
                        posts.remove_if([&postId](const auto& item) { return item && item->id == postId; });
                        if (posts.size() != count) emit target->onPinnedPostsReceived();
                    }
                    finish();
                });
            } else {
                finish();
            }
            if (done) done(success);
        }));
}

void Backend::addPoll(BackendChannel& channel, const BackendNewPollData& pollData)
{
    postCreator().submitPoll(channel, pollData);
}

void Backend::reactToPost(const BackendPost& post, const QString& emojiName, ReactionAction action)
{
    reactToPostChecked(post, emojiName, action, {});
}

void Backend::reactToPostChecked(const BackendPost& post, const QString& emojiName, ReactionAction action, std::function<void(bool)> done)
{
    if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser
        || post.id.isEmpty() || post.isDeleted || emojiName.isEmpty()) {
        if (done) done(false);
        return;
    }
    const bool present = post.hasReaction(storage.loginUser->id, emojiName);
    if (present) {
        if (action == ReactionAction::Toggle) {
            removePostReactionChecked(post.id, emojiName, done);
        } else if (done) done(true);
    } else {
        addPostReactionChecked(post.id, emojiName, done);
    }
}

void Backend::addPostReaction(const QString& postID, const QString& emojiName)
{
    addPostReactionChecked(postID, emojiName, {});
}

void Backend::addPostReactionChecked(const QString& postID, const QString& emojiName, std::function<void(bool)> done)
{
	QJsonObject json {
		{"user_id", getLoginUser().id},
		{"post_id", postID},
		{"emoji_name", emojiName},
		{"create_at", 0},
	};

	NetworkRequest request(_networkSession, "reactions");
	httpConnector.post(request, json, postActionResponse(done));
}

void Backend::removePostReaction(const QString& postID, const QString& emojiName)
{
    removePostReactionChecked(postID, emojiName, {});
}

void Backend::removePostReactionChecked(const QString& postID, const QString& emojiName, std::function<void(bool)> done)
{
    const QByteArray encodedEmoji = QUrl::toPercentEncoding(emojiName);
    NetworkRequest request(_networkSession, 
        QStringLiteral("users/") + getLoginUser().id
        + QStringLiteral("/posts/") + postID
        + QStringLiteral("/reactions/")
        + QString::fromLatin1(encodedEmoji));
    httpConnector.del(request, QByteArrayCreator(QByteArray()), postActionResponse(done));
}

void Backend::sendPostAction(const BackendPost& post, const QString& action,
                             const QString& teamContextId, StatusUpdateResult callback, const QString& requestContext)
{
    const QString channelId = post.channel_id;
    const auto* channel = storage.getChannelById(channelId);
    const QString teamId = channel && channel->team ? channel->team->id : teamContextId;
    NetworkRequest request(_networkSession, "posts/" + post.id + "/actions/" + action);
    const QPointer<Backend> session(this);
    httpConnector.post(request, QByteArray(), HttpResponseCallback([session, channelId, teamId, callback, requestContext](
        const QJsonDocument& doc, const QNetworkReply& reply) {
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = doc.object();
        const auto outcome = result.value("status").toString();
        const auto integrationError = result.value("error").toString();
        const bool success = session && !session->_networkSession.retired()
            && reply.error() == QNetworkReply::NoError && status >= 200 && status < 300
            && integrationError.isEmpty() && (outcome.isEmpty() || outcome == QLatin1String("OK"));
        if (success && outcome == QLatin1String("OK")) {
            const auto trigger = doc.object().value("trigger_id").toString();
            if (!trigger.isEmpty())
                session->serverDialogsMap.addEvent(trigger, channelId, teamId, requestContext);
        }
        if (callback) {
            QString error;
            if (!success && reply.error() != QNetworkReply::OperationCanceledError) {
                error = !integrationError.isEmpty() ? integrationError : result.value("message").toString();
                if (error.isEmpty())
                    error = reply.error() == QNetworkReply::NoError ? QObject::tr("Post action was rejected.") : reply.errorString();
            }
            callback(success, error);
        }
    }));
}

void Backend::uploadFile(
    BackendChannel& channel,
    const QString& filePath,
    std::function<void(QString, QString)> responseHandler,
    HTTPConnector::UploadProgressHandler progressHandler, UploadTarget target, const QByteArray& contents)
{
    const QFileInfo fileInfo(filePath);
    auto multipart =
        QSharedPointer<QHttpMultiPart>::create(QHttpMultiPart::FormDataType);

    QHttpPart channelPart;
    channelPart.setHeader(
        QNetworkRequest::ContentDispositionHeader,
        QStringLiteral("form-data; name=\"channel_id\""));
    channelPart.setBody(channel.id.toUtf8());
    multipart->append(channelPart);

    const QString clientId =
        QUuid::createUuid().toString(QUuid::WithoutBraces);
    QHttpPart clientIdPart;
    clientIdPart.setHeader(
        QNetworkRequest::ContentDispositionHeader,
        QStringLiteral("form-data; name=\"client_ids\""));
    clientIdPart.setBody(clientId.toUtf8());
    multipart->append(clientIdPart);

    // Mattermost's streaming multipart parser expects metadata first and the
    // file part last. This is also the order used by the official web client.
    auto* file = contents.isNull() ? new QFile(filePath, multipart.data()) : nullptr;
    if (file && !file->open(QIODevice::ReadOnly)) {
        const QString error = file->errorString();
        qWarning() << "Cannot open attachment" << filePath << ':' << error;
        if (responseHandler) {
            responseHandler(QString(), error);
        }
        return;
    }

    const qint64 size = file ? file->size() : contents.size();
    const QString limitError = storage.attachmentLimits().error(size);
    if (!limitError.isEmpty()) {
        if (responseHandler)
            responseHandler(QString(), limitError);
        return;
    }

    QString escapedName = fileInfo.fileName();
    escapedName.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escapedName.replace(QLatin1Char('"'), QStringLiteral("\\\""));

    QHttpPart filePart;
    filePart.setHeader(
        QNetworkRequest::ContentDispositionHeader,
        QStringLiteral("form-data; name=\"files\"; filename=\"%1\"")
            .arg(escapedName));

    const QString mimeType =
        QMimeDatabase().mimeTypeForFile(
            filePath, QMimeDatabase::MatchExtension).name();
    if (!mimeType.isEmpty()) {
        filePart.setHeader(QNetworkRequest::ContentTypeHeader, mimeType);
    }
    if (file) filePart.setBodyDevice(file);
    else filePart.setBody(contents);
    multipart->append(filePart);

    NetworkRequest request(_networkSession, target == UploadTarget::Bookmark
        ? QStringLiteral("files?bookmark=true") : QStringLiteral("files"));
    request.setFormDataBoundary(*multipart);
    request.setRawHeader("Accept", "application/json");

    const QString connectionId = webSocketConnector.connectionId();
    if (!connectionId.isEmpty()) {
        request.setRawHeader("Connection-Id", connectionId.toUtf8());
    }

    qCInfo(lcUploadTrace).nospace()
        << "UPLOAD_PREPARE clientId=" << clientId
        << " channel=" << channel.id
        << " file=" << fileInfo.fileName()
        << " bytes=" << size
        << " mime=" << mimeType
        << " endpoint=files"
        << " hasSessionCookie=" << !request.rawHeader("Cookie").isEmpty()
        << " hasConnectionId=" << !connectionId.isEmpty();

    httpConnector.post(
        request,
        multipart,
        HttpResponseCallback(
            [responseHandler = std::move(responseHandler),
             clientId,
             fileName = fileInfo.fileName()](
                QVariant status, QByteArray data, const QNetworkReply& reply) mutable {
                const int httpStatus =
                    reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const QSslConfiguration ssl = reply.sslConfiguration();
                qCInfo(lcUploadTrace).nospace()
                    << "UPLOAD_REPLY clientId=" << clientId
                    << " file=" << fileName
                    << " networkError=" << status.toInt()
                    << " http=" << httpStatus
                    << " contentType=" << reply.header(QNetworkRequest::ContentTypeHeader).toString()
                    << " responseBytes=" << data.size()
                    << " qt=" << qVersion()
                    << " sslBuild=" << QSslSocket::sslLibraryBuildVersionString()
                    << " sslRuntime=" << QSslSocket::sslLibraryVersionString()
                    << " tlsProtocol=" << static_cast<int>(ssl.sessionProtocol())
                    << " cipher=" << ssl.sessionCipher().name()
                    << " http2="
                    << reply.attribute(QNetworkRequest::Http2WasUsedAttribute)
                           .toBool();

#ifdef MATTERLEAST_DEBUG_UPLOAD_HEADERS
                qCInfo(lcUploadTrace).nospace()
                    << "UPLOAD_REQUEST_HEADERS clientId=" << clientId
                    << " headers={"
                    << requestHeadersForUploadTrace(reply.request())
                    << "}";

                qCInfo(lcUploadTrace).nospace()
                    << "UPLOAD_RESPONSE_HEADERS clientId=" << clientId
                    << " headers={"
                    << replyHeadersForUploadTrace(reply)
                    << "}";
#else
                qCDebug(lcUploadTrace).nospace()
                    << "UPLOAD_HEADER_COUNTS clientId=" << clientId
                    << " request=" << reply.request().rawHeaderList().size()
                    << " response=" << reply.rawHeaderList().size();
#endif

                const QJsonDocument document = QJsonDocument::fromJson(data);
                if (status.toInt() != QNetworkReply::NoError) {
                    QString error = httpStatus == 413
                        ? QObject::tr("Attachment rejected: server or proxy upload size limit exceeded.")
                        : reply.errorString();
                    if (document.isObject()) {
                        const QString serverMessage =
                            document.object().value("message").toString();
                        if (!serverMessage.isEmpty()) {
                            error = serverMessage;
                        }
                    }

                     qCWarning(lcUploadTrace).nospace()
                        << "UPLOAD_FAILED clientId=" << clientId
                        << " file=" << fileName
                        << " http=" << httpStatus
                        << " networkError=" << status.toInt()
                        << " http2=" << reply.attribute(QNetworkRequest::Http2WasUsedAttribute).toBool()
                        << " responseBytes=" << data.size()
                        << " jsonObject=" << document.isObject()
                        << " hasRequestId=" << reply.hasRawHeader("X-Request-Id")
                        << " hasServerVersion=" << reply.hasRawHeader("X-Version");

                    if (responseHandler) {
                        responseHandler(QString(), error);
                    }
                    return;
                }

                const QJsonArray infos =
                    document.object().value("file_infos").toArray();
                if (infos.isEmpty()) {
                    qCWarning(lcUploadTrace).nospace()
                        << "UPLOAD_INVALID_REPLY clientId=" << clientId
                        << " file=" << fileName
                        << " reason=no-file-infos";
                    if (responseHandler) {
                        responseHandler(
                            QString(),
                            QStringLiteral("Upload returned no file information"));
                    }
                    return;
                }

                const QString fileId =
                    infos.first().toObject().value("id").toString();
                if (fileId.isEmpty()) {
                    qCWarning(lcUploadTrace).nospace()
                        << "UPLOAD_INVALID_REPLY clientId=" << clientId
                        << " file=" << fileName
                        << " reason=empty-file-id";
                    if (responseHandler) {
                        responseHandler(
                            QString(),
                            QStringLiteral("Upload returned an empty file id"));
                    }
                    return;
                }

                qCInfo(lcUploadTrace).nospace()
                    << "UPLOAD_ACCEPTED clientId=" << clientId
                    << " file=" << fileName
                    << " fileId=" << fileId;

                if (responseHandler) {
                    responseHandler(fileId, QString());
                }
            }),
        std::move(progressHandler));
}

void Backend::createChannel(BackendTeam& team,
                            const QString& name,
                            const QString& displayName,
                            const QString& purpose,
                            bool privateChannel,
                            std::function<void(BackendChannel&)> callback,
                            std::function<void(const QString&)> failure,
                            const QString& topic)
{
    if (_sessionEndingNotified || _networkSession.retired()
        || storage.getTeamById(team.id) != &team
        || !validChannelUrlName(name) || !validChannelDisplayName(displayName) || topic.size() > 1024) {
        if (failure) failure(tr("Invalid channel name or unavailable team."));
        return;
    }
    QJsonObject payload {
        {QStringLiteral("team_id"), team.id},
        {QStringLiteral("name"), name},
        {QStringLiteral("display_name"), displayName},
        {QStringLiteral("purpose"), purpose},
        {QStringLiteral("header"), topic},
        {QStringLiteral("type"), privateChannel ? QStringLiteral("P")
                                                : QStringLiteral("O")},
    };

    QPointer<BackendTeam> teamGuard(&team);
    NetworkRequest request(_networkSession, QStringLiteral("channels"));
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, teamGuard, callback = std::move(callback), failure = std::move(failure)](
            const QJsonDocument& doc, const QNetworkReply& reply) mutable {
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (_sessionEndingNotified || _networkSession.retired() || !teamGuard
                || reply.error() != QNetworkReply::NoError || status < 200 || status >= 300
                || !doc.isObject()) {
                if (failure) {
                    const auto error = doc.object().value(QStringLiteral("message")).toString();
                    failure(error.isEmpty() ? tr("Could not create channel.") : error);
                }
                return;
            }

            const auto object = doc.object();
            const auto id = object.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || object.value(QStringLiteral("team_id")).toString() != teamGuard->id) {
                if (failure) failure(tr("Invalid channel response."));
                return;
            }
            auto* channel = storage.getChannelById(id);
            if (!channel) channel = storage.addTeamChannel(*teamGuard, object);
            if (!channel || channel->team != teamGuard.data()) {
                if (failure) failure(tr("Invalid channel response."));
                return;
            }
            storage.confirmChannelMembership(id);

            emit teamGuard->onNewChannel(*channel);
            if (callback) {
                callback(*channel);
            }
        }));
}

void Backend::createDirectChannel(const BackendUser& user,
                                  std::function<void(BackendChannel&)> callback)
{
    createDirectChannelDetailed(
        user, [callback = std::move(callback)](
                  BackendChannel* channel, const QString&) mutable {
            if (channel && callback) {
                callback(*channel);
            }
        });
}

void Backend::createDirectChannelDetailed(
    const BackendUser& user,
    std::function<void(BackendChannel*, const QString&)> callback)
{
    if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser
        || user.id.isEmpty() || getLoginUser().id.isEmpty()) {
        if (callback) {
            callback(nullptr, tr("Cannot create a direct conversation without user IDs."));
        }
        return;
    }

    QJsonArray json {getLoginUser().id, user.id};
    NetworkRequest request(_networkSession, QStringLiteral("channels/direct"));
    httpConnector.post(request, json, HttpResponseCallback(
        [this, callback = std::move(callback)](
            QVariant status, QByteArray response, const QNetworkReply& reply) mutable {
        const QJsonDocument doc = QJsonDocument::fromJson(response);
        const int httpStatus = reply.attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser
            || status.toInt() != QNetworkReply::NoError || httpStatus < 200
            || httpStatus >= 300 || !doc.isObject()) {
            if (callback) {
                const QString serverError = doc.object().value(
                    QStringLiteral("message")).toString();
                callback(nullptr, !serverError.isEmpty()
                    ? serverError : reply.errorString());
            }
            return;
        }

        const QString id = doc.object().value(QStringLiteral("id")).toString();
        const bool alreadyKnown = !id.isEmpty() && storage.getChannelById(id);
        BackendChannel* channel = storage.addDirectChannel(doc.object());
        if (!channel) {
            if (callback) {
                callback(nullptr, tr("The server returned an invalid direct channel."));
            }
            return;
        }

        LOG_DEBUG("\tNew Channel added: " << channel->id << " " << channel->display_name);
        if (!alreadyKnown) {
            emit storage.directChannels.onNewChannel(*channel);
        }

        updateUserPreferences(BackendUserPreferences {
            QStringLiteral("direct_channel_show"), channel->name, QStringLiteral("true")});

        if (callback) {
            callback(channel, {});
        }
    }));
}

void Backend::createGroupChannel(
    const QStringList& requestedUserIds,
    std::function<void(BackendChannel&)> callback,
    std::function<void(const QString&)> failure)
{
    if (_sessionEndingNotified || _networkSession.retired() || !storage.loginUser) {
        if (failure) failure(tr("No active session."));
        return;
    }
    QStringList userIds = requestedUserIds;
    userIds.removeAll(QString());
    userIds.removeDuplicates();
    userIds.removeAll(getLoginUser().id);

    QJsonArray payload;
    for (const QString& userId : std::as_const(userIds)) {
        payload.append(userId);
    }
    if (payload.isEmpty()) {
        if (failure) failure(tr("Choose participants."));
        return;
    }

    NetworkRequest request(_networkSession, QStringLiteral("channels/group"));
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, callback = std::move(callback), failure = std::move(failure)](
            const QJsonDocument& doc, const QNetworkReply& reply) mutable {
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (_sessionEndingNotified || _networkSession.retired()
                || reply.error() != QNetworkReply::NoError || status < 200 || status >= 300 || !doc.isObject()) {
                if (failure) {
                    const auto error = doc.object().value(QStringLiteral("message")).toString();
                    failure(error.isEmpty() ? tr("Could not create group conversation.") : error);
                }
                return;
            }

            const QString channelId =
                doc.object().value(QStringLiteral("id")).toString();
            const bool alreadyKnown = !channelId.isEmpty()
                && storage.getChannelById(channelId);

            BackendChannel* channel = storage.addGroupChannel(doc.object());
            if (!channel) {
                if (failure) failure(tr("Invalid group conversation response."));
                return;
            }

            updateUserPreferences(BackendUserPreferences {
                QStringLiteral("group_channel_show"), channel->id,
                QStringLiteral("true")});

            if (!alreadyKnown) {
                emit storage.groupChannels.onNewChannel(*channel);
            }
            if (callback) {
                callback(*channel);
            }
        }));
}

void Backend::retrieveGroupConversionTeams(const QString& channelId,
    std::function<void(QJsonArray, const QString&)> callback)
{
    QPointer<BackendChannel> channel(storage.getChannelById(channelId));
    if (!channel || channel->type != BackendChannel::groupChannel) {
        if (callback) callback({}, tr("The group message is no longer available."));
        return;
    }
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channelId
                           + QStringLiteral("/common_teams"));
    httpConnector.get(request, HttpResponseCallback(
        [channel, callback = std::move(callback)](const QJsonDocument& doc, const QNetworkReply& reply) {
        if (!callback) return;
        if (!channel || channel->type != BackendChannel::groupChannel) {
            callback({}, tr("The group message is no longer available."));
            return;
        }
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply.error() != QNetworkReply::NoError || status < 200 || status >= 300 || !doc.isArray()) {
            const QString error = doc.object().value(QStringLiteral("message")).toString();
            callback({}, !error.isEmpty() ? error : reply.errorString());
            return;
        }
        callback(doc.array(), {});
    }));
}

BackendChannel* Backend::applyConvertedGroupChannel(const QJsonObject& channelData)
{
    auto* existing = storage.getChannelById(channelData.value(QStringLiteral("id")).toString());
    const bool wasGroup = existing && existing->type == BackendChannel::groupChannel;
    QPointer<BackendChannel> channel(storage.applyConvertedGroupChannel(channelData));
    if (!channel || !wasGroup) return channel.data();
    emit channel->onUpdated();
    if (!channel) return nullptr;
    emit groupChannelConverted(channel->id);
    if (channel && channel->team)
        emit channel->team->onNewChannel(*channel);
    return channel.data();
}

void Backend::convertGroupMessageToChannel(const QString& channelId, const QString& teamId,
    const QString& name, const QString& displayName, StatusUpdateResult callback)
{
    QPointer<BackendChannel> channel(storage.getChannelById(channelId));
    if (!channel || channel->type != BackendChannel::groupChannel
        || !storage.getTeamById(teamId) || !validChannelUrlName(name)
        || !validChannelDisplayName(displayName)) {
        if (callback) callback(false, tr("Invalid group message or destination channel."));
        return;
    }
    const QJsonObject payload {{QStringLiteral("channel_id"), channelId},
        {QStringLiteral("team_id"), teamId}, {QStringLiteral("name"), name},
        {QStringLiteral("display_name"), displayName}};
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channelId
                           + QStringLiteral("/convert_to_channel"));
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, channel, channelId, teamId, callback = std::move(callback)](
            const QJsonDocument& doc, const QNetworkReply& reply) {
        if (!channel) {
            if (callback) callback(false, tr("The group message is no longer available."));
            return;
        }
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply.error() != QNetworkReply::NoError || status < 200 || status >= 300 || !doc.isObject()) {
            const QString error = doc.object().value(QStringLiteral("message")).toString();
            if (callback) callback(false, !error.isEmpty() ? error : reply.errorString());
            return;
        }
        const QJsonObject data = doc.object();
        const bool alreadyConverted = channel->type == BackendChannel::privateChannel;
        if (data.value(QStringLiteral("id")).toString() != channelId
            || data.value(QStringLiteral("team_id")).toString() != teamId
            || !applyConvertedGroupChannel(data)) {
            if (callback) callback(false, tr("The server returned an invalid converted channel."));
            return;
        }
        // channel_updated may have preceded the server's category updates.
        // Refresh once more on REST success if the transition was applied early.
        if (alreadyConverted)
            emit groupChannelConverted(channelId);
        if (callback) callback(true, {});
    }));
}

void Backend::addUserToChannel (const BackendChannel& channel,
                                const QString& userID,
                                std::function<void()> callback,
                                std::function<void()> failure)
{
	QJsonObject json {
		{"user_id", userID}
	};

	NetworkRequest request (_networkSession, "channels/" + channel.id + "/members");

	httpConnector.post(request, json, HttpResponseCallback(
        [callback = std::move(callback), failure = std::move(failure)](QVariant status, QByteArray) mutable {
            if (status.toInt() == QNetworkReply::NoError) {
                if (callback) callback();
            } else if (failure) {
                failure();
            }
        }));
}

void Backend::removeUserFromChannel(const BackendChannel& channel, const QString& userID,
                                    StatusUpdateResult completed)
{
    if (_sessionEndingNotified || _networkSession.retired() || channel.id.isEmpty()
        || userID.isEmpty() || storage.getChannelById(channel.id) != &channel) {
        if (completed) completed(false, tr("Channel member is unavailable."));
        return;
    }
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channel.id
        + QStringLiteral("/members/") + userID);
    // WebSocket membership events still own canonical catalog mutation.
    // The initiating UI additionally needs a real success/failure response.
    httpConnector.del(request, QByteArrayCreator(QByteArray()), HttpResponseCallback(
        [completed = std::move(completed)](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (!completed) return;
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool success = reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
            const auto error = doc.object().value(QStringLiteral("message")).toString();
            completed(success, success ? QString() : error.isEmpty() ? reply.errorString() : error);
        }));
}

void Backend::joinChannel (const BackendChannel& channel,
                           std::function<void()> callback)
{
	return addUserToChannel(channel, getLoginUser().id, std::move(callback));
}

void Backend::leaveChannel(const BackendChannel& channel, StatusUpdateResult completed)
{
    if (!storage.loginUser) {
        if (completed) completed(false, tr("No active user."));
        return;
    }
    removeUserFromChannel(channel, storage.loginUser->id, std::move(completed));
}

void Backend::addUserToTeam (const BackendTeam& team, const QString& userID)
{
	QJsonObject json {
		{"user_id", userID},
		{"team_id", team.id}
	};

	NetworkRequest request (_networkSession, "teams/" + team.id + "/members");

	httpConnector.post (request, json, HttpResponseCallback ([](QVariant, QByteArray) {

	}));
}

void Backend::removeUserFromTeam(const BackendTeam& team, const QString& userID,
                                 StatusUpdateResult completed)
{
    if (_sessionEndingNotified || _networkSession.retired() || team.id.isEmpty()
        || userID.isEmpty() || team.delete_at || storage.getTeamById(team.id) != &team) {
        if (completed) completed(false, tr("Team member is unavailable."));
        return;
    }
    NetworkRequest request(_networkSession, QStringLiteral("teams/") + team.id
        + QStringLiteral("/members/") + userID);
    // Membership events and catalog reconciliation still own Storage changes.
    httpConnector.del(request, QByteArrayCreator(QByteArray()), HttpResponseCallback(
        [completed = std::move(completed)](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (!completed) return;
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool success = reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
            const auto error = doc.object().value(QStringLiteral("message")).toString();
            completed(success, success ? QString() : error.isEmpty() ? reply.errorString() : error);
        }));
}


void Backend::sendSubmitDialog(const QJsonDocument& json, StatusUpdateResult callback)
{
    // Submissions can contain private data. Never log them.
    NetworkRequest request(_networkSession, "actions/dialogs/submit");
    httpConnector.post(request, json, HttpResponseCallback([callback](const QJsonDocument& doc, const QNetworkReply& reply) {
        if (!callback)
            return;
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto object = doc.object();
        const auto errors = object.value(QStringLiteral("errors")).toObject();
        const auto message = object.value(QStringLiteral("error")).toString();
        const bool success = reply.error() == QNetworkReply::NoError && status >= 200 && status < 300
            && errors.isEmpty() && message.isEmpty();
        QString error;
        if (!success && reply.error() != QNetworkReply::OperationCanceledError) {
            error = !message.isEmpty() ? message : !errors.isEmpty()
                ? errors.constBegin().value().toString() : reply.errorString();
            if (error.isEmpty())
                error = QObject::tr("Dialog submission failed.");
        }
        callback(success, error);
    }));
}

const BackendUser& Backend::getLoginUser () const
{
	return *storage.loginUser;
}

AttachmentUploadService& Backend::attachmentUploads()
{
    if (!_attachmentUploads)
        _attachmentUploads = new AttachmentUploadService(*this);
    return *_attachmentUploads;
}

PostCreateService& Backend::postCreator()
{
    if (!_postCreator)
        _postCreator = new PostCreateService(*this);
    return *_postCreator;
}

ReadReceiptService& Backend::readReceipts()
{
    if (!_readReceipts)
        _readReceipts = new ReadReceiptService(*this);
    return *_readReceipts;
}

Storage& Backend::getStorage ()
{
	return storage;
}

ServerDialogsMap& Backend::getServerDialogsMap ()
{
	return serverDialogsMap;
}

} /* namespace Mattermost */
