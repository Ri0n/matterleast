#include "CallsSession.h"
#include "CallsMediaMap.h"

#include <utility>
#include <QDebug>
#include <QLoggingCategory>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

#include "plugins/api/CallsHostInterface.h"

namespace {
Q_LOGGING_CATEGORY(callsLifecycleLog, "mattermost.calls.lifecycle")
constexpr auto CallsPrefix = "custom_com.mattermost.calls_";
constexpr auto CallsHttpRoot = "plugins/com.mattermost.calls/";
// Calls 1.12.x defers RTC CloseSession(connID) for five seconds after
// publishing call_end. On the shared Mattermost socket this ID is reused.
// Allow the upstream grace period plus a small scheduling margin.
constexpr int RetiredConnectionGraceMs = 6000;
}

CallsSession::CallsSession(CallsMediaFactory factory, QObject* parent)
    : QObject(parent), factory_(std::move(factory))
{}

void CallsSession::setCallsHost(MatterLeast::PluginApi::CallsHostInterface* host)
{
    host_ = host;
}

bool CallsSession::enable()
{
    enabled_ = host_ != nullptr;
    return enabled_;
}

bool CallsSession::disable()
{
    // Never unload callbacks, pad handlers, or a GLib worker still
    // belonging to this native shared library.
    if (snapshot_.state != MatterLeast::PluginApi::CallsState::Idle
        || engine_) {
        return false;
    }
    enabled_ = false;
    return true;
}

MatterLeast::PluginApi::CallsSnapshot CallsSession::snapshot() const
{
    return snapshot_;
}

bool CallsSession::startCall(const QString& accountId, const QString& channelId)
{ return joinCall(accountId, channelId); }

bool CallsSession::joinCall(const QString& accountId, const QString& channelId)
{
    using MatterLeast::PluginApi::CallsState;
    if (!enabled_ || accountId.isEmpty() || !host_->authenticated(accountId)
        || host_->connectionId(accountId).isEmpty()
        || channelId.isEmpty() || !MatterLeast::PluginApi::canStartCall(snapshot_.state)) {
        return false;
    }

    // Also support direct provider/menu calls. Invalidate callbacks from the
    // previous result, including a pending Call again availability request.
    if (snapshot_.state == CallsState::Failed) finishCall();

    const QString unavailable = factory_.checkRuntime();
    if (!unavailable.isEmpty()) {
        // The optional package may be installed without a usable media
        // device or required GStreamer registry plugin. Report the
        // concrete failure in the same call window, not only in logs.
        qWarning() << "MatterLeast Calls unavailable:" << unavailable;
        snapshot_ = {};
        snapshot_.state = CallsState::Failed;
        snapshot_.accountId = accountId;
        snapshot_.channelId = channelId;
        snapshot_.errorMessage = unavailable;
        changed();
        emit callOpened();
        return false;
    }

    const quint64 generation = ++generation_;
    callPostId_.clear();
    creationCandidate_.clear();
    locallyCreatedCallId_.clear();
    declineSoundEmitted_ = false;
    terminalPostRequestPending_ = false;
    declined_ = retryPending_ = joinSent_ = false;
    snapshot_ = {};
    snapshot_.state = CallsState::Connecting;
    snapshot_.accountId = accountId;
    snapshot_.channelId = channelId;
    videoAvailable_ = false;
    videoUnavailableReason_ = tr("Checking video support on the Calls server…");
    originalConnectionId_ = host_->connectionId(snapshot_.accountId);
    changed();
    emit callOpened();

    // Official Calls configuration is served at /plugins/..., not at
    // /api/v4/. Fetch it before joining so ICE servers are available.
    host_->request(snapshot_.accountId, QStringLiteral("GET"),
                   QLatin1String(CallsHttpRoot) + QStringLiteral("config"),
                   {}, this,
                   [this, generation](int status, const QJsonObject& response) {
        if (generation != generation_ || !enabled_
            || snapshot_.state != CallsState::Connecting) {
            return; // User left or changed account while HTTP was pending.
        }
        if (status < 200 || status >= 300) {
            if (status == 404) {
                fail(tr("Mattermost Calls API not found (HTTP 404). "
                        "Check that the Calls server plugin is enabled "
                        "and the /plugins/ path is forwarded to Mattermost."));
            } else if (status == 0) {
                fail(tr("Could not request Mattermost Calls configuration: %1")
                         .arg(response.value(QStringLiteral("error")).toString()));
            } else {
                fail(tr("Could not retrieve Mattermost Calls configuration "
                        "(HTTP %1)").arg(status));
            }
            return;
        }
        iceConfig_ = response;
        const bool serverAllowsVideo =
            response.value(QStringLiteral("EnableVideo")).toBool();
        const QString videoRuntimeError = serverAllowsVideo
            ? factory_.checkVideoRuntime() : QString();
        videoAvailable_ = serverAllowsVideo && videoRuntimeError.isEmpty();
        if (!serverAllowsVideo) {
            videoUnavailableReason_ = tr(
                "Camera disabled by the Mattermost Calls server (EnableVideo)");
        } else if (!videoRuntimeError.isEmpty()) {
            videoUnavailableReason_ = tr("Camera unavailable: %1")
                .arg(videoRuntimeError);
        } else {
            videoUnavailableReason_ = tr("Preparing camera media…");
        }
        emit cameraAvailableChanged(false, videoUnavailableReason_);
        sendJoin(generation);
    });
    return true;
}

void CallsSession::sendJoin(quint64 generation)
{
    using MatterLeast::PluginApi::CallsState;
    if (generation != generation_ || !enabled_ || joinSent_
        || snapshot_.state != CallsState::Connecting) return;
    const auto account = snapshot_.accountId;
    const auto connection = host_->connectionId(account);
    if (!host_->authenticated(account) || connection.isEmpty()) {
        fail(tr("Account is not connected"));
        return;
    }
    auto retired = retiringConnections_.find(account);
    if (retired != retiringConnections_.end()) {
        if (retired->first == connection && !retired->second.hasExpired()) {
            const auto delay = retired->second.remainingTime();
            qCDebug(callsLifecycleLog) << "CALL_JOIN_DEFERRED remainingMs=" << delay;
            QTimer::singleShot(int(qMax<qint64>(1, delay)), this,
                               [this, generation] { sendJoin(generation); });
            return;
        }
        retiringConnections_.erase(retired);
    }
    originalConnectionId_ = connection;
    joinSent_ = true;
    if (!host_->sendAction(account, QLatin1String(CallsPrefix) + QStringLiteral("join"),
                           {{QStringLiteral("channelID"), snapshot_.channelId}})) {
        joinSent_ = false;
        fail(tr("Could not send Mattermost Calls join request"));
    }
}

bool CallsSession::leaveCall()
{
    using MatterLeast::PluginApi::CallsState;
    if (!enabled_ || snapshot_.state == CallsState::Idle) return false;

    finishCall();
    return true;
}

bool CallsSession::retryDeclinedCall()
{
    using MatterLeast::PluginApi::CallsState;
    if (!enabled_ || !declined_ || retryPending_ || snapshot_.state != CallsState::Failed
        || !host_->authenticated(snapshot_.accountId)) return false;
    const auto account = snapshot_.accountId;
    const auto channel = snapshot_.channelId;
    const auto generation = generation_;
    retryPending_ = true;
    changed();
    // Native decline is DM-only. The same account/channel must still be
    // available and idle on the server; do not silently join a replacement.
    host_->request(account, QStringLiteral("GET"),
        QLatin1String(CallsHttpRoot) + channel, {}, this,
        [this, account, channel, generation](int status, const QJsonObject& response) {
        if (generation != generation_ || !retryPending_) return;
        retryPending_ = false;
        if (snapshot_.state != CallsState::Failed || !declined_) {
            changed();
            return;
        }
        if (status < 200 || status >= 300) {
            snapshot_.errorMessage = tr("Could not check call availability");
            changed();
            return;
        }
        if (!response.value(QStringLiteral("call")).toObject()
                 .value(QStringLiteral("id")).toString().isEmpty()) {
            snapshot_.errorMessage = tr("Another call is already active");
            changed();
            return;
        }
        if (!host_->authenticated(account)) {
            snapshot_.errorMessage = tr("Account is not connected");
            changed();
            return;
        }
        leaveCall();
        startCall(account, channel);
    });
    return true;
}

void CallsSession::finishCall(const QString& serverOutcome)
{
    using MatterLeast::PluginApi::CallsState;
    const auto accountId = snapshot_.accountId;
    const auto channelId = snapshot_.channelId;
    const auto callId = snapshot_.callId;
    ++generation_;
    terminalPostRequestPending_ = false;
    retryPending_ = false;
    if (serverOutcome.isEmpty()) declined_ = false;
    snapshot_.state = CallsState::Leaving;
    endScreenSharing(false);
    changed();
    // The server expects the client to disconnect after call_end. Close the
    // media once, but keep a terminal result visible until the user closes it.
    if (joinSent_ && !originalConnectionId_.isEmpty()) {
        if (!serverOutcome.isEmpty()) {
            // A deferred upstream close is still possible even after our
            // own leave succeeds. Do not reuse this RTC session ID yet.
            retiringConnections_.insert(accountId,
                qMakePair(originalConnectionId_, QDeadlineTimer(RetiredConnectionGraceMs, Qt::PreciseTimer)));
        }
        host_->sendAction(accountId, QLatin1String(CallsPrefix) + QStringLiteral("leave"), {});
    }
    joinSent_ = false;
    engine_.reset();
    snapshot_ = {};
    if (!serverOutcome.isEmpty()) {
        // Reuse the existing terminal-result presentation (no plugin ABI
        // change). In particular this is not a transport/media failure.
        snapshot_.state = CallsState::Failed;
        snapshot_.accountId = accountId;
        snapshot_.channelId = channelId;
        snapshot_.callId = callId;
        snapshot_.errorMessage = serverOutcome;
    } else {
        callPostId_.clear();
        locallyCreatedCallId_.clear();
    }
    creationCandidate_.clear();
    iceConfig_ = {};
    videoAvailable_ = false;
    videoUnavailableReason_.clear();
    cameraEnabled_ = false;
    cameraPending_ = false;
    videoStreamId_.clear();
    videoMidToSession_.clear();
    videoSdpMidToSession_.clear();
    screenSdpMidToSession_.clear();
    screenPresenter_.clear();
    speaking_.clear();
    emit cameraStateChanged(false);
    emit cameraAvailableChanged(false, tr("No active call"));
    originalConnectionId_.clear();
    previousConnectionId_.clear();
    changed();
}

bool CallsSession::setMicrophoneMuted(bool muted)
{
    if (!engine_ ||
        snapshot_.state != MatterLeast::PluginApi::CallsState::Connected) {
        return false;
    }
    if (snapshot_.microphoneMuted == muted) return true;
    const QString action = muted ? QStringLiteral("mute")
                                 : QStringLiteral("unmute");
    if (!host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix) + action, {})) {
        return false;
    }
    engine_->setMicrophoneMuted(muted);
    snapshot_.microphoneMuted = muted;
    for (auto& participant : snapshot_.participants) {
        if (participant.sessionId == originalConnectionId_) {
            participant.microphoneMuted = muted;
        }
    }
    changed();
    return true;
}

void CallsSession::onServerEvent(const QString& accountId, const QString& name,
                   const QJsonObject& data,
                   const QJsonObject& broadcast)
{
    using MatterLeast::PluginApi::CallsState;
    if (!enabled_ || snapshot_.accountId != accountId
        || snapshot_.state == CallsState::Idle || snapshot_.state == CallsState::Leaving) {
        return;
    }

    if (name == QLatin1String("post_edited")) {
        auto post = QJsonDocument::fromJson(
            data.value(QStringLiteral("post")).toString().toUtf8()).object();
        if (post.value(QStringLiteral("channel_id")).toString().isEmpty())
            post.insert(QStringLiteral("channel_id"), broadcast.value(QStringLiteral("channel_id")));
        applyTerminalPost(post);
        return;
    }
    // While waiting to send a new join, socket events can only belong to
    // the preceding session. Do not create media or adopt its call identity.
    if (!joinSent_ || snapshot_.state == CallsState::Failed || !name.startsWith(QLatin1String(CallsPrefix)))
        return;
    const QString channel = data.value(QStringLiteral("channelID")).toString();
    const QString broadcastChannel =
        broadcast.value(QStringLiteral("channel_id")).toString();
    const QString eventConnection =
        data.value(QStringLiteral("connID")).toString();
    const bool isOurSession = !eventConnection.isEmpty()
        && (eventConnection == originalConnectionId_
            || eventConnection == host_->connectionId(snapshot_.accountId));
    const bool isOurChannel = channel == snapshot_.channelId
        || broadcastChannel == snapshot_.channelId
        || data.value(QStringLiteral("channel_id")).toString() == snapshot_.channelId;

    // The creator's call_start may arrive before call_state. Preserve
    // its identity even if the state snapshot is delayed or omitted.
    if (name == QLatin1String("custom_com.mattermost.calls_call_start")) {
        const auto id = data.value(QStringLiteral("id")).toString();
        const auto postId = data.value(QStringLiteral("post_id")).toString();
        if (isOurChannel && snapshot_.callId.isEmpty() && !id.isEmpty()
            && !postId.isEmpty()
            && data.value(QStringLiteral("owner_id")).toString() == host_->localUserId(accountId)) {
            snapshot_.callId = id;
            callPostId_ = postId;
            creationCandidate_ = id;
            qCDebug(callsLifecycleLog) << "CALL_IDENTITY source=call_start";
            changed();
        }
        return;
    }

    // call_end has no session_id and must be handled before participant
    // events. Do not claim a decline without the exact call post status.
    if (name == QLatin1String("custom_com.mattermost.calls_call_end")) {
        if (isOurChannel && !snapshot_.callId.isEmpty()) {
            // On servers that only supply the channel, reconcile the current
            // call ID once. A delayed end for an older call must not close a
            // newer one in the same DM.
            const auto generation = generation_;
            const auto callId = snapshot_.callId;
            host_->request(accountId, QStringLiteral("GET"),
                QLatin1String(CallsHttpRoot) + snapshot_.channelId, {}, this,
                [this, generation, callId](int status, const QJsonObject& response) {
                if (generation != generation_ || snapshot_.callId != callId
                    || (snapshot_.state != CallsState::Connecting
                        && snapshot_.state != CallsState::Connected)) return;
                if (status < 200 || status >= 300) {
                    reconcileTerminalPost();
                    return;
                }
                if (response.value(QStringLiteral("call")).toObject()
                           .value(QStringLiteral("id")).toString() == callId)
                    return;
                finishCall(tr("Call ended"));
                reconcileTerminalPost();
            });
        }
        return;
    }

    if (name == QLatin1String("custom_com.mattermost.calls_error")
        && isOurSession) {
        fail(data.value(QStringLiteral("data")).toString());
        return;
    }

    if (name == QLatin1String("custom_com.mattermost.calls_join")
        && isOurSession && snapshot_.state == CallsState::Connecting
        && !engine_) {
        beginMedia();
        return;
    }

    if (name == QLatin1String("custom_com.mattermost.calls_signal")
        && isOurSession && engine_) {
        const QByteArray message = data.value(QStringLiteral("data"))
                                       .toString().toUtf8();
        const QJsonObject decoded = QJsonDocument::fromJson(message).object();
        const QString type = decoded.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("offer") || type == QLatin1String("answer")) {
            const auto tracks = decodeRtcdVideoSdpTracks(
                decoded.value(QStringLiteral("sdp")).toString());
            videoSdpMidToSession_ = tracks.camera;
            screenSdpMidToSession_ = tracks.screen;
            if (!videoSdpMidToSession_.isEmpty())
                qDebug() << "MatterLeast Calls SDP video sources:" << videoSdpMidToSession_;
            engine_->receiveDescription(decoded);
        } else if (type == QLatin1String("candidate")) {
            const QJsonValue candidate = decoded.value(QStringLiteral("candidate"));
            if (candidate.isObject()) {
                engine_->receiveCandidate(candidate.toObject());
            } else if (candidate.isString()) {
                engine_->receiveCandidate({
                    {QStringLiteral("candidate"), candidate.toString()},
                    {QStringLiteral("sdpMLineIndex"),
                     decoded.value(QStringLiteral("sdpMLineIndex"))}
                });
            }
        }
        return;
    }

    // The join response is followed by an authoritative Calls state
    // snapshot (call_state). A late joiner did not observe earlier
    // user_joined events, so only the snapshot can enumerate users who
    // were already in the conference before this client joined.
    // The field is JSON serialized inside the Mattermost WS data object.
    if (name == QLatin1String("custom_com.mattermost.calls_call_state")) {
        if (data.value(QStringLiteral("channel_id")).toString()
            != snapshot_.channelId) {
            return;
        }
        QJsonParseError parseError;
        const QJsonDocument parsed = QJsonDocument::fromJson(
            data.value(QStringLiteral("call")).toString().toUtf8(),
            &parseError);
        if (parseError.error != QJsonParseError::NoError || !parsed.isObject()) {
            return;
        }
        const QJsonObject call = parsed.object();
        const QString id = call.value(QStringLiteral("id")).toString();
        const QJsonValue sessions = call.value(QStringLiteral("sessions"));
        if (id.isEmpty() || !sessions.isArray()) {
            return;
        }

        QList<MatterLeast::PluginApi::CallsParticipant> participants;
        for (const QJsonValue& entry : sessions.toArray()) {
            const QJsonObject session = entry.toObject();
            MatterLeast::PluginApi::CallsParticipant participant;
            participant.userId = session.value(QStringLiteral("user_id")).toString();
            participant.displayName = host_->userDisplayName(snapshot_.accountId,
                                                             participant.userId);
            participant.sessionId = session.value(QStringLiteral("session_id")).toString();
            participant.microphoneMuted =
                !session.value(QStringLiteral("unmuted")).toBool();
            if (!participant.userId.isEmpty() && !participant.sessionId.isEmpty()) {
                participants.append(participant);
            }
        }
        creationCandidate_.clear();
        if (snapshot_.callId != id) {
            callPostId_.clear();
            locallyCreatedCallId_.clear();
        }
        snapshot_.callId = id;
        const QString postId = call.value(QStringLiteral("post_id")).toString();
        if (!postId.isEmpty()) callPostId_ = postId;
        qCDebug(callsLifecycleLog) << "CALL_IDENTITY source=call_state postKnown=" << !callPostId_.isEmpty();
        snapshot_.participants = std::move(participants);
        QSet<QString> sessionsPresent;
        for (const auto& participant : snapshot_.participants)
            sessionsPresent.insert(participant.sessionId);
        speaking_.intersect(sessionsPresent);
        const QString sharing = call.value(QStringLiteral("props")).toObject()
            .value(QStringLiteral("screen_sharing_session_id")).toString();
        screenPresenter_ = sessionsPresent.contains(sharing) ? sharing : QString();
        if ((screenActive_ || screenAnnounced_) && screenPresenter_ != originalConnectionId_
            && (!screenPresenter_.isEmpty() || screenActive_))
            endScreenSharing(false);
        const auto generation = generation_;
        changed();
        // A shared observer may reject a mismatched conference and leave.
        if (generation != generation_) return;
        for (const auto& entry : sessions.toArray()) {
            const QJsonObject session = entry.toObject();
            const QString sessionId = session.value(QStringLiteral("session_id")).toString();
            if (!sessionId.isEmpty()) {
                emit participantCameraChanged(
                    sessionId, session.value(QStringLiteral("video")).toBool());
                emit participantHandChanged(
                    sessionId, session.value(QStringLiteral("raised_hand"))
                                   .toVariant().toLongLong() > 0);
                emit participantScreenChanged(sessionId, sessionId == screenPresenter_);
            }
        }
        return;
    }

    if (!isOurChannel) return;
    const QString sessionId = data.value(QStringLiteral("session_id")).toString();
    if (sessionId.isEmpty()) return;

    if (name == QLatin1String("custom_com.mattermost.calls_host_screen_off")) {
        if (sessionId == originalConnectionId_)
            stopScreenSharing();
        return;
    }

    if (name == QLatin1String("custom_com.mattermost.calls_host_mute")) {
        // A host_mute is addressed to the affected user. Acknowledge with
        // our ordinary mute action, which broadcasts user_muted.
        if (sessionId == originalConnectionId_ && engine_) {
            if (snapshot_.state == CallsState::Connected) {
                setMicrophoneMuted(true);
            } else {
                engine_->setMicrophoneMuted(true);
                snapshot_.microphoneMuted = true;
                changed();
            }
        }
        return;
    }

    const bool videoOnEvent =
        name == QLatin1String("custom_com.mattermost.calls_user_video_on");
    const bool videoOffEvent =
        name == QLatin1String("custom_com.mattermost.calls_user_video_off");
    if (videoOnEvent || videoOffEvent) {
        const QString userId = data.value(QStringLiteral("userID")).toString();
        if (sessionId == originalConnectionId_
            && userId == host_->localUserId(snapshot_.accountId)) {
            if (videoOnEvent && cameraEnabled_ && cameraPending_) {
                // RTCD has processed video_on before the server echoes
                // the event. Only now allow the first video RTP packet;
                // racing it against signaling can make SFU OnTrack skip
                // the stream permanently.
                cameraPending_ = false;
                if (engine_) engine_->setCameraPublishing(true);
            } else if (videoOffEvent) {
                cameraPending_ = false;
                if (cameraEnabled_ && engine_) engine_->setCameraEnabled(false);
            }
        }
        for (const auto& participant : snapshot_.participants) {
            if (participant.sessionId == sessionId
                && (userId.isEmpty() || participant.userId == userId)) {
                emit participantCameraChanged(sessionId, videoOnEvent);
                break;
            }
        }
        return;
    }

    const bool voiceOn =
        name == QLatin1String("custom_com.mattermost.calls_user_voice_on");
    const bool voiceOff =
        name == QLatin1String("custom_com.mattermost.calls_user_voice_off");
    const bool handRaised =
        name == QLatin1String("custom_com.mattermost.calls_user_raise_hand");
    const bool handLowered =
        name == QLatin1String("custom_com.mattermost.calls_user_unraise_hand");
    const bool screenOn =
        name == QLatin1String("custom_com.mattermost.calls_user_screen_on");
    const bool screenOff =
        name == QLatin1String("custom_com.mattermost.calls_user_screen_off");
    if (voiceOn || voiceOff || handRaised || handLowered || screenOn || screenOff) {
        const QString userId = data.value(QStringLiteral("userID")).toString();
        if ((screenOn || screenOff) && sessionId == originalConnectionId_
            && (userId.isEmpty() || userId == host_->localUserId(snapshot_.accountId))) {
            if (screenOn && screenPending_ && screenAnnounced_ && engine_) {
                screenPending_ = false;
                screenActive_ = true;
                engine_->setScreenPublishing(true);
                emit screenSharingChanged();
            } else if (screenOff && (screenPending_ || screenActive_)) {
                endScreenSharing(false);
            }
        }
        for (const auto& participant : snapshot_.participants) {
            if (participant.sessionId != sessionId
                || (!userId.isEmpty() && participant.userId != userId)) {
                continue;
            }
            if (voiceOn || voiceOff) {
                if (voiceOn) {
                    speaking_.insert(sessionId);
                } else {
                    speaking_.remove(sessionId);
                }
                emit participantSpeakingChanged(sessionId, voiceOn);
            } else if (handRaised || handLowered) {
                emit participantHandChanged(sessionId, handRaised);
            } else {
                if (screenOn) {
                    const auto previous = screenPresenter_;
                    screenPresenter_ = sessionId;
                    if (sessionId != originalConnectionId_ && (screenPending_ || screenActive_))
                        endScreenSharing(false);
                    if (!previous.isEmpty() && previous != sessionId)
                        emit participantScreenChanged(previous, false);
                } else if (screenPresenter_ == sessionId) {
                    screenPresenter_.clear();
                }
                emit participantScreenChanged(sessionId, screenOn);
                emit screenSharingChanged();
            }
            break;
        }
        return;
    }

    const bool mutedEvent =
        name == QLatin1String("custom_com.mattermost.calls_user_muted");
    const bool unmutedEvent =
        name == QLatin1String("custom_com.mattermost.calls_user_unmuted");
    if (mutedEvent || unmutedEvent) {
        // Official Calls events use userID, unlike user_joined (user_id).
        // Session ID is the stable key, even for multiple devices.
        const QString userId = data.value(QStringLiteral("userID")).toString();
        const bool muted = mutedEvent;
        for (auto& participant : snapshot_.participants) {
            if (participant.sessionId != sessionId
                || (!userId.isEmpty() && participant.userId != userId)) {
                continue;
            }
            if (participant.microphoneMuted != muted) {
                participant.microphoneMuted = muted;
                changed();
            }
            break;
        }
        if (sessionId == originalConnectionId_
            && snapshot_.microphoneMuted != muted && engine_) {
            snapshot_.microphoneMuted = muted;
            engine_->setMicrophoneMuted(muted);
            changed();
        }
        return;
    }

    const QString userId = data.value(QStringLiteral("user_id")).toString();
    if (userId.isEmpty()) return;
    if (name == QLatin1String("custom_com.mattermost.calls_user_joined")) {
        // call_start alone identifies the account, not the creating device.
        // Only the first join after that event can establish local creation.
        if (!creationCandidate_.isEmpty()) {
            if (creationCandidate_ == snapshot_.callId && sessionId == originalConnectionId_
                && userId == host_->localUserId(accountId))
                locallyCreatedCallId_ = creationCandidate_;
            creationCandidate_.clear();
        }
        for (const auto& participant : snapshot_.participants) {
            if (participant.sessionId == sessionId) return;
        }
        MatterLeast::PluginApi::CallsParticipant participant;
        participant.userId = userId;
        participant.displayName = host_->userDisplayName(snapshot_.accountId, userId);
        participant.sessionId = sessionId;
        snapshot_.participants.append(participant);
        changed();
    } else if (name == QLatin1String("custom_com.mattermost.calls_user_left")) {
        for (int i = snapshot_.participants.size() - 1; i >= 0; --i) {
            if (snapshot_.participants[i].sessionId == sessionId) {
                snapshot_.participants.removeAt(i);
                speaking_.remove(sessionId);
                if (screenPresenter_ == sessionId) {
                    screenPresenter_.clear();
                    emit screenSharingChanged();
                }
                changed();
            }
        }
    }
}

void CallsSession::onConnectionChanged(const QString& accountId, bool connected)
{
    using MatterLeast::PluginApi::CallsState;
    if (!enabled_ || snapshot_.accountId != accountId
        || (snapshot_.state != CallsState::Connecting
            && snapshot_.state != CallsState::Connected)) return;
    if (!joinSent_) {
        // No server-side session exists yet; reconnect must never address
        // the retired session. The generation fence cancels deferred join.
        if (!connected) fail(tr("Connection lost before joining the call"));
        return;
    }
    if (!connected) {
        creationCandidate_.clear();
        locallyCreatedCallId_.clear();
        // Preserve media/session state until the app's established
        // WebSocket attempts its normal reconnect.
        previousConnectionId_ = host_->connectionId(snapshot_.accountId);
        // Do not continue publishing a screen without its signaling owner.
        stopScreenSharing();
        snapshot_.state = CallsState::Connecting;
        changed();
        return;
    }
    if (!originalConnectionId_.isEmpty()) {
        if (!host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix)
                              + QStringLiteral("reconnect"), {
                {QStringLiteral("channelID"), snapshot_.channelId},
                {QStringLiteral("originalConnID"), originalConnectionId_},
                {QStringLiteral("prevConnID"), previousConnectionId_}
            })) {
            fail(QStringLiteral("Failed to resume Mattermost Calls session"));
        }
    }
}

void CallsSession::beginMedia()
{
    engine_ = factory_.create(this, iceConfig_, videoAvailable_, {
        [this](const QJsonObject& description) {
            if (snapshot_.state == MatterLeast::PluginApi::CallsState::Connecting
                || snapshot_.state == MatterLeast::PluginApi::CallsState::Connected) {
                if (!host_->sendSdp(snapshot_.accountId, description)) {
                    fail(QStringLiteral("Failed to send Calls SDP"));
                }
            }
        },
        [this](const QJsonObject& candidate) {
            if (snapshot_.state == MatterLeast::PluginApi::CallsState::Connecting
                || snapshot_.state == MatterLeast::PluginApi::CallsState::Connected) {
                host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix) + QStringLiteral("ice"),
                    {{QStringLiteral("data"), QString::fromUtf8(
                        QJsonDocument(candidate).toJson(QJsonDocument::Compact))}});
            }
        },
        [this](const QString& error) { fail(error); },
        [this] {
            if (snapshot_.state == MatterLeast::PluginApi::CallsState::Connecting) {
                snapshot_.state = MatterLeast::PluginApi::CallsState::Connected;
                changed();
                // The server initializes Unmuted=false. Our microphone
                // starts active, so publish that initial state once media
                // is actually connected to the SFU.
                if (!snapshot_.microphoneMuted
                    && !host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix)
                                          + QStringLiteral("unmute"), {})) {
                    fail(QStringLiteral("Failed to publish microphone state"));
                }
            }
        },
        [this](const QList<CallsMediaDevice>& devices,
               const QString& selectedMicrophone, const QString& selectedCamera) {
            emit devicesChanged(devices, selectedMicrophone, selectedCamera);
        },
        [this](bool enabled, const QString& error) {
            if (!error.isEmpty()) {
                qWarning() << "MatterLeast Calls camera:" << error;
                emit cameraError(error);
            }
            if (enabled) {
                if (videoStreamId_.isEmpty() || !videoAvailable_
                    || !host_->sendAction(snapshot_.accountId, 
                        QLatin1String(CallsPrefix) + QStringLiteral("video_on"),
                        {{QStringLiteral("data"),
                          QString::fromUtf8(QJsonDocument(QJsonObject{
                              {QStringLiteral("videoStreamID"), videoStreamId_}
                          }).toJson(QJsonDocument::Compact))}})) {
                    if (engine_) engine_->setCameraEnabled(false);
                    return;
                }
                cameraEnabled_ = true;
                cameraPending_ = true;
            } else if (cameraEnabled_) {
                cameraEnabled_ = false;
                cameraPending_ = false;
                host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix)
                                  + QStringLiteral("video_off"), {});
            }
            emit cameraStateChanged(cameraEnabled_);
            emit participantCameraChanged(originalConnectionId_, cameraEnabled_);
        },
        [this](const QString& mid, const QImage& frame) {
            if (mid == QLatin1String("#local-screen")) {
                if (screenActive_)
                    emit participantScreenVideoChanged(originalConnectionId_, frame);
                return;
            }
            const auto screen = screenSdpMidToSession_.constFind(mid);
            if (screen != screenSdpMidToSession_.cend()) {
                // Do not fall through to camera MediaMap routing, and do
                // not resurrect a stopped share with a late decoded frame.
                if (screen.value() == screenPresenter_ && screen.value() != originalConnectionId_)
                    emit participantScreenVideoChanged(screen.value(), frame);
                return;
            }
            const QString sessionId = mid == QLatin1String("#local")
                ? originalConnectionId_
                : videoSdpMidToSession_.value(mid, videoMidToSession_.value(mid));
            if (!sessionId.isEmpty()) emit participantVideoChanged(sessionId, frame);
        },
        [this](const QHash<QString, QString>& mapping) {
            for (auto it = mapping.cbegin(); it != mapping.cend(); ++it) {
                // A remote video MID can never refer to our own local preview.
                // RTCD 1.2.6 is known to send the receiver's ID here. Prefer
                // validated remote SDP identity over even a non-local DC ID.
                if (it.value() == originalConnectionId_) {
                    videoMidToSession_.remove(it.key());
                    qDebug() << "MatterLeast Calls ignored self-referential video MediaMap MID" << it.key();
                    continue;
                }
                videoMidToSession_.insert(it.key(), it.value());
            }
        },
        [this](const QString& id) {
            videoStreamId_ = id;
            emit cameraAvailableChanged(
                videoAvailable_ && !id.isEmpty(),
                id.isEmpty() ? tr("Camera media could not be initialized")
                             : videoUnavailableReason_);
        },
        [this] {
            // Platform hangup may arrive inside a media callback. Destroy the
            // engine only after the callback returns, and fence newer calls.
            const auto generation = generation_;
            QMetaObject::invokeMethod(this, [this, generation] {
                if (generation == generation_) leaveCall();
            }, Qt::QueuedConnection);
        },
        [this, generation = generation_](quint64 request, const QString& stream, const QString& error) {
            if (generation == generation_)
                screenPrepared(request, stream, error);
        }});
    engine_->setVideoPresentationEnabled(videoPresentationEnabled_);
    engine_->start();
    engine_->requestDevices();
    emit cameraAvailableChanged(false, videoUnavailableReason_);
}

bool CallsSession::applyTerminalPost(const QJsonObject& post)
{
    using MatterLeast::PluginApi::CallsState;
    if (callPostId_.isEmpty()
        || post.value(QStringLiteral("type")).toString() != QLatin1String("custom_calls")
        || post.value(QStringLiteral("id")).toString() != callPostId_
        || post.value(QStringLiteral("channel_id")).toString() != snapshot_.channelId)
        return false;
    const auto props = post.value(QStringLiteral("props")).toObject();
    if (props.value(QStringLiteral("end_at")).toVariant().toLongLong() <= 0)
        return false;

    const auto status = props.value(QStringLiteral("call_status")).toString();
    declined_ = status == QLatin1String("declined");
    if (declined_ && !declineSoundEmitted_ && !locallyCreatedCallId_.isEmpty()
        && locallyCreatedCallId_ == snapshot_.callId) {
        declineSoundEmitted_ = true;
        emit outgoingCallDeclined(snapshot_.accountId, snapshot_.channelId,
                                  snapshot_.callId, callPostId_);
    }
    const QString outcome = status == QLatin1String("declined") ? tr("Call declined")
        : status == QLatin1String("no_answer") ? tr("No answer")
        : tr("Call ended");
    const bool knownStatus = status == QLatin1String("declined") || status == QLatin1String("no_answer")
        || status == QLatin1String("ended") || status == QLatin1String("canceled_by_caller");
    qCDebug(callsLifecycleLog) << "CALL_TERMINAL_POST status="
                             << (knownStatus ? status : QStringLiteral("unknown"));
    if (snapshot_.state == CallsState::Failed && originalConnectionId_.isEmpty()) {
        if (snapshot_.errorMessage != outcome) {
            snapshot_.errorMessage = outcome;
            changed();
        }
    } else {
        finishCall(outcome);
    }
    return true;
}

void CallsSession::reconcileTerminalPost()
{
    using MatterLeast::PluginApi::CallsState;
    if (callPostId_.isEmpty() || terminalPostRequestPending_
        || snapshot_.state == CallsState::Idle || snapshot_.state == CallsState::Leaving)
        return;
    terminalPostRequestPending_ = true;
    const auto generation = generation_;
    const auto postId = callPostId_;
    // Exactly one bounded read on an exceptional completion path. Never
    // classify a media failure as declined unless the server confirms it.
    host_->request(snapshot_.accountId, QStringLiteral("GET"),
        QStringLiteral("api/v4/posts/") + postId, {}, this,
        [this, generation, postId](int status, const QJsonObject& response) {
        if (generation != generation_) return;
        terminalPostRequestPending_ = false;
        if (postId != callPostId_) return;
        const bool confirmed = status >= 200 && status < 300 && applyTerminalPost(response);
        qCDebug(callsLifecycleLog) << "CALL_TERMINAL_GET HTTP=" << status
                                 << "confirmed=" << confirmed;
    });
}

void CallsSession::fail(const QString& error)
{
    using MatterLeast::PluginApi::CallsState;
    if (snapshot_.state != CallsState::Connecting && snapshot_.state != CallsState::Connected)
        return;
    snapshot_.state = CallsState::Failed;
    endScreenSharing(true);
    snapshot_.errorMessage = error;
    qWarning() << "MatterLeast Calls:" << error;
    // Media failures can arrive from inside an engine callback. Defer
    // destruction and recovery until it returns; fence newer calls.
    const auto generation = generation_;
    QMetaObject::invokeMethod(this, [this, generation] {
        if (generation != generation_
            || snapshot_.state != MatterLeast::PluginApi::CallsState::Failed) return;
        engine_.reset();
        reconcileTerminalPost();
    }, Qt::QueuedConnection);
    changed();
}

void CallsSession::changed()
{
    emit snapshotChanged(snapshot_);
    if (host_) host_->providerChanged();
}

void CallsSession::setVideoPresentationEnabled(bool enabled)
{
    if (videoPresentationEnabled_ == enabled) return;
    videoPresentationEnabled_ = enabled;
    if (engine_) engine_->setVideoPresentationEnabled(enabled);
}

void CallsSession::setAudioInputDevice(const QString& id)
{
    if (engine_) engine_->setAudioInputDevice(id);
}

void CallsSession::setVideoInputDevice(const QString& id)
{
    if (engine_) engine_->setVideoInputDevice(id);
}

void CallsSession::requestDevices()
{
    if (engine_) engine_->requestDevices();
}

bool CallsSession::screenSharingAvailable() const
{
    return engine_ && engine_->screenSharingSupported()
        && iceConfig_.value(QStringLiteral("AllowScreenSharing")).toBool(true)
        && snapshot_.state == MatterLeast::PluginApi::CallsState::Connected
        && (screenPresenter_.isEmpty() || screenPresenter_ == originalConnectionId_);
}

bool CallsSession::startScreenSharing(const QString& sourceId)
{
    if (!screenSharingAvailable() || screenPending_ || screenActive_ || sourceId.isEmpty())
        return false;
    screenPending_ = true;
    const auto request = ++screenRequest_;
    const auto generation = generation_;
    engine_->prepareScreen(sourceId, request);
    emit screenSharingChanged();
    // Mobile consent is an OS dialog and can take longer than negotiation.
    // Keep a finite bound so lost callbacks cannot hold the presenter slot.
    QTimer::singleShot(60000, this, [this, request, generation] {
        if (generation == generation_ && request == screenRequest_ && screenPending_) {
            stopScreenSharing();
            emit screenSharingError(tr("Screen sharing could not be started in time"));
        }
    });
    return true;
}

void CallsSession::screenPrepared(quint64 request, const QString& stream, const QString& error)
{
    if (request != screenRequest_ || (!screenPending_ && !screenActive_))
        return;
    if (!error.isEmpty() || stream.isEmpty()) {
        stopScreenSharing();
        if (!error.isEmpty()) emit screenSharingError(error);
        return;
    }
    if (!screenPending_ || screenAnnounced_) return;
    if (!screenSharingAvailable()) {
        stopScreenSharing();
        return;
    }
    screenStreamId_ = stream;
    screenAnnounced_ = true;
    if (!host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix) + QStringLiteral("screen_on"),
            {{QStringLiteral("data"), QString::fromUtf8(QJsonDocument(QJsonObject{
                {QStringLiteral("screenStreamID"), screenStreamId_}
            }).toJson(QJsonDocument::Compact))}})) {
        stopScreenSharing();
        emit screenSharingError(tr("Could not announce screen sharing"));
    }
}

void CallsSession::stopScreenSharing()
{
    endScreenSharing(true);
}

void CallsSession::endScreenSharing(bool announceOff)
{
    if (!screenPending_ && !screenActive_ && !screenAnnounced_) return;
    ++screenRequest_;
    if (engine_) {
        engine_->setScreenPublishing(false);
        engine_->stopScreen();
    }
    const bool announced = screenAnnounced_;
    screenPending_ = screenActive_ = screenAnnounced_ = false;
    screenStreamId_.clear();
    if (announced && announceOff && host_)
        host_->sendAction(snapshot_.accountId, QLatin1String(CallsPrefix) + QStringLiteral("screen_off"), {});
    if (screenPresenter_ == originalConnectionId_) {
        screenPresenter_.clear();
        emit participantScreenChanged(originalConnectionId_, false);
    }
    emit screenSharingChanged();
}

bool CallsSession::setCameraEnabled(bool enabled)
{
    if (!engine_ || !videoAvailable_ || videoStreamId_.isEmpty()
        || snapshot_.state != MatterLeast::PluginApi::CallsState::Connected) {
        return false;
    }
    engine_->setCameraEnabled(enabled);
    return true;
}

QString CallsSession::conversationTitle() const
{
    return host_ ? host_->conversationDisplayName(snapshot_.accountId, snapshot_.channelId)
                 : QString();
}
