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
#include "backend/AccountIdentity.h"
#include "backend/ChannelUnreadPostSelection.h"
#include "LoginResponsePolicy.h"

#include <iostream>
#include <memory>
#include <utility>
#include <limits>
#include <QSharedPointer>
#include <QtWebSockets/QWebSocket>
#include <QNetworkCookie>
#include <QNetworkReply>
#include <QNetworkRequest>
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
#include "PostRepository.h"
#include "RealtimeFallbackService.h"
#include "FollowingModel.h"
#include "AttachmentService.h"
#include "AttachmentUploadService.h"
#include "PostCreateService.h"
#include "ServerUiService.h"
#include "ConversationsManager.h"
#include "PendingPostService.h"
#include "DraftService.h"
#include "CustomEmojiService.h"
#include "navigation/AppNavigationService.h"
#include "UploadTrace.h"
#include "PublicChannelPaging.h"
#include "types/BackendPoll.h"
#include "types/BackendNewPollData.h"
#include "reactions/ReactionUsageTracker.h"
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

    // Only official Calls-plugin paths are permitted. URL, host, headers,
    // token, and cookies are constructed by the main client's network layer.
    if (!loggedIn()) {
        reject(QStringLiteral("Mattermost session is not authenticated"));
        return;
    }
    if (!relativePath.startsWith(QStringLiteral("plugins/com.mattermost.calls/"))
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
    const HttpResponseCallback handler(
        [lifetime, pending, method](QVariant, QByteArray payload,
                                    const QNetworkReply& reply) {
            if (!lifetime || !*pending) {
                return; // Callbacks were cleared before plugin unload.
            }
            const int status = reply.attribute(
                QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status < 200 || status >= 300) {
                // Log the effective URL after redirects, never credentials,
                // query parameters, cookies or response bodies.
                const QString url = reply.url().toString(
                    QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
                qWarning().noquote()
                    << "MatterLeast Calls HTTP request failed:"
                    << method << url
                    << "status=" << status
                    << "networkError=" << static_cast<int>(reply.error())
                    << "contentType=" << reply.header(
                           QNetworkRequest::ContentTypeHeader).toString();
            }
            (*pending)(status, QJsonDocument::fromJson(payload).object());
        });
    if (method == QLatin1String("GET")) {
        httpConnector.get(request, handler);
    } else if (method == QLatin1String("POST")) {
        httpConnector.post(request, QJsonDocument(body), handler);
    } else {
        httpConnector.put(request, QJsonDocument(body), handler);
    }
}

bool Backend::handleEphemeralMessage(const QJsonObject& data)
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
    if (post.isEmpty()) {
        return false;
    }

    auto& ui = ServerUiService::instance(*this);
    const bool handled = ui.dispatchEphemeralPost(post);
    if (!handled) {
        ui.notifyEphemeralMessage(post.value(QStringLiteral("message")).toString());
    }
    return handled;
}

bool Backend::hasVisibleTypingView(const QString& channelId,
                                   const QString& parentId) const
{
    return !_typingViews.value(TypingActivityState::contextKey(
        channelId, parentId)).isEmpty();
}

void Backend::dropTypingView(QObject* view)
{
    for (auto it = _typingViews.begin(); it != _typingViews.end();) {
        it->remove(view);
        if (it->isEmpty()) {
            const QString context = it.key();
            it = _typingViews.erase(it);
            _lastTypingSentMs.remove(context);
            if (_typingActivity.clearContext(
                    TypingActivityState::channelFromKey(context),
                    TypingActivityState::parentFromKey(context))) {
                scheduleTypingExpiration();
                emit typingChanged(TypingActivityState::channelFromKey(context),
                                   TypingActivityState::parentFromKey(context));
            }
        } else {
            ++it;
        }
    }
}

void Backend::setTypingViewVisible(QObject* view, const QString& channelId,
                                   const QString& parentId, bool visible)
{
    if (!view || channelId.isEmpty()) {
        return;
    }
    if (visible && !_typingTrackedViews.contains(view)) {
        _typingTrackedViews.insert(view);
        connect(view, &QObject::destroyed, this, [this, view] {
            dropTypingView(view);
            _typingTrackedViews.remove(view);
        });
    }

    // The context is specified by the surface, not by the active global team.
    const QString key = TypingActivityState::contextKey(channelId, parentId);
    if (visible) {
        _typingViews[key].insert(view);
    } else {
        auto it = _typingViews.find(key);
        if (it != _typingViews.end()) {
            it->remove(view);
            if (it->isEmpty()) {
                _typingViews.erase(it);
                _lastTypingSentMs.remove(key);
                if (_typingActivity.clearContext(channelId, parentId)) {
                    scheduleTypingExpiration();
                    emit typingChanged(channelId, parentId);
                }
            }
        }
    }
}

void Backend::scheduleTypingExpiration()
{
    const qint64 next = _typingActivity.nextExpiryMs();
    if (next == std::numeric_limits<qint64>::max()) {
        _typingExpiryTimer.stop();
        return;
    }
    const qint64 remaining = std::max<qint64>(1, next - _typingClock.elapsed());
    _typingExpiryTimer.start(static_cast<int>(std::min<qint64>(remaining, 600000)));
}

void Backend::clearTypingActivity()
{
    _typingExpiryTimer.stop();
    _lastTypingSentMs.clear();
    for (const QString& context : _typingActivity.clear()) {
        emit typingChanged(TypingActivityState::channelFromKey(context),
                           TypingActivityState::parentFromKey(context));
    }
}

QStringList Backend::typingUsers(const QString& channelId,
                                 const QString& parentId) const
{
    return hasVisibleTypingView(channelId, parentId)
        ? _typingActivity.users(channelId, parentId) : QStringList();
}

void Backend::noteUserTyping(const QString& channelId, const QString& parentId,
                             const QString& userId)
{
    if (!isLoggedIn || !storage.loginUser || userId == storage.loginUser->id
        || !hasVisibleTypingView(channelId, parentId)) {
        return;
    }

    const qint64 now = _typingClock.elapsed();
    const int lifetime = std::max(5000, webSocketConnector.typingIntervalMs() + 1800);
    const bool first = _typingActivity.observe(
        channelId, parentId, userId, now, lifetime);
    scheduleTypingExpiration();
    if (first) {
        emit typingChanged(channelId, parentId);
    }
}

void Backend::noteUserPosted(const QString& channelId, const QString& parentId,
                             const QString& userId)
{
    if (_typingActivity.remove(channelId, parentId, userId)) {
        scheduleTypingExpiration();
        emit typingChanged(channelId, parentId);
    }
}

void Backend::publishUserTyping(const QString& channelId, const QString& parentId,
                                int channelMemberCount)
{
    if (!isLoggedIn || !storage.loginUser || channelId.isEmpty()
        || !hasVisibleTypingView(channelId, parentId)
        || !webSocketConnector.typingEnabled()
        || (channelMemberCount >= 0
            && channelMemberCount >= webSocketConnector.typingMaximumMembers())) {
        return;
    }
    const QString key = TypingActivityState::contextKey(channelId, parentId);
    const qint64 now = _typingClock.elapsed();
    const int interval = webSocketConnector.typingIntervalMs();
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

Backend::Backend(QObject* parent, std::shared_ptr<Storage> accountStorage, QString expectedIdentity,
                 PostRepository* repository, FollowingModel* following, ConversationsManager* conversations,
                 PendingPostService* outbox, DraftService* drafts,
                 std::shared_ptr<EmojiRegistry> emojiRegistry, AppNavigationService* navigation,
                 AttachmentService* attachments)
:QObject (parent)
,_storage(accountStorage ? accountStorage : std::make_shared<Storage>(&_networkSession))
,_expectedIdentity(std::move(expectedIdentity))
,storage(*_storage)
,_posts(repository)
,_following(following)
,_conversations(conversations)
,_outbox(outbox)
,_drafts(drafts)
,_emojiRegistry(emojiRegistry ? emojiRegistry : std::make_shared<EmojiRegistry>())
,_navigation(navigation)
,_attachments(attachments)
,serverDialogsMap (*this)
,httpConnector(&_networkSession, &storage.localPostDeleteTracker)
,webSocketEventHandler (*this)
,webSocketConnector (webSocketEventHandler)
,isLoggedIn (false)
,autoLoginEnabledFlag (true)
,avatarsLoaded(0)
{
    _savedLoginRetryTimer.setSingleShot(true);
    connect(&_savedLoginRetryTimer, &QTimer::timeout, this, &Backend::retrySavedLogin);
    _webSocketRetryTimer.setSingleShot(true);
    connect(&_webSocketRetryTimer, &QTimer::timeout, this, [this] {
        if (isLoggedIn && webSocketConnectionState()
                == WebSocketConnector::ConnectionState::WaitingForReconnect)
            retryWebSocketConnectionNow();
    });
    _typingClock.start();
    _typingExpiryTimer.setSingleShot(true);
    connect(&_typingExpiryTimer, &QTimer::timeout, this, [this] {
        for (const QString& context : _typingActivity.expire(_typingClock.elapsed())) {
            emit typingChanged(TypingActivityState::channelFromKey(context),
                               TypingActivityState::parentFromKey(context));
        }
        scheduleTypingExpiration();
    });
    connect(this, &Backend::onWebSocketDisconnect,
            this, &Backend::clearTypingActivity);
    connect(&webSocketConnector, &WebSocketConnector::onConnect, this,
            [this](bool isReconnect, bool needsHttpResync) {
        if (!isLoggedIn)
            return;
        stopWebSocketRetry();
        emit realtimeStreamConfirmed(isReconnect, !needsHttpResync);
        if (!isLoggedIn)
            return;
        if (isReconnect) {
            if (needsHttpResync) {
                // Until authoritative in-place reconciliation is implemented,
                // this session cannot prove a consistent event stream.
                emit realtimeRecoveryFailed();
                // Standalone clients might not have a retirement consumer.
                // Never leave an unverified session running in that case.
                if (isLoggedIn)
                    prepareForLogout();
                return;
            }
            reconcileAfterReliableReplay();
            if (!isLoggedIn)
                return;
        }
        CustomEmojiService::instance(*this).resetSession();
        emit onWebSocketConnect();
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
    connect(&webSocketConnector, &WebSocketConnector::connectionStateChanged,
            this, [this](WebSocketConnector::ConnectionState state) {
        if (state != WebSocketConnector::ConnectionState::Connected) {
            clearTypingActivity();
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

    // Standalone sessions retain the original local resolver behavior. An
    // account's shared registry is bound only after identity verification.
    CustomEmojiService::instance(*this).setRegistryActive(!emojiRegistry);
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
    for (QObject* child : ownedChildren) {
        delete child;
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
    CustomEmojiService::instance(*this).setRegistryActive(false);
}

WebSocketConnector::ConnectionState Backend::webSocketConnectionState() const
{
    return webSocketConnector.connectionState();
}

void Backend::scheduleWebSocketRetry()
{
    if (!isLoggedIn || _webSocketRetryTimer.isActive())
        return;
    const int failures = ++_webSocketRetryFailures;
    const int delay = failures == 1 ? 1500 : failures == 2 ? 4000
        : qMin(120000, 15000 * (1 << qBound(0, failures - 3, 3)));
    _webSocketRetryTimer.start(delay);
}

void Backend::stopWebSocketRetry(bool resetFailures)
{
    _webSocketRetryTimer.stop();
    if (resetFailures)
        _webSocketRetryFailures = 0;
}

void Backend::setChannelUpdatesRequested(QObject& consumer, BackendChannel& channel,
                                         bool requested)
{
    if (!requested) {
        if (_realtimeFallback)
            _realtimeFallback->unwatch(&consumer);
        return;
    }
    if (!isLoggedIn || _sessionEndingNotified || &channel.storage != &storage)
        return;
    if (!_realtimeFallback)
        _realtimeFallback = new RealtimeFallbackService(*this);
    _realtimeFallback->watch(consumer, channel);
}

bool Backend::channelUpdatesRequested(const QString& channelId) const
{
    return _realtimeFallback && _realtimeFallback->hasDemand(channelId);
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
        HTTPConnector::restartSessionTransports(&_networkSession);
        retryWebSocketConnectionNow();
    }
}

void Backend::retryWebSocketConnectionNow()
{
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
        qWarning() << "Login identity fetch failed, retryable="
                   << validation.retryable
                   << "networkError=" << reply.error()
                   << "status=" << reply.attribute(QNetworkRequest::HttpStatusCodeAttribute);
        if (callback) callback(QString());
        return;
    }
    QByteArray issuedToken = reply.rawHeader("Token");
    if (_networkSession.token().isEmpty() && issuedToken.isEmpty()) {
        qWarning() << "Login rejected: server returned no session token";
        if (callback) callback(QString());
        return;
    }

    // Never mutate the cached account with another authenticated identity.
    if (!_expectedIdentity.isEmpty()
        && accountIdentityKey(_networkSession.host(),
            doc.object().value(QStringLiteral("id")).toString()) != _expectedIdentity) {
        _lastLoginFailureTransient = false;
        _networkSession.clearToken();
        qWarning("Login identity does not match the configured account");
        if (callback) callback(QString());
        return;
    }
    storage.attachSession(&_networkSession);
    // Only legacy standalone services need a local binding here. Managed
    // services are attached by their composing Account after adoption.
    if (_posts && _posts->parent() == this)
        _posts->setBackend(this);
    if (_navigation && _navigation->parent() == this)
        _navigation->setBackend(this);
    BackendUser* loginUser = storage.addUser(doc.object(), true);
    loginUser->isLoginUser = true;

    if (_networkSession.token().isEmpty()) {
        _networkSession.setToken(QString::fromUtf8(issuedToken));
    }

    _authExpiryNotified = false;
	isLoggedIn = true;
	webSocketConnector.open (_networkSession.host() + "api/v4/", _networkSession.token());
    if (_attachments && _attachments->parent() == this) {
        _attachments->setBackend(this);
    }
    retrieveUserPreferences();

    CustomEmojiService::instance(*this).setRegistryActive(true);
    // Prewarm only the small reaction working set. Built-in names resolve
    // locally; unknown names trigger CustomEmojiService's lazy lookup and disk
    // cache. Do not enumerate/download the server's custom-emoji catalog.
    for (const QString& emojiName :
         ReactionUsageTracker::instance(_networkSession.host()).topNames(10)) {
        (void)_emojiRegistry->resolveByName(emojiName);
    }

	//retrieveAllPublicTeams ();
	if (callback) callback(_networkSession.token());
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
    CustomEmojiService::instance(*this).setRegistryActive(false);
    if (clearStorage) {
        _emojiRegistry->clearCustomEmojis();
    }

    // Permanent protocol connections survive reset. Session consumers use
    // sessionEnding and their own receiver contexts for cancellation.
    _flaggedPostIds.clear();
    _networkSession.clearToken();

	//reinit all network connectors
	timeoutTimer.disconnect ();
    HTTPConnector::resetSessionTransports(&_networkSession);
    if (_attachmentUploads)
        _attachmentUploads->clear();
    if (clearStorage && _attachments && _attachments->parent() == this) {
        _attachments->clearSessionState();
    }
    webSocketConnector.close();
    currentTeamContextId.clear();
    clearTypingActivity();
    _typingViews.clear();
    _typingTrackedViews.clear();
    if (clearStorage) {
        // Account-owned projections are cleared by their owner. Only the
        // legacy services owned by a standalone Backend are local resources.
        if (_outbox && _outbox->parent() == this) _outbox->clear();
        if (_drafts && _drafts->parent() == this) _drafts->clear();
        if (_conversations && _conversations->parent() == this) _conversations->clear();
        if (_following && _following->parent() == this) _following->clear();
        if (_posts && _posts->parent() == this) _posts->clear();
        storage.reset();
    } else
        storage.localPostDeleteTracker.clear();
}

void Backend::prepareForLogout()
{
    if (_networkSession.retired())
        return;
    stopWebSocketRetry();
    CustomEmojiService::instance(*this).setRegistryActive(false);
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

		QString jsonString = doc.toJson(QJsonDocument::Indented);
		//std::cout << "get users reply: " << statusCode.toInt() << std::endl;

		BackendUser *user = storage.addUser (doc.object());
		callback (*user);
	}));
}

void Backend::retrieveUserPreferences ()
{
	NetworkRequest request (_networkSession, "users/" + getLoginUser().id + "/preferences");

	httpConnector.get (request, HttpResponseCallback ([this](const QJsonDocument& doc) {

		LOG_DEBUG ("retrieveUserPreferences reply");

        if (!doc.isArray()) return;
        QSet<QString> known;
        for (const QJsonValue& entry : doc.array()) {
            const QJsonObject pref = entry.toObject();
            if (pref.value(QStringLiteral("category")).toString()
                == QLatin1String("flagged_post")
                && pref.value(QStringLiteral("value")).toString()
                    .compare(QLatin1String("true"), Qt::CaseInsensitive) == 0) {
                const QString id = pref.value(QStringLiteral("name")).toString();
                if (!id.isEmpty()) known.insert(id);
            }
        }
        const QSet<QString> previous = _flaggedPostIds;
        _flaggedPostIds = known;
        for (const QString& id : known) {
            if (!previous.contains(id)) emit onFlaggedPostChanged(id, true);
        }
        for (const QString& id : previous) {
            if (!known.contains(id)) emit onFlaggedPostChanged(id, false);
        }
	}));
}

void Backend::updateUserPreferences (const BackendUserPreferences& preferences)
{
	NetworkRequest request (_networkSession, "users/" + getLoginUser().id + "/preferences");

	QJsonArray jsonArr;
	jsonArr.push_back (QJsonObject {
		{"user_id", getLoginUser().id},
		{"category", preferences.category},
		{"name", preferences.name},
		{"value", preferences.value},
	});

    httpConnector.put(request, jsonArr, HttpResponseCallback(
        [](const QJsonDocument&) {}));
    if (preferences.category == QLatin1String("flagged_post"))
        emit onFlaggedPostChanged(preferences.name,
                                 preferences.value == QLatin1String("true"));
}

void Backend::deleteUserPreferences (const BackendUserPreferences& preferences)
{
    NetworkRequest request(_networkSession, "users/" + getLoginUser().id + "/preferences/delete");

    QJsonArray jsonArr;
    jsonArr.push_back(QJsonObject {
        {"user_id", getLoginUser().id},
        {"category", preferences.category},
        {"name", preferences.name},
        {"value", preferences.value},
    });

    httpConnector.post(request, jsonArr, HttpResponseCallback([](const QJsonDocument&) {}));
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

		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;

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
	const uint32_t usersPerPage = 200;

	const uint32_t totalPages = storage.totalUsersCount / usersPerPage + 1;
    // A request's completion count must never be shared with another Backend
    // (or an overlapping retrieval on the same Backend).
    const auto obtainedPages = QSharedPointer<uint32_t>::create(0u);

	for (uint32_t page = 0; page < totalPages; ++page) {
		NetworkRequest request (_networkSession, "users?per_page=" + QString::number(usersPerPage) + "&active=true&page=" + QString::number(page));

		httpConnector.get (request, HttpResponseCallback ([this, page, totalPages, usersPerPage, obtainedPages] (const QJsonDocument& doc) {

			LOG_DEBUG ("retrieveAllUsers reply");

#if 0
			QString jsonString = doc.toJson(QJsonDocument::Indented);
			std::cout << jsonString.toStdString() << std::endl;
#endif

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
		#if 0
			for (auto& user: users) {
				std::cout << user.id.toStdString() << " "
						<< user.first_name.toStdString() <<	" "
						<< user.last_name.toStdString() <<	" "
						<< user.username.toStdString() <<	" "
						<< std::endl;
			}
		#endif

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

void Backend::retrieveFile(const QString& fileID,
                           std::function<void(const QByteArray&)> callback)
{
    // AttachmentService already shares this Backend's isolated HTTP transport,
    // account-partitioned disk cache and coalesced requests for the same file.
    // A second cache keyed only by file ID could return another server's bytes.
    AttachmentService::instance(*this).retrieveFile(fileID, std::move(callback));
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

    httpConnector.get (request, HttpResponseCallback ([this] (const QJsonDocument& doc) {
    	LOG_DEBUG ("retrieveAllPublicTeams reply");
#if 1
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif
    }));
}

void Backend::retrieveTeam (QString teamID)
{
	NetworkRequest request (_networkSession, "teams/" + teamID);

	LOG_DEBUG ("retrieveTeam '" << teamID << "'");

    httpConnector.get (request, HttpResponseCallback ([this] (const QJsonDocument& doc) {

#if 1
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << "get team reply: " <<  jsonString.toStdString() << std::endl;
#endif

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
    std::function<void(QJsonArray)> callback)
{
    NetworkRequest request(_networkSession, publicChannelsPagePath(teamID, page, perPage));
    httpConnector.get(request, HttpResponseCallback(
        [callback = std::move(callback)](QVariant, const QJsonDocument& doc) mutable {
            if (callback) {
                callback(doc.array());
            }
        }));
}

void Backend::searchTeamPublicChannels(
    QString teamID,
    QString term,
    std::function<void(QJsonArray)> callback)
{
    NetworkRequest request(_networkSession, QStringLiteral("teams/") + teamID
                           + QStringLiteral("/channels/search"));
    const QJsonObject payload {{QStringLiteral("term"), std::move(term)}};
    httpConnector.post(request, QByteArrayCreator(payload),
                       HttpResponseCallback(
        [callback = std::move(callback)](const QJsonDocument& doc) mutable {
            if (callback) {
                callback(doc.array());
            }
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
                if (channelId.isEmpty() || storage.getChannelById(channelId))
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

            for (const QJsonValue& value : doc.array()) {
                const QJsonObject data = value.toObject();
                auto* existing = storage.getChannelById(data.value(QStringLiteral("id")).toString());
                if (existing && existing->type == BackendChannel::groupChannel
                    && BackendChannel::getChannelType(data) == BackendChannel::privateChannel) {
                    applyConvertedGroupChannel(data);
                }
            }
            storage.reconcileOwnChannels(doc.array());

            emit onAllTeamChannelsPopulated();
        }));
}

void Backend::retrieveTeamMembers (BackendTeam& team, int page)
{
	static constexpr int itemsPerPage = 60;
	NetworkRequest request (_networkSession, "teams/" + team.id + "/members?page=" + QString::number(page) + "&per_page=" + QString::number (itemsPerPage));

	//LOG_DEBUG ("retrieveTeamMembers " << team.display_name << " page " << page);

	httpConnector.get(request, HttpResponseCallback ([this, &team, page] (const QJsonDocument& doc) {

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << "retrieveTeamMembers reply: " <<  jsonString.toStdString() << std::endl;
#endif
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
		LOG_DEBUG ("retrieveTeamMember for team '" << team.name << "', user '" << user.getDisplayName() << "': skipped because of existing request");
		return;
	}

	LOG_DEBUG ("retrieveTeamMember for team '" << team.name << "', user '" << user.getDisplayName() << "'");

	requestTracker.addEntry (trackedEntry);

	httpConnector.get (request, HttpResponseCallback ([this, &team, &user, trackedEntry](const QJsonDocument& doc) {

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << "retrieveTeamMember reply: " <<  jsonString.toStdString() << std::endl;
#endif
		team.addMember (storage, doc.object());
		requestTracker.eraseEntry (trackedEntry);
		emit (team.onUserAdded (user));
	}));
}

void Backend::retrieveChannel (BackendTeam& team,
                               QString channelID,
                               std::function<void(BackendChannel&)> callback)
{
    NetworkRequest request(_networkSession, "channels/" + channelID);
    LOG_DEBUG("retrieveChannel '" << channelID << "' of team '" << team.name << "'");

    QPointer<BackendTeam> teamGuard(&team);
    httpConnector.get(request, HttpResponseCallback(
        [this, teamGuard, channelID, callback = std::move(callback)]
        (const QJsonDocument& doc, const QNetworkReply& reply) mutable {
        if (!teamGuard) {
            return;
        }

        const int httpStatus =
            reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply.error() != QNetworkReply::NoError
            || httpStatus < 200 || httpStatus >= 300 || !doc.isObject()) {
            qWarning() << "retrieveChannel failed:" << channelID
                       << "HTTP" << httpStatus << "network error" << reply.error();
            return;
        }

        const QJsonObject channelData = doc.object();
        const auto channelType = BackendChannel::getChannelType(channelData);
        if (channelData.value("id").toString() != channelID
            || (channelType != BackendChannel::publicChannel
                && channelType != BackendChannel::privateChannel)) {
            qWarning() << "retrieveChannel: invalid channel data for" << channelID;
            return;
        }

        if (channelData.value(QStringLiteral("team_id")).toString() != teamGuard->id)
            return;
        BackendChannel* channel = storage.getChannelById(channelID);
        if (channel && channel->type == BackendChannel::groupChannel
            && channelType == BackendChannel::privateChannel) {
            channel = applyConvertedGroupChannel(channelData);
            if (channel && callback)
                callback(*channel);
            return;
        }
        if (!channel)
            channel = storage.addTeamChannel(*teamGuard, channelData);
        if (!channel) {
            return;
        }

        LOG_DEBUG("\tChannel available: " << channel->id << " " << channel->display_name);
        emit teamGuard->onNewChannel(*channel);
        if (callback) {
            callback(*channel);
        }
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

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif

		QJsonObject root = doc.object();
		channel.addPosts (root.value("order").toArray(), root.value("posts").toObject());
		retrieveChannelPinnedPosts (channel);
    }));
}

void Backend::retrieveChannelPinnedPosts (BackendChannel& channel)
{
    NetworkRequest request (_networkSession, "channels/" + channel.id + "/pinned");
    //LOG_DEBUG ("retrieveChannelPinnedPosts request for " << channel.display_name << " (" << channel.id << ")");

    httpConnector.get (request, HttpResponseCallback ([this, &channel](const QJsonDocument& doc) {

		//LOG_DEBUG ("retrieveChannelPinnedPosts reply for " << channel.display_name << " (" << channel.id << ")");
		//QString jsonString = doc.toJson(QJsonDocument::Indented);
		//std::cout << jsonString.toStdString() << std::endl;

		QJsonObject root = doc.object();
		channel.addPinnedPosts (root.value("order").toArray(), root.value("posts").toObject());
    }));
}

void Backend::retrieveChannelOlderPosts (BackendChannel& channel, int perPage)
{
	if (channel.posts.empty()) {
		LOG_DEBUG ("retrieveChannelOlderPosts skipped for empty channel " << channel.display_name << " (" << channel.id << ")");
		return;
	}

    NetworkRequest request (_networkSession, "channels/" + channel.id + "/posts?page=" + QString::number(0) + "&per_page=" + QString::number(perPage) + "&before=" + channel.posts.front().id);

    httpConnector.get (request, HttpResponseCallback ([this, &channel](const QJsonDocument& doc) {

		LOG_DEBUG ("retrieveChannelOlderPosts reply for " << channel.display_name << " (" << channel.id << ") - since " << channel.posts.front().id);

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif

		QJsonObject root = doc.object();
		channel.prependPosts (root.value("order").toArray(), root.value("posts").toObject());
    }));
}

void Backend::retrieveChannelUnreadPost(
    BackendChannel& channel, std::function<void(const QString&)> responseHandler,
    bool rootsOnly)
{
    NetworkRequest request(_networkSession, "users/me/channels/" + channel.id
                           + "/posts/unread?limit_before=0&limit_after=1");

    httpConnector.get(request, HttpResponseCallback(
        [this, &channel, responseHandler = std::move(responseHandler), rootsOnly](
            const QJsonDocument& doc) {

		//LOG_DEBUG ("retrieveChannelUnreadPost reply for " << channel.display_name << " (" << channel.id << ")");

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif

        const QString firstUnreadPost =
            selectChannelUnreadPostId(doc.object(), rootsOnly);

		responseHandler (firstUnreadPost);
		if (!firstUnreadPost.isEmpty()) {
			emit onUnreadPostsAtStartup (channel);
		}
    }));
}

void Backend::retrieveChannelMember (BackendChannel& channel, const BackendUser& user)
{
	NetworkRequest request (_networkSession, "channels/" + channel.id + "/members/" + user.id);
	RequestTrackerEntry trackedEntry (RequestTrackerID::channelMember, &channel, &user);

	if (requestTracker.hasEntry (trackedEntry)) {
		LOG_DEBUG ("retrieveChannelMember for channel '" << channel.name << "', user '" << user.getDisplayName() << "': skipped because of existing request");
		return;
	}

	LOG_DEBUG ("retrieveChannelMember for channel '" << channel.name << "', user '" << user.getDisplayName() << "'");

	requestTracker.addEntry (trackedEntry);

	httpConnector.get (request, HttpResponseCallback ([this, &channel, &user, trackedEntry](const QJsonDocument& doc) {

#if 0
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << "retrieveChannelMember reply: " <<  jsonString.toStdString() << std::endl;
#endif
		channel.addMember (storage, doc.object());
		requestTracker.eraseEntry (trackedEntry);
		emit (channel.onUserAdded (user));
	}));
}

void Backend::retrievePollMetadata (BackendPoll& poll)
{
	NetworkRequest request (_networkSession, NetworkRequest::matterpoll, "polls/" + poll.id + "/metadata");

	LOG_DEBUG ("retrievePollMetadata request");

	QPointer<BackendPoll> pollGuard(&poll);
	httpConnector.get (request, HttpResponseCallback ([pollGuard](const QJsonDocument& doc) {
		if (!pollGuard) {
			return;
		}

		LOG_DEBUG ("retrievePollMetadata reply");
		pollGuard->fillMetadata (doc.object());
	}));
}

void Backend::markChannelAsViewed (BackendChannel& channel)
{
	QJsonObject  json;

	json.insert ("channel_id", channel.id);

	//maybe add prev_channel_id, the Mattermost API supports it
	//json.insert ("prev_channel_id", channel.id);

	NetworkRequest request (_networkSession, "channels/members/me/view");

	httpConnector.post (request, json, HttpResponseCallback ([this](QVariant, QByteArray) {

		//no callbacks are required. the server will send a WebSocket packet 'channel_viewed'

#if 0
		QJsonDocument doc = QJsonDocument::fromJson(data);
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif

	}));
}

void Backend::editChannelProperties (BackendChannel& channel, const BackendChannelProperties& newProperties)
{
	QJsonObject  json {
		{"id", channel.id},
		{"name", channel.name},
		{"display_name", newProperties.displayName},
		{"purpose", newProperties.purpose},
		{"header", newProperties.header},
	};

	QString jsonString = QJsonDocument(json).toJson(QJsonDocument::Indented);
	std::cout << jsonString.toStdString() << std::endl;

	QByteArray data (QJsonDocument (json).toJson(QJsonDocument::Compact));

	NetworkRequest request (_networkSession, "channels/" + channel.id);
	request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

	httpConnector.put (request, data, HttpResponseCallback ([this](QVariant, QByteArray) {
#if 0
	QJsonDocument doc = QJsonDocument::fromJson(data);
	QString jsonString = doc.toJson(QJsonDocument::Indented);
	std::cout << "editChannelProperties" << jsonString.toStdString() << std::endl;
#endif

	}));
}

void Backend::addPost (BackendChannel& channel, const QString& message, const QList<QString>& attachments, const QString& rootID)
{
	QJsonArray files;

	for (auto& id: attachments) {
		files.push_back (id);
	}

	QJsonObject  json;

	json.insert ("channel_id", channel.id);
	json.insert ("message", message);

	if (!files.isEmpty()) {
		json.insert ("file_ids", files);
	}

	if (!rootID.isEmpty()) {
		json.insert ("root_id", rootID);
	}


	NetworkRequest request (_networkSession, "posts");

	httpConnector.post (request, json, HttpResponseCallback ([this](QVariant, QByteArray) {
#if 0
		QJsonDocument doc = QJsonDocument::fromJson(data);
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif
	}));
}

void Backend::editPost (const QString& postID, const QString& message, const QList<QString>& attachments)
{
	QJsonArray files;

	for (auto& id: attachments) {
		files.push_back (id);
	}

	QJsonObject  json;

	json.insert ("message", message);

	if (!files.isEmpty()) {
		json.insert ("file_ids", files);
	}

	QString jsonString = QJsonDocument(json).toJson(QJsonDocument::Indented);
	std::cout << jsonString.toStdString() << std::endl;

    QByteArray data (QJsonDocument (json).toJson(QJsonDocument::Compact));

	NetworkRequest request (_networkSession, "posts/" + postID + "/patch");
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

	httpConnector.put (request, data, HttpResponseCallback ([this](const QJsonDocument& doc) {

#if 1
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif

	}));
}

void Backend::deletePost (const QString postID)
{
	NetworkRequest request (_networkSession, "posts/" + postID);

	httpConnector.del (request);
}

void Backend::pinPost(const QString& postID, const QString& channelID)
{
	NetworkRequest request(_networkSession, 
	    QStringLiteral("posts/") + postID + QStringLiteral("/pin"));
	httpConnector.post(
	    request, QByteArray(),
	    HttpResponseCallback([this, postID, channelID](const QJsonDocument&) {
		    BackendChannel* channel = storage.getChannelById(channelID);
		    if (!channel) {
			    return;
		    }
		    channel->setPostPinned(postID, true);
		    retrieveChannelPinnedPosts(*channel);
	    }));
}

void Backend::unpinPost(const QString& postID, const QString& channelID)
{
	NetworkRequest request(_networkSession, 
	    QStringLiteral("posts/") + postID + QStringLiteral("/unpin"));
	httpConnector.post(
	    request, QByteArray(),
	    HttpResponseCallback([this, postID, channelID](const QJsonDocument&) {
		    BackendChannel* channel = storage.getChannelById(channelID);
		    if (!channel) {
			    return;
		    }
		    channel->setPostPinned(postID, false);
		    retrieveChannelPinnedPosts(*channel);
	    }));
}

void Backend::addPoll (BackendChannel& channel, const BackendNewPollData& pollData)
{
	NetworkRequest request (_networkSession, "actions/dialogs/submit");

	QJsonObject json {
		{"callback_id", ""},
		{"channel_id", channel.id},
		{"state", ""},
		{"url", "/plugins/com.github.matterpoll.matterpoll/api/v1/polls/create"},
		{"team_id", channel.team->id}
	};

	auto submission = QJsonObject {
		{"question", pollData.question}
	};

	for (int i = 0; i < pollData.options.size(); ++i) {
		submission.insert ("option" + QString::number(i + 1), pollData.options[i]);
	}

	if (pollData.isAnonymous) {
		submission.insert ("setting-anonymous", true);
	}

	if (pollData.showProgress) {
		submission.insert ("setting-progress", true);
	}

	if (pollData.allowAddOptions) {
		submission.insert ("setting-public-add-option", true);
	}

	json.insert ("submission", submission);

	httpConnector.post (request, json, HttpResponseCallback ([this](QVariant, QByteArray) {
#if 0
		QJsonDocument doc = QJsonDocument::fromJson(data);
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif
	}));
	return;
}

void Backend::addPostReaction(const QString& postID, const QString& emojiName)
{
	QJsonObject json {
		{"user_id", getLoginUser().id},
		{"post_id", postID},
		{"emoji_name", emojiName},
		{"create_at", 0},
	};

	NetworkRequest request(_networkSession, "reactions");
	httpConnector.post(request, json, HttpResponseCallback([](QVariant, QByteArray) {
		// The authoritative model update arrives as reaction_added.
	}));
}

void Backend::removePostReaction(const QString& postID, const QString& emojiName)
{
    const QByteArray encodedEmoji = QUrl::toPercentEncoding(emojiName);
    NetworkRequest request(_networkSession, 
        QStringLiteral("users/") + getLoginUser().id
        + QStringLiteral("/posts/") + postID
        + QStringLiteral("/reactions/")
        + QString::fromLatin1(encodedEmoji));
    httpConnector.del(request);
}

void Backend::sendPostAction (const BackendPost& post, const QString& action)
{
    // Capture the action's semantic destination before HTTP/WS completion.
    const QString channelId = post.channel_id;
    const auto* channel = storage.getChannelById(channelId);
    const QString teamId = channel && channel->team
        ? channel->team->id : getCurrentTeamContextId();
    NetworkRequest request (_networkSession, "posts/" + post.id + "/actions/" + action);

    httpConnector.post (request, QByteArray(), HttpResponseCallback ([this, channelId, teamId](const QJsonDocument& doc) {

#if 1
		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << "sendPostAction reply: " << jsonString.toStdString() << std::endl;

		const QJsonObject& obj = doc.object();
		if (obj.value("status").toString() == "OK") {
			serverDialogsMap.addEvent(obj.value("trigger_id").toString(), channelId, teamId);
		}
#endif

	}));
}

void Backend::uploadFile(
    BackendChannel& channel,
    const QString& filePath,
    std::function<void(QString, QString)> responseHandler,
    HTTPConnector::UploadProgressHandler progressHandler)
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
    auto* file = new QFile(filePath, multipart.data());
    if (!file->open(QIODevice::ReadOnly)) {
        const QString error = file->errorString();
        qWarning() << "Cannot open attachment" << filePath << ':' << error;
        if (responseHandler) {
            responseHandler(QString(), error);
        }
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
    filePart.setBodyDevice(file);
    multipart->append(filePart);

    NetworkRequest request(_networkSession, QStringLiteral("files"));
    request.setRawHeader("Accept", "application/json");

    const QString connectionId = webSocketConnector.connectionId();
    if (!connectionId.isEmpty()) {
        request.setRawHeader("Connection-Id", connectionId.toUtf8());
    }

    qCInfo(lcUploadTrace).nospace()
        << "UPLOAD_PREPARE clientId=" << clientId
        << " channel=" << channel.id
        << " file=" << fileInfo.fileName()
        << " bytes=" << fileInfo.size()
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
                    << " networkError=" << status.toInt()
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
                    QString error = reply.errorString();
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
                        << " networkError=" << status.toInt();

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
                            std::function<void(BackendChannel&)> callback)
{
    QJsonObject payload {
        {QStringLiteral("team_id"), team.id},
        {QStringLiteral("name"), name},
        {QStringLiteral("display_name"), displayName},
        {QStringLiteral("purpose"), purpose},
        {QStringLiteral("type"), privateChannel ? QStringLiteral("P")
                                                : QStringLiteral("O")},
    };

    QPointer<BackendTeam> teamGuard(&team);
    NetworkRequest request(_networkSession, QStringLiteral("channels"));
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, teamGuard, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc) mutable {
            if (status.toInt() != QNetworkReply::NoError || !teamGuard
                || !doc.isObject()) {
                return;
            }

            BackendChannel* channel = storage.addTeamChannel(*teamGuard, doc.object());
            if (!channel) {
                return;
            }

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
    if (user.id.isEmpty() || getLoginUser().id.isEmpty()) {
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
        if (status.toInt() != QNetworkReply::NoError || httpStatus < 200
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
    std::function<void(BackendChannel&)> callback)
{
    QStringList userIds = requestedUserIds;
    userIds.removeAll(QString());
    userIds.removeDuplicates();
    userIds.removeAll(getLoginUser().id);

    QJsonArray payload;
    for (const QString& userId : std::as_const(userIds)) {
        payload.append(userId);
    }
    if (payload.isEmpty()) {
        return;
    }

    NetworkRequest request(_networkSession, QStringLiteral("channels/group"));
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc) mutable {
            if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
                return;
            }

            const QString channelId =
                doc.object().value(QStringLiteral("id")).toString();
            const bool alreadyKnown = !channelId.isEmpty()
                && storage.getChannelById(channelId);

            BackendChannel* channel = storage.addGroupChannel(doc.object());
            if (!channel) {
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
    emit groupChannelConverted();
    if (channel && channel->team)
        emit channel->team->onNewChannel(*channel);
    return channel.data();
}

void Backend::convertGroupMessageToChannel(const QString& channelId, const QString& teamId,
    const QString& name, const QString& displayName, StatusUpdateResult callback)
{
    QPointer<BackendChannel> channel(storage.getChannelById(channelId));
    if (!channel || channel->type != BackendChannel::groupChannel
        || !storage.getTeamById(teamId) || name.isEmpty() || displayName.isEmpty()) {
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
            emit groupChannelConverted();
        if (callback) callback(true, {});
    }));
}

void Backend::addUserToChannel (const BackendChannel& channel,
                                const QString& userID,
                                std::function<void()> callback)
{
	QJsonObject json {
		{"user_id", userID}
	};

	NetworkRequest request (_networkSession, "channels/" + channel.id + "/members");

	httpConnector.post(request, json, HttpResponseCallback(
        [callback = std::move(callback)](QVariant status, QByteArray) mutable {
            if (status.toInt() == QNetworkReply::NoError && callback) {
                callback();
            }
        }));
}

void Backend::removeUserFromChannel (const BackendChannel& channel, const QString& userID)
{
	NetworkRequest request (_networkSession, "channels/" + channel.id + "/members/" + userID);
	httpConnector.del (request);

	//there is no need of response callback, because a webSocket event 'user_removed' will come
}

void Backend::joinChannel (const BackendChannel& channel,
                           std::function<void()> callback)
{
	return addUserToChannel(channel, getLoginUser().id, std::move(callback));
}

void Backend::leaveChannel (const BackendChannel& channel)
{
	return removeUserFromChannel (channel, getLoginUser().id);
}

void Backend::addUserToTeam (const BackendTeam& team, const QString& userID)
{
	QJsonObject json {
		{"user_id", userID},
		{"team_id", team.id}
	};

	NetworkRequest request (_networkSession, "teams/" + team.id + "/members");

	httpConnector.post (request, json, HttpResponseCallback ([this](QVariant, QByteArray) {
#if 0
		QJsonDocument doc = QJsonDocument::fromJson(data);

		QString jsonString = doc.toJson(QJsonDocument::Indented);
		std::cout << jsonString.toStdString() << std::endl;
#endif

	}));
}

void Backend::removeUserFromTeam (const BackendTeam& team, const QString& userID)
{
	NetworkRequest request (_networkSession, "teams/" + team.id + "/members/" + userID);

	httpConnector.del (request);
}


void Backend::sendSubmitDialog (const QJsonDocument& json)
{
	// The dialog submission may contain private data; do not log the payload.
	NetworkRequest request (_networkSession, "actions/dialogs/submit");
	httpConnector.post (request, json, HttpResponseCallback ([] (QVariant, QByteArray) {
#if 0
		QJsonDocument doc2 = QJsonDocument::fromJson(data);
		QString jsonString = doc2.toJson(QJsonDocument::Indented);
		qDebug() << "SendSubmitDialog reply: " << jsonString.toStdString().c_str();
#endif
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

AppNavigationService& Backend::appNavigation()
{
    if (!_navigation) {
        _navigation = new AppNavigationService(storage, postRepository(), this);
        _navigation->setBackend(this);
    }
    return *_navigation;
}

AppNavigationService* Backend::existingAppNavigation() const
{
    return _navigation.data();
}

DraftService& Backend::drafts()
{
    if (!_drafts)
        _drafts = new DraftService(storage, this);
    if (_drafts->parent() == this && !_sessionEndingNotified)
        _drafts->setBackend(this);
    return *_drafts;
}

PendingPostService& Backend::pendingPosts()
{
    if (!_outbox)
        _outbox = new PendingPostService(storage, this);
    if (_outbox->parent() == this && !_sessionEndingNotified)
        _outbox->setBackend(this);
    return *_outbox;
}

ConversationsManager* Backend::existingConversations() const
{
    return _conversations.data();
}

ConversationsManager& Backend::conversations()
{
    if (!_conversations)
        _conversations = new ConversationsManager(storage, this);
    if (_conversations->parent() == this && !_sessionEndingNotified)
        _conversations->setBackend(this);
    return *_conversations;
}

FollowingModel& Backend::followingModel()
{
    if (!_following)
        _following = new FollowingModel(storage, this);
    if (_following->parent() == this && !_sessionEndingNotified)
        _following->setBackend(this);
    return *_following;
}

AttachmentService& Backend::attachments()
{
    if (!_attachments) {
        _attachments = new AttachmentService(this);
        _attachments->setBackend(this);
    }
    return *_attachments;
}

PostRepository& Backend::postRepository()
{
    if (!_posts) {
        _posts = new PostRepository(storage, this);
        _posts->setBackend(this);
    }
    return *_posts;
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
