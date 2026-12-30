/**
 * @file WebSocketConnector.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Dec 28, 2021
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
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "WebSocketConnector.h"
#include "CallsMessagePack.h"

#include <algorithm>
#include <utility>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QtWebSockets/QWebSocket>

#include "backend/WebSocketEventHandler.h"
#include "backend/PresenceWebSocketPayload.h"
#include "log.h"

namespace Mattermost {

namespace {

constexpr int HeartbeatIntervalMs = 30000;
constexpr int ConnectionAttemptTimeoutMs = 15000;
constexpr char BrowserUserAgent[] =
    "Mozilla/5.0 (X11; Linux x86_64; rv:149.0) Gecko/20100101 Firefox/149.0";

void setWebSocketScheme(QUrl& url)
{
    if (url.scheme() == QLatin1String("https")) {
        url.setScheme(QStringLiteral("wss"));
    } else if (url.scheme() == QLatin1String("http")) {
        url.setScheme(QStringLiteral("ws"));
    }
}

QUrl websocketEndpoint(const QUrl& apiBaseUrl, const QJsonObject& config)
{
    QUrl base;
    const QString configuredUrl = config.value(QStringLiteral("WebsocketURL")).toString();
    if (!configuredUrl.isEmpty()) {
        base = QUrl(configuredUrl);
        setWebSocketScheme(base);
    }

    if (!base.isValid() || base.host().isEmpty()) {
        base = apiBaseUrl;

        QString path = base.path();
        const QString apiSuffix = QStringLiteral("api/v4/");
        if (path.endsWith(apiSuffix)) {
            path.chop(apiSuffix.size());
        }
        base.setPath(path);
        setWebSocketScheme(base);

        if (base.port() < 0) {
            const QString portKey = base.scheme() == QLatin1String("wss")
                ? QStringLiteral("WebsocketSecurePort")
                : QStringLiteral("WebsocketPort");
            bool ok = false;
            const int configuredPort = config.value(portKey).toString().toInt(&ok);
            if (ok && configuredPort > 0 && configuredPort <= 65535) {
                base.setPort(configuredPort);
            }
        }
    }

    QString path = base.path();
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    path += QStringLiteral("/api/v4/websocket");
    base.setPath(path);
    base.setQuery(QString());
    base.setFragment(QString());
    return base;
}

QByteArray siteOrigin(const QUrl& apiBaseUrl)
{
    QUrl origin(apiBaseUrl);
    if (origin.scheme() == QLatin1String("wss")) {
        origin.setScheme(QStringLiteral("https"));
    } else if (origin.scheme() == QLatin1String("ws")) {
        origin.setScheme(QStringLiteral("http"));
    }
    origin.setPath(QString());
    origin.setQuery(QString());
    origin.setFragment(QString());
    return origin.toEncoded();
}

template<typename T>
void handler (WebSocketConnector& conn, const QJsonObject& data, const QJsonObject& broadcast)
{
	conn.eventHandler.handleEvent (T (data, broadcast));
}

const QMap<QString, void(*)(WebSocketConnector&, const QJsonObject&, const QJsonObject&)> eventHandlers {
	{"channel_viewed",		handler<ChannelViewedEvent>},
    {"multiple_channels_viewed", handler<MultipleChannelsViewedEvent>},
    {"post_unread", [] (WebSocketConnector& conn,
                           const QJsonObject& data,
                           const QJsonObject& broadcast) {
        conn.eventHandler.handlePostUnreadEvent(data, broadcast);
    }},
    {"thread_updated", handler<ThreadUpdatedEvent>},
    {"thread_follow_changed", handler<ThreadFollowChangedEvent>},
    {"thread_read_changed", handler<ThreadReadChangedEvent>},
	{"posted", 				handler<PostEvent>},
	{"post_edited", 		handler<PostEditedEvent>},
	{"post_deleted",		handler<PostDeletedEvent>},
	{"reaction_added",		handler<PostReactionAddedEvent>},
	{"reaction_removed",	handler<PostReactionRemovedEvent>},
	{"typing",				handler<TypingEvent>},
	{"status_change", 		handler<StatusChangeEvent>},
	{"direct_added", 		handler<NewDirectChannelEvent>},
	{"new_user",			handler<NewUserEvent>},
	{"user_updated",		handler<UserUpdatedEvent>},
	{"user_added",			handler<UserAddedToChannelEvent>},
	{"added_to_team",		handler<UserAddedToTeamEvent>},
	{"leave_team",			handler<UserLeaveTeamEvent>},
	{"user_removed",		handler<UserRemovedFromChannelEvent>},
	{"channel_created",		handler<ChannelCreatedEvent>},
	{"channel_updated",		handler<ChannelUpdatedEvent>},
	{"open_dialog",			handler<OpenDialogEvent>},
	{"ephemeral_message", [] (WebSocketConnector& conn, const QJsonObject& data, const QJsonObject&) {
		conn.eventHandler.handleEphemeralMessage(data);
	}},
    {"preference_changed",  handler<PreferenceChangedEvent>},
    {"preferences_changed", handler<PreferencesChangedEvent>},
    {"preferences_deleted", handler<PreferencesDeletedEvent>},
    {"scheduled_post_created", [] (WebSocketConnector& conn, const QJsonObject&, const QJsonObject&) {
        conn.eventHandler.handleScheduledPostEvent();
    }},
    {"scheduled_post_updated", [] (WebSocketConnector& conn, const QJsonObject&, const QJsonObject&) {
        conn.eventHandler.handleScheduledPostEvent();
    }},
    {"scheduled_post_deleted", [] (WebSocketConnector& conn, const QJsonObject&, const QJsonObject&) {
        conn.eventHandler.handleScheduledPostEvent();
    }},
    {"draft_created", [] (WebSocketConnector& conn,
                           const QJsonObject& data,
                           const QJsonObject&) {
        conn.eventHandler.handleDraftEvent(data, false);
    }},
    {"draft_updated", [] (WebSocketConnector& conn,
                           const QJsonObject& data,
                           const QJsonObject&) {
        conn.eventHandler.handleDraftEvent(data, false);
    }},
    {"draft_deleted", [] (WebSocketConnector& conn,
                           const QJsonObject& data,
                           const QJsonObject&) {
        conn.eventHandler.handleDraftEvent(data, true);
    }},
};

bool printEvent (const QString& name)
{
	if (	name == "channel_viewed" 	||
            name == "multiple_channels_viewed" ||
            name == "post_unread" ||
            name == "thread_updated" ||
            name == "thread_follow_changed" ||
            name == "thread_read_changed" ||
			name == "channel_updated" 	||
			name == "reaction_added" 	||
			name == "status_change" 	||
			name == "posted" 			||
			name == "reaction_removed"	||
            name == "typing"           ||
			name == "user_removed"		||
			name == "user_updated"		||
			name == "leave_team"      ||
			name == "ephemeral_message" ||
            name == "preference_changed" ||
            name == "preferences_changed" ||
            name == "preferences_deleted" ||
            name == "draft_created" ||
            name == "draft_updated" ||
            name == "draft_deleted" || name.startsWith(QLatin1String("scheduled_post_"))
	) {
		return false;
	}

	return true;
}

} // namespace

struct WebSocketConnector::Private {
    std::function<qint64()> wallClockMs;
    qint64 lastPingMs = -1;
	QWebSocket webSocket;
	QNetworkAccessManager configNetworkManager;
	QString token;
	QUrl apiBaseUrl;
	QUrl endpointUrl;
	QTimer heartbeatTimer;
	QTimer heartbeatReplyTimer;
	QTimer connectionAttemptTimer;
	QString connectionId;
    QString serverVersion;
	quint64 configGeneration = 0;
	int responseSequence = 1;
	int serverSequence = 0;
	int pendingPingSequence = 0;
	int pendingAuthenticationSequence = 0;
	bool waitingForPong = false;
	bool hasReconnect = false;
	bool resumeFailed = false;
	bool helloReceived = false;
    bool authenticated = false;
    bool replayEventReceived = false;
	bool connectNotified = false;
	bool immediateReconnectPending = false;
	bool suppressReconnect = false;
    ConnectionState connectionState = ConnectionState::Disconnected;
    bool typingMessagesEnabled = true;
    int typingInterval = 5000;
    int typingMaxMembers = 1000;
};

WebSocketConnector::WebSocketConnector(WebSocketEventHandler& eventHandler,
                                       std::function<qint64()> wallClockMs)
:eventHandler (eventHandler)
,d (std::make_unique<Private>())
{
    d->wallClockMs = wallClockMs ? std::move(wallClockMs) : &QDateTime::currentMSecsSinceEpoch;
	auto errorHandler = [this] (QAbstractSocket::SocketError error) {
		LOG_DEBUG ("WebSocket error " << error << " " << d->webSocket.errorString());
		if (!d->suppressReconnect && !d->token.isEmpty()
            && d->webSocket.state() == QAbstractSocket::UnconnectedState) {
            d->hasReconnect = true;
            setConnectionState(ConnectionState::WaitingForReconnect);
        }
	};
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
	connect (&d->webSocket, &QWebSocket::errorOccurred, this, errorHandler);
#else
	connect (&d->webSocket, qOverload<QAbstractSocket::SocketError>(&QWebSocket::error), this, errorHandler);
#endif

	connect (&d->webSocket, &QWebSocket::connected, this, [this] {
		LOG_DEBUG ("WebSocket connected");
		d->responseSequence = 1;
		d->helloReceived = false;
        d->authenticated = false;
        d->replayEventReceived = false;
		d->connectNotified = false;
		d->resumeFailed = false;
		doHandshake ();
		startHeartbeat ();
	});

	connect (&d->webSocket, &QWebSocket::disconnected, this, [this] {
		stopHeartbeat ();
	d->connectionAttemptTimer.stop();
		d->responseSequence = 1;

		const bool reconnectSuppressed = d->suppressReconnect;
		d->suppressReconnect = false;

		LOG_DEBUG ("WebSocket disconnected. Code: " << d->webSocket.closeCode() << " " << d->webSocket.closeReason());
		emit onDisconnect ();
		d->helloReceived = false;
        d->authenticated = false;
        d->replayEventReceived = false;
		d->connectNotified = false;

		if (d->immediateReconnectPending && !reconnectSuppressed && !d->token.isEmpty()) {
			d->immediateReconnectPending = false;
			LOG_DEBUG("WebSocket restarting immediately after forced reconnect");
			openSocket();
			return;
		}
		d->immediateReconnectPending = false;

		if (!reconnectSuppressed && !d->token.isEmpty()) {
            d->hasReconnect = true;
            setConnectionState(ConnectionState::WaitingForReconnect);
        } else {
            setConnectionState(ConnectionState::Disconnected);
        }
	});

	connect (&d->webSocket, &QWebSocket::textMessageReceived,
			 this, &WebSocketConnector::onNewPacket);

	d->heartbeatTimer.setInterval (HeartbeatIntervalMs);
	connect (&d->heartbeatTimer, &QTimer::timeout, this, &WebSocketConnector::sendPing);

	d->heartbeatReplyTimer.setSingleShot(true);
    d->heartbeatReplyTimer.setTimerType(Qt::PreciseTimer);
	connect(&d->heartbeatReplyTimer, &QTimer::timeout, this, [this] {
		if (!d->waitingForPong) {
			return;
		}

		LOG_DEBUG("Mattermost WebSocket ping received no response within "
		          << HeartbeatReplyTimeoutMs << " ms. Reconnecting");
	d->waitingForPong = false;
		d->pendingPingSequence = 0;
		if (d->webSocket.state() == QAbstractSocket::ConnectedState) {
			d->webSocket.abort();
		}
	});

	d->connectionAttemptTimer.setSingleShot(true);
	connect(&d->connectionAttemptTimer, &QTimer::timeout, this, [this] {
		if (d->token.isEmpty() || d->suppressReconnect
		    || d->connectionState == ConnectionState::Connected) {
			return;
		}

		LOG_DEBUG("WebSocket connection attempt timed out after "
		          << ConnectionAttemptTimeoutMs << " ms");
        if (d->hasReconnect && !d->helloReceived
            && !d->replayEventReceived && !d->connectionId.isEmpty()) {
            // An idle resumed stream can have no buffered events and no
            // new hello. Do not retry the same unprovable resume forever:
            // the next attempt starts a fresh stream, which will require
            // full REST state recovery before preserving cached Storage.
            LOG_DEBUG("Unverified idle WebSocket resume; requesting a fresh stream");
            d->connectionId.clear();
            d->serverSequence = 0;
            d->resumeFailed = true;
        }
		if (d->webSocket.state() == QAbstractSocket::UnconnectedState) {
            d->hasReconnect = true;
            setConnectionState(ConnectionState::WaitingForReconnect);
        } else {
			d->webSocket.abort();
		}
	});


}

WebSocketConnector::~WebSocketConnector ()
{
    // QWebSocket may emit disconnected synchronously from its destructor.
    // Do not run callbacks against partially destroyed connector or owner state.
    QObject::disconnect(&d->webSocket, nullptr, this, nullptr);
    QObject::disconnect(&d->configNetworkManager, nullptr, this, nullptr);
    d->heartbeatTimer.stop();
    d->heartbeatReplyTimer.stop();
    d->connectionAttemptTimer.stop();
    blockSignals(true);
}

WebSocketConnector::ConnectionState WebSocketConnector::connectionState() const
{
    return d->connectionState;
}

void WebSocketConnector::setConnectionState(ConnectionState state)
{
    if (d->connectionState == state) {
        return;
    }
    LOG_DEBUG("WebSocket connection state " << static_cast<int>(d->connectionState)
              << " -> " << static_cast<int>(state));
    d->connectionState = state;
    emit connectionStateChanged(state);
}

QString WebSocketConnector::connectionId() const
{
    return d->connectionId;
}

QString WebSocketConnector::serverVersion() const
{
    return d->serverVersion;
}

void WebSocketConnector::setServerVersion(const QString& version)
{
    if (d->serverVersion == version) return;
    d->serverVersion = version;
    emit serverVersionChanged();
}

void WebSocketConnector::reconnectNow()
{
    if (d->token.isEmpty() || d->suppressReconnect
        || d->connectionState == ConnectionState::Connected) {
        return;
    }
        d->connectionAttemptTimer.stop();
    LOG_DEBUG("WebSocket retry started (connection_state="
              << static_cast<int>(d->connectionState)
              << ", socket_state=" << static_cast<int>(d->webSocket.state())
              << ", connection_id=" << d->connectionId
              << ", sequence_number=" << d->serverSequence << ")");

    if (d->webSocket.state() == QAbstractSocket::UnconnectedState) {
        d->immediateReconnectPending = false;
        openSocket();
        return;
    }

    d->immediateReconnectPending = true;
    d->webSocket.abort();
    QTimer::singleShot(0, this, [this] {
        if (!d->immediateReconnectPending || d->token.isEmpty()
            || d->suppressReconnect
            || d->webSocket.state() != QAbstractSocket::UnconnectedState) {
            return;
        }
        d->immediateReconnectPending = false;
        openSocket();
    });
}

void WebSocketConnector::probeNow()
{
    if (d->connectionState != ConnectionState::Connected
        || d->webSocket.state() != QAbstractSocket::ConnectedState)
        return;
    // Network change bursts must not keep extending a pending ping's deadline.
    sendPing();
}

void WebSocketConnector::open (const QString& urlString, const QString& authToken)
{
	setServerVersion(QString());
	d->apiBaseUrl = QUrl(urlString);
	d->token = authToken;
	d->connectionId.clear ();
	d->responseSequence = 1;
	d->serverSequence = 0;
	d->pendingPingSequence = 0;
	d->pendingAuthenticationSequence = 0;
	d->waitingForPong = false;
	d->hasReconnect = false;
	d->resumeFailed = false;
	d->helloReceived = false;
    d->authenticated = false;
        d->replayEventReceived = false;
	d->connectNotified = false;
	d->immediateReconnectPending = false;
	d->suppressReconnect = false;
	d->connectionAttemptTimer.stop();
	stopHeartbeat ();
    d->endpointUrl.clear();
    d->typingMessagesEnabled = true;
    d->typingInterval = 5000;
    d->typingMaxMembers = 1000;
    setConnectionState(ConnectionState::Connecting);

	const quint64 generation = ++d->configGeneration;
	QUrl configUrl = d->apiBaseUrl;
	QString configPath = configUrl.path();
	if (!configPath.endsWith(QLatin1Char('/'))) {
		configPath += QLatin1Char('/');
	}
	configPath += QStringLiteral("config/client");
	configUrl.setPath(configPath);
	configUrl.setQuery(QStringLiteral("format=old"));

	QNetworkRequest request(configUrl);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(10000);
#endif
	request.setRawHeader("User-Agent", BrowserUserAgent);
	request.setRawHeader("X-Requested-With", "XMLHttpRequest");
	if (!d->token.isEmpty()) {
		request.setRawHeader("Cookie", "MMAUTHTOKEN=" + d->token.toUtf8());
	}

	QNetworkReply* reply = d->configNetworkManager.get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
		if (generation != d->configGeneration || d->token.isEmpty()) {
			reply->deleteLater();
			return;
		}

		QJsonObject config;
		if (reply->error() == QNetworkReply::NoError) {
			const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
			if (document.isObject()) {
				config = document.object();
			}
		} else {
			LOG_DEBUG("Mattermost client config request failed: "
			          << reply->error() << " " << reply->errorString()
			          << ". Falling back to the login URL for WebSocket");
		}
		reply->deleteLater();

		const QJsonValue enabled = config.value(
            QStringLiteral("EnableUserTypingMessages"));
        if (!enabled.isUndefined()) {
            d->typingMessagesEnabled = enabled.isBool()
                ? enabled.toBool()
                : enabled.toString() == QLatin1String("true");
        }
        bool valid = false;
        const int interval = config.value(
            QStringLiteral("TimeBetweenUserTypingUpdatesMilliseconds"))
            .toVariant().toInt(&valid);
        if (valid && interval >= 1000) {
            d->typingInterval = std::min(interval, 600000);
        }
        valid = false;
        const int maxMembers = config.value(
            QStringLiteral("MaxNotificationsPerChannel"))
            .toVariant().toInt(&valid);
        if (valid && maxMembers > 0) {
            d->typingMaxMembers = maxMembers;
        }
        emit clientConfigReceived(config);
        d->endpointUrl = websocketEndpoint(d->apiBaseUrl, config);
		LOG_DEBUG("Mattermost WebSocket endpoint resolved to "
		          << d->endpointUrl.toString(QUrl::RemovePassword));
		openSocket();
	});
}

void WebSocketConnector::close ()
{
	d->token.clear ();
	reset ();
}

void WebSocketConnector::notifyReadyIfVerified()
{
    // Cookie authentication can deliver hello before any challenge reply.
    // Resumed connections may directly deliver buffered events without hello.
    // Both prove server authentication; replay continuity is checked separately.
    if (d->connectNotified || !d->authenticated
        || (!d->helloReceived && !d->replayEventReceived))
        return;
    d->connectNotified = true;
    d->connectionAttemptTimer.stop();
    const bool wasReconnect = d->hasReconnect;
    const bool needsHttpResync = wasReconnect && d->resumeFailed;
    d->hasReconnect = false;
    d->resumeFailed = false;
    // Keep replayEventReceived set until disconnect: subsequent buffered
    // events also arrive without hello and must use the same verified stream.
    setConnectionState(ConnectionState::Connected);
    emit onConnect(wasReconnect, needsHttpResync);
}

QUrl WebSocketConnector::socketUrl () const
{
	QUrl url (d->endpointUrl);
	QUrlQuery query (url);
	query.removeAllQueryItems (QStringLiteral("connection_id"));
	query.removeAllQueryItems (QStringLiteral("sequence_number"));
	query.removeAllQueryItems (QStringLiteral("posted_ack"));
	query.addQueryItem (QStringLiteral("connection_id"), d->connectionId);
	query.addQueryItem (QStringLiteral("sequence_number"), QString::number(d->serverSequence));
	query.addQueryItem (QStringLiteral("posted_ack"), QStringLiteral("true"));
	url.setQuery (query);
	return url;
}

void WebSocketConnector::openSocket ()
{
	if (d->token.isEmpty() || d->endpointUrl.isEmpty()) {
		return;
	}

    setConnectionState(ConnectionState::Connecting);
	const QUrl url = socketUrl ();
	LOG_DEBUG ("WebSocket opening " << url.toString(QUrl::RemovePassword));

	QNetworkRequest request(url);
	request.setRawHeader("User-Agent", BrowserUserAgent);
	request.setRawHeader("Origin", siteOrigin(d->apiBaseUrl));
	request.setRawHeader("Cookie", "MMAUTHTOKEN=" + d->token.toUtf8());
	request.setRawHeader("Pragma", "no-cache");
	request.setRawHeader("Cache-Control", "no-cache");
	d->connectionAttemptTimer.start(ConnectionAttemptTimeoutMs);
	d->webSocket.open (request);
}

void WebSocketConnector::reportUserActivity(bool active)
{
    if (d->connectionState != ConnectionState::Connected
        || d->webSocket.state() != QAbstractSocket::ConnectedState
        || d->token.isEmpty()) {
        return;
    }

    const QJsonObject data = automaticPresenceData(active);
    const QJsonDocument request(QJsonObject {
        {QStringLiteral("seq"), d->responseSequence++},
        {QStringLiteral("action"), QStringLiteral("user_update_active_status")},
        {QStringLiteral("data"), data},
    });
    d->webSocket.sendTextMessage(request.toJson(QJsonDocument::Compact));
}

bool WebSocketConnector::typingEnabled() const
{
    return d->typingMessagesEnabled;
}

int WebSocketConnector::typingIntervalMs() const
{
    return d->typingInterval;
}

int WebSocketConnector::typingMaximumMembers() const
{
    return d->typingMaxMembers;
}

bool WebSocketConnector::sendUserTyping(const QString& channelId,
                                        const QString& parentId)
{
    if (!d->typingMessagesEnabled || channelId.isEmpty()
        || d->connectionState != ConnectionState::Connected
        || d->webSocket.state() != QAbstractSocket::ConnectedState) {
        return false;
    }

    const QJsonDocument request(QJsonObject {
        {QStringLiteral("seq"), d->responseSequence++},
        {QStringLiteral("action"), QStringLiteral("user_typing")},
        {QStringLiteral("data"), QJsonObject {
            {QStringLiteral("channel_id"), channelId},
            {QStringLiteral("parent_id"), parentId},
        }},
    });
    return d->webSocket.sendTextMessage(
        QString::fromUtf8(request.toJson(QJsonDocument::Compact))) >= 0;
}

bool WebSocketConnector::sendCallsSdp(const QJsonObject& description)
{
    if (d->connectionState != ConnectionState::Connected
        || d->webSocket.state() != QAbstractSocket::ConnectedState
        || d->token.isEmpty()) {
        return false;
    }
    const QByteArray msg = CallsMessagePack::encodeSdp(
        d->responseSequence, description);
    if (msg.isEmpty() || d->webSocket.sendBinaryMessage(msg) < 0) {
        return false;
    }
    ++d->responseSequence;
    return true;
}

bool WebSocketConnector::sendCallsPluginAction(const QString& action,
                                               const QJsonObject& data)
{
    if (!action.startsWith(QStringLiteral("custom_com.mattermost.calls_"))
        || d->connectionState != ConnectionState::Connected
        || d->webSocket.state() != QAbstractSocket::ConnectedState
        || d->token.isEmpty()) {
        return false;
    }

    const QJsonDocument request(QJsonObject {
        {QStringLiteral("seq"), d->responseSequence++},
        {QStringLiteral("action"), action},
        {QStringLiteral("data"), data},
    });
    return d->webSocket.sendTextMessage(
        QString::fromUtf8(request.toJson(QJsonDocument::Compact))) >= 0;
}

void WebSocketConnector::doHandshake ()
{
	QJsonObject jsonData {
		{"token", d->token},
	};

	const int sequence = d->responseSequence++;
	d->pendingAuthenticationSequence = sequence;
	QJsonDocument json (QJsonObject {
		{"seq", sequence},
		{"action", "authentication_challenge"},
		{"data", jsonData},
	});

	d->webSocket.sendTextMessage (json.toJson(QJsonDocument::Compact));
}

void WebSocketConnector::startHeartbeat ()
{
	stopHeartbeat ();
	sendPing ();
	d->heartbeatTimer.start ();
}

void WebSocketConnector::stopHeartbeat ()
{
	d->heartbeatTimer.stop ();
    d->lastPingMs = -1;
	d->heartbeatReplyTimer.stop();
	d->waitingForPong = false;
	d->pendingPingSequence = 0;
}

bool WebSocketConnector::expireHeartbeat(qint64 now)
{
    // A queued reply or network hint can arrive before an overdue timer.
    // Check the previous deadline before accepting a reply or sending a ping.
    const int deadlineMs = d->waitingForPong ? HeartbeatReplyTimeoutMs
                                             : HeartbeatIntervalMs + HeartbeatReplyTimeoutMs;
    if (d->lastPingMs < 0 || now - d->lastPingMs < deadlineMs)
        return false;

    LOG_DEBUG("WebSocket heartbeat overdue after " << (now - d->lastPingMs)
              << " ms. Reconnecting");
    // Keep the stream id and sequence for normal replay/gap recovery.
    d->webSocket.abort();
    return true;
}

void WebSocketConnector::sendPing ()
{
	if (d->webSocket.state() != QAbstractSocket::ConnectedState) {
		return;
	}

    const auto now = d->wallClockMs();
    if (expireHeartbeat(now))
        return;
    if (d->waitingForPong)
        return;

    d->lastPingMs = now;
	const int sequence = d->responseSequence++;
	d->pendingPingSequence = sequence;
	d->waitingForPong = true;
	d->heartbeatReplyTimer.start(HeartbeatReplyTimeoutMs);

	QJsonDocument json (QJsonObject {
		{"seq", sequence},
		{"action", "ping"},
	});
	d->webSocket.sendTextMessage (json.toJson(QJsonDocument::Compact));
}

void WebSocketConnector::reset ()
{
    setServerVersion(QString());
	++d->configGeneration;
	d->connectionAttemptTimer.stop();
	stopHeartbeat ();
	d->connectionId.clear ();
	d->responseSequence = 1;
	d->serverSequence = 0;
	d->pendingAuthenticationSequence = 0;
	d->hasReconnect = false;
	d->resumeFailed = false;
	d->helloReceived = false;
    d->authenticated = false;
        d->replayEventReceived = false;
	d->connectNotified = false;
	d->immediateReconnectPending = false;
    setConnectionState(ConnectionState::Disconnected);

	if (d->webSocket.state() != QAbstractSocket::UnconnectedState) {
		d->suppressReconnect = true;
		d->webSocket.close (QWebSocketProtocol::CloseCodeNormal, QStringLiteral("Client Close"));
	} else {
		d->suppressReconnect = false;
	}
}

void WebSocketConnector::onNewPacket (const QString& string)
{
	QJsonParseError parseError;
	const QJsonDocument doc = QJsonDocument::fromJson (string.toUtf8(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		LOG_DEBUG ("Invalid WebSocket JSON: " << parseError.errorString());
		return;
	}

	const QJsonObject jsonObject = doc.object ();

	const QJsonValue seqReply = jsonObject.value (QStringLiteral("seq_reply"));
	if (!seqReply.isUndefined()) {
		const int replySequence = seqReply.toInt ();
		if (d->waitingForPong && replySequence == d->pendingPingSequence) {
            if (expireHeartbeat(d->wallClockMs()))
                return;
            d->heartbeatReplyTimer.stop();
            d->waitingForPong = false;
            d->pendingPingSequence = 0;
		}

		const bool actionFailed = jsonObject.contains(QStringLiteral("error"));
		if (replySequence == d->pendingAuthenticationSequence) {
            d->pendingAuthenticationSequence = 0;
            if (actionFailed) {
                LOG_DEBUG("WebSocket authentication challenge failed: "
                          << doc.toJson(QJsonDocument::Compact));
                d->webSocket.abort();
                return;
            }
            d->authenticated = true;
            notifyReadyIfVerified();
        }

		if (actionFailed) {
			LOG_DEBUG ("WebSocket action failed: " << doc.toJson(QJsonDocument::Compact));
		}
		return;
	}

	const QString eventName = jsonObject.value (QStringLiteral("event")).toString ();

	if (eventName == QStringLiteral("hello")) {
		d->helloReceived = true;
		const QString oldConnectionId = d->connectionId;
		const QJsonObject hello = jsonObject.value(QStringLiteral("data")).toObject();
		const QString newConnectionId = hello.value(QStringLiteral("connection_id")).toString();

		if (d->hasReconnect) {
			// A resumed Mattermost stream keeps the same connection_id. Only a
			// different (or missing) id means the backlog could not be replayed
			// and the Backend really needs its expensive HTTP fallback sync.
			d->resumeFailed = oldConnectionId.isEmpty() || newConnectionId.isEmpty()
				|| oldConnectionId != newConnectionId;
		}

		if (!oldConnectionId.isEmpty() && !newConnectionId.isEmpty()
			&& oldConnectionId != newConnectionId) {
			LOG_DEBUG ("Mattermost started a new WebSocket stream (old connection_id="
					   << oldConnectionId << ", new connection_id=" << newConnectionId
					   << "). Falling back to HTTP resync");
			d->serverSequence = 0;
		} else if (d->hasReconnect && !d->resumeFailed) {
			LOG_DEBUG ("Mattermost WebSocket stream resumed successfully; skipping HTTP resync");
		}

		if (!newConnectionId.isEmpty()) {
			d->connectionId = newConnectionId;
		}
	}

	const QJsonValue eventSequenceValue = jsonObject.value (QStringLiteral("seq"));
	if (!eventSequenceValue.isUndefined()) {
		const int eventSequence = eventSequenceValue.toInt (-1);
		if (eventSequence != d->serverSequence) {
            LOG_DEBUG("WebSocket sequence gap: got " << eventSequence
                      << " expected " << d->serverSequence
                      << ". Starting fresh stream and full state recovery");
            d->resumeFailed = true;
            d->hasReconnect = true;
            d->connectionId.clear();
            d->serverSequence = 0;
            d->webSocket.abort();
            return;
        }
		d->serverSequence = eventSequence + 1;
	}

    if (!d->helloReceived) {
        if ((d->hasReconnect || d->replayEventReceived)
            && !d->connectionId.isEmpty()
            && !eventSequenceValue.isUndefined()) {
            // Mattermost may replay directly on the retained connection_id.
            // The sequence gap check above protects continuity.
            d->replayEventReceived = true;
            d->authenticated = true; // Server accepted the session cookie.
        } else {
            LOG_DEBUG("WebSocket event arrived before hello on a fresh stream");
            d->resumeFailed = true;
            d->hasReconnect = true;
            d->connectionId.clear();
            d->serverSequence = 0;
            d->webSocket.abort();
            return;
        }
    } else {
        // Mattermost emits hello only after authenticating the connection,
        // including cookie authentication at the HTTP upgrade.
        d->authenticated = true;
    }
    if (eventName == QStringLiteral("hello"))
        setServerVersion(jsonObject.value(QStringLiteral("data")).toObject()
                             .value(QStringLiteral("server_version")).toString());
    notifyReadyIfVerified();
    // The handshake is complete. There is no application event to dispatch.
    if (eventName == QLatin1String("hello")) return;
    if (!d->authenticated) {
        d->resumeFailed = true;
        return;
    }

    // These events can invalidate a concurrent authoritative catalog snapshot.
    if (eventName == QLatin1String("posted") || eventName == QLatin1String("post_deleted")
        || eventName == QLatin1String("post_edited") || eventName == QLatin1String("channel_updated")
        || eventName == QLatin1String("channel_created") || eventName == QLatin1String("channel_deleted")
        || eventName == QLatin1String("channel_restored") || eventName == QLatin1String("direct_added")
        || eventName == QLatin1String("group_added") || eventName == QLatin1String("user_added")
        || eventName == QLatin1String("user_removed") || eventName == QLatin1String("added_to_team")
        || eventName == QLatin1String("leave_team") || eventName == QLatin1String("team_updated")
        || eventName == QLatin1String("team_deleted")) {
        emit catalogEventReceived();
    }

	if (eventName.startsWith(QLatin1String("channel_bookmark_"))) {
        eventHandler.bookmarksChanged(jsonObject.value("broadcast").toObject().value("channel_id").toString());
        return;
    }

    auto it = eventHandlers.find (eventName);
	if (it == eventHandlers.end()) {
        if (eventName.startsWith(QStringLiteral("custom_"))) {
            const QJsonObject data = jsonObject.value(QStringLiteral("data")).toObject();
            const QJsonObject broadcast = jsonObject.value(QStringLiteral("broadcast")).toObject();
            eventHandler.forwardCallsCustomEvent(eventName, data, broadcast);
            eventHandler.handleCustomEvent(eventName, data, broadcast);
            return;
        }

		LOG_DEBUG("Unhandled WebSocket event '" << eventName
                  << "' (payload deliberately omitted)");
		return;
	}

	if (printEvent(it.key())) {
        qDebug() << "WebSocket event:" << eventName
                 << "(payload deliberately omitted)";
    }

	it.value() (*this,
				jsonObject.value (QStringLiteral("data")).toObject(),
				jsonObject.value (QStringLiteral("broadcast")).toObject());
}

} /* namespace Mattermost */