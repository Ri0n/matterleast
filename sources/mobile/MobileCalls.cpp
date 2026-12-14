// SPDX-License-Identifier: MIT
#include "MobileCalls.h"
#include "plugins/PluginManager.h"
#include "backend/Backend.h"
#include "notifications/AccountNotifications.h"

#include <QGuiApplication>
#include <algorithm>
#include <QDebug>
#include <QJniObject>
#include <QDateTime>
#include <QPermissions>
#include <QUrl>

namespace Mattermost {
using MatterLeast::PluginApi::CallsState;

MobileCalls::MobileCalls(PluginManager& manager, CallsSession& session)
    : manager_(manager), session_(&session)
{
    session.setVideoPresentationEnabled(false);
    connect(&manager_, &PluginManager::callsSnapshotChanged, this, &MobileCalls::refresh);
    connect(&manager_, &PluginManager::incomingCallStarted, this, &MobileCalls::changed);
    connect(&manager_, &PluginManager::incomingCallClosed, this, &MobileCalls::changed);
    connect(&manager_, &PluginManager::incomingCallAnswerFailed, this,
            [this](const QString& account, const QString& id) {
        auto* backend = qobject_cast<Backend*>(incoming_.accountSession.data());
        if (!backend || manager_.accountId(*backend) != account || incoming_.callId != id) return;
        answering_ = false;
        localError_ = tr("Could not accept the call. Check the server connection.");
        updateRingtone();
        emit changed();
        if (qGuiApp->applicationState() != Qt::ApplicationActive) publishBackgroundInvitation();
    });
    connect(&manager_, &PluginManager::callsAvailabilityChanged, this, &MobileCalls::changed);
    connect(&session, &CallsSession::callOpened, this, &MobileCalls::showRequested);
    connect(&session, &CallsSession::participantSpeakingChanged, this,
            [this](const QString& id, bool) {
        for (int i = 0; i < rows_.size(); ++i)
            if (rows_.at(i).sessionId == id) {
                emit dataChanged(index(i), index(i), {Speaking});
                break;
            }
    });
    connect(&session, &CallsSession::cameraAvailableChanged, this, [this](bool available, const QString&) {
        cameraAvailable_ = available;
        emit changed();
    });
    connect(&session, &CallsSession::cameraStateChanged, this, [this](bool enabled) {
        cameraEnabled_ = enabled;
        cameraBusy_ = false;
        emit changed();
    });
    connect(&session, &CallsSession::devicesChanged, this,
            [this](const QList<CallsMediaDevice>&, const QString&, const QString&) {
        cameraBusy_ = false;
        emit changed();
    });
    connect(&session, &CallsSession::cameraError, this, [this](const QString& error) {
        localError_ = error;
        cameraBusy_ = false;
        emit changed();
    });
    connect(&session, &CallsSession::screenSharingChanged, this, &MobileCalls::changed);
    connect(&session, &CallsSession::screenSharingError, this, [this](const QString& error) {
        localError_ = error;
        emit changed();
    });
    connect(&session, &CallsSession::participantVideoChanged, this, &MobileCalls::setVideoFrame);
    connect(&session, &CallsSession::participantScreenVideoChanged, this, &MobileCalls::setScreenFrame);
    connect(&session, &CallsSession::participantCameraChanged, this,
            [this](const QString& id, bool enabled) {
        if (enabled) cameraSessions_.insert(id);
        else {
            cameraSessions_.remove(id);
            setVideoFrame(id, {});
        }
        updatePresentation();
    });
    connect(&session, &CallsSession::participantScreenChanged, this,
            [this](const QString& id, bool enabled) {
        if (enabled) screenSessions_.insert(id);
        else {
            screenSessions_.remove(id);
            screenFrames_.remove(id);
        }
        updatePresentation();
        for (int i = 0; i < rows_.size(); ++i) {
            if (rows_.at(i).sessionId == id)
                emit dataChanged(index(i), index(i), {VideoFrame});
        }
    });
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
        // Continue audio only when Android has actually promoted our
        // call-scoped microphone service. Never start capture from resume.
        if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden) {
            const bool protectedMedia = active() && QJniObject::callStaticMethod<jboolean>(
                "io/github/ri0n/matterleast/CallsForegroundService", "running", "()Z");
            if ((active() && !protectedMedia) || (pending_ && !incoming())) leave();
        }
        updateRingtone();
        if (state == Qt::ApplicationActive && (incoming() || active())) emit showRequested();
        else if (state != Qt::ApplicationActive) publishBackgroundInvitation();
    });
    refresh();
}

MobileCalls::~MobileCalls()
{
    // The native player belongs to the live foreground presentation, not
    // to the activity or the media session.
    QJniObject::callStaticMethod<void>(
        "io/github/ri0n/matterleast/CallNotifications", "setForegroundRinging",
        "(Landroid/content/Context;I)V", QNativeInterface::QAndroidApplication::context().object(), jint(0));
}

void MobileCalls::bindNotifications(AccountNotifications& notifications)
{
    Q_ASSERT(!notifications_);
    notifications_ = &notifications;
    connect(&notifications, &AccountNotifications::invitationRingingStopped, this,
            [this](QObject& source, const QString& id) {
        if (incoming_.accountSession != &source || incoming_.callId != id) return;
        ringing_ = false;
        updateRingtone();
    });
    connect(&notifications, &AccountNotifications::notificationRequested, this,
        [this](const QString&, const QString& caller, const NotificationTarget& target, bool) {
        if (target.callId.isEmpty() || !target.isValid() || incoming()
            || (active() && !finished()) || (pending_ && !finished())) return;
        // A fresh invitation supersedes a completed call screen and any
        // in-flight retry of it. Do not require the user to press Close.
        if (finished()) leave();
        incoming_ = target;
        ringing_ = true;
        incomingCaller_ = caller;
        ringDeadlineMs_ = QDateTime::currentMSecsSinceEpoch() + AccountNotifications::RingingDurationMs;
        qInfo() << "CALL_INVITATION_RECEIVED" << "appState=" << qGuiApp->applicationState();
        localError_.clear();
        answering_ = false;
        emit changed();
        updateRingtone();
        if (qGuiApp->applicationState() == Qt::ApplicationActive) emit showRequested();
        else publishBackgroundInvitation();
    });
    connect(&notifications, &AccountNotifications::callClosed, this,
        [this](QObject& source, const QString& id) {
        if (incoming_.accountSession == &source && incoming_.callId == id) clearIncoming();
    });
    connect(&notifications, &AccountNotifications::sessionCleared, this,
        [this](QObject& source) {
        if (incoming_.accountSession == &source) clearIncoming();
    });
}

bool MobileCalls::presentsIncoming(const NotificationTarget& target) const
{
    return incoming() && target.isValid() && incoming_.accountSession == target.accountSession
        && incoming_.callId == target.callId;
}

void MobileCalls::notificationAction(const NotificationTarget& target, const QString& action)
{
    if (!presentsIncoming(target)) return;
    if (action == QLatin1String("accept")) answerIncoming(true);
    else if (action == QLatin1String("decline")) answerIncoming(false);
    else emit showRequested();
}

void MobileCalls::publishBackgroundInvitation()
{
    const qint64 remaining = ringDeadlineMs_ - QDateTime::currentMSecsSinceEpoch();
    if (!incoming() || !ringing_ || answering_ || remaining <= 0) return;
    qInfo() << "CALL_BACKGROUND_INVITATION" << "remainingMs=" << remaining;
    emit backgroundInvitation(tr("Incoming audio call"), incomingCaller_, incoming_,
                              int(qMin<qint64>(remaining, AccountNotifications::RingingDurationMs)));
}

void MobileCalls::updateRingtone()
{
    const auto remaining = ringDeadlineMs_ - QDateTime::currentMSecsSinceEpoch();
    const bool play = incoming() && ringing_ && !answering_ && remaining > 0
        && qGuiApp->applicationState() == Qt::ApplicationActive;
    // The background path is already owned by Android's call notification.
    // In foreground use the same configured channel ringtone and ring stream.
    QJniObject::callStaticMethod<void>(
        "io/github/ri0n/matterleast/CallNotifications", "setForegroundRinging",
        "(Landroid/content/Context;I)V", QNativeInterface::QAndroidApplication::context().object(),
        jint(play ? qMin<qint64>(remaining, AccountNotifications::RingingDurationMs) : 0));
}

void MobileCalls::clearIncoming()
{
    if (incoming_.callId.isEmpty()) return;
    incoming_ = {};
    incomingCaller_.clear();
    ringDeadlineMs_ = 0;
    ringing_ = false;
    answering_ = false;
    ++requestGeneration_;
    pending_ = false;
    localError_.clear();
    updateRingtone();
    emit changed();
}

void MobileCalls::answerIncoming(bool accept)
{
    if (!incoming() || !notifications_ || (active() && !finished())) return;
    const auto target = incoming_;
    if (!accept) {
        notifications_->answerIncomingCall(target, false);
        return;
    }
    if (pending_ || answering_) return;
    answering_ = true;
    localError_.clear();
    updateRingtone();
    const auto answer = [this, target](bool granted) {
        if (!incoming() || incoming_.callId != target.callId
            || incoming_.accountSession != target.accountSession) return;
        pending_ = false;
        if (granted && notifications_ && qGuiApp->applicationState() == Qt::ApplicationActive) {
            notifications_->answerIncomingCall(target, true);
        } else {
            answering_ = false;
            localError_ = granted ? tr("Return to MatterLeast before accepting the call.")
                                  : tr("Microphone permission was denied. Allow it in Android app settings.");
        }
        emit changed();
    };
    QMicrophonePermission permission;
    if (qGuiApp->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        answer(true);
        return;
    }
    pending_ = true;
    const auto generation = ++requestGeneration_;
    emit changed();
    qGuiApp->requestPermission(permission, this, [this, generation, answer](const QPermission& result) {
        if (generation == requestGeneration_)
            answer(result.status() == Qt::PermissionStatus::Granted);
    });
}

int MobileCalls::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : rows_.size();
}

QVariant MobileCalls::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size()) return {};
    const auto& participant = rows_.at(index.row());
    switch (role) {
    case UserId: return participant.userId;
    case DisplayName: return participant.displayName.isEmpty() ? participant.userId : participant.displayName;
    case Muted: return participant.microphoneMuted;
    case Speaking: return session_ && session_->participantSpeaking(participant.sessionId);
    case VideoFrame: return screenSessions_.contains(participant.sessionId)
        ? screenFrames_.value(participant.sessionId) : videoFrames_.value(participant.sessionId);
    case SessionId: return participant.sessionId;
    case LocalParticipant: return session_ && participant.sessionId == session_->localSessionId();
    case ScreenSharing: return screenSessions_.contains(participant.sessionId);
    case TileIndex: return tileIndices_.value(participant.sessionId, index.row());
    default: return {};
    }
}

QHash<int, QByteArray> MobileCalls::roleNames() const
{
    return {{UserId, "userId"}, {DisplayName, "displayName"}, {Muted, "microphoneMuted"},
            {Speaking, "speaking"}, {VideoFrame, "videoFrame"}, {SessionId, "sessionId"},
            {LocalParticipant, "localParticipant"}, {ScreenSharing, "screenSharing"},
            {TileIndex, "tileIndex"}};
}

bool MobileCalls::active() const { return snapshot_.state != CallsState::Idle; }
bool MobileCalls::connected() const { return snapshot_.state == CallsState::Connected; }
bool MobileCalls::finished() const { return snapshot_.state == CallsState::Failed; }
bool MobileCalls::declined() const { return finished() && session_ && session_->declined(); }
bool MobileCalls::retrying() const { return pending_ || (session_ && session_->retryPending()); }

void MobileCalls::callAgain()
{
    if (!declined() || retrying() || incoming()
        || qGuiApp->applicationState() != Qt::ApplicationActive) return;
    localError_.clear();
    QMicrophonePermission permission;
    if (qGuiApp->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        if (!session_->retryDeclinedCall()) {
            localError_ = tr("Could not start another call. Check the server connection.");
            emit changed();
        }
        return;
    }
    const auto generation = ++requestGeneration_;
    const auto callId = snapshot_.callId;
    pending_ = true;
    emit changed();
    qGuiApp->requestPermission(permission, this, [this, generation, callId](const QPermission& result) {
        if (generation != requestGeneration_) return;
        pending_ = false;
        if (!declined() || snapshot_.callId != callId || incoming()
            || qGuiApp->applicationState() != Qt::ApplicationActive) {
            emit changed();
            return;
        }
        if (result.status() == Qt::PermissionStatus::Granted) {
            if (!session_->retryDeclinedCall())
                localError_ = tr("Could not start another call. Check the server connection.");
        } else {
            localError_ = tr("Microphone permission was denied. Allow it in Android app settings.");
        }
        emit changed();
    });
}

QString MobileCalls::status() const
{
    if (pending_) return tr("Waiting for microphone permission…");
    if (incoming()) return tr("Incoming audio call");
    switch (snapshot_.state) {
    case CallsState::Connecting: return tr("Connecting…");
    case CallsState::Connected: return tr("Connected");
    case CallsState::Leaving: return tr("Leaving…");
    case CallsState::Failed: return snapshot_.errorMessage.isEmpty() ? tr("Call finished") : QString();
    default: return {};
    }
}

QString MobileCalls::error() const
{
    return localError_.isEmpty() ? snapshot_.errorMessage : localError_;
}

int MobileCalls::elapsedSeconds() const
{
    return elapsed_.isValid() ? int(elapsed_.elapsed() / 1000) : 0;
}

void MobileCalls::setVideoFrame(const QString& sessionId, const QImage& frame)
{
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_.at(i).sessionId != sessionId) continue;
        if (frame.isNull()) {
            if (!videoFrames_.remove(sessionId)) return;
        } else {
            videoFrames_.insert(sessionId, frame);
        }
        if (!screenSessions_.contains(sessionId))
            emit dataChanged(index(i), index(i), {VideoFrame});
        return;
    }
}

void MobileCalls::setScreenFrame(const QString& sessionId, const QImage& frame)
{
    if (!screenSessions_.contains(sessionId)) return;
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_.at(i).sessionId != sessionId) continue;
        if (frame.isNull()) screenFrames_.remove(sessionId);
        else screenFrames_.insert(sessionId, frame);
        emit dataChanged(index(i), index(i), {VideoFrame});
        return;
    }
}

void MobileCalls::updatePresentation()
{
    QStringList order;
    QSet<QString> present;
    const QString local = session_ ? session_->localSessionId() : QString();
    QString featured;
    for (const auto& row : rows_) {
        present.insert(row.sessionId);
        order.append(row.sessionId);
        if (featured.isEmpty() && screenSessions_.contains(row.sessionId))
            featured = row.sessionId;
    }
    cameraSessions_.intersect(present);
    screenSessions_.intersect(present);
    for (auto it = screenFrames_.begin(); it != screenFrames_.end();) {
        if (!screenSessions_.contains(it.key())) it = screenFrames_.erase(it);
        else ++it;
    }
    // A DM uses the remote participant as the main tile; a group uses
    // the screen presenter, otherwise stable camera-first ordering.
    if (featured.isEmpty() && rows_.size() == 2) {
        for (const QString& id : order)
            if (id != local) { featured = id; break; }
    }
    std::stable_sort(order.begin(), order.end(), [&](const QString& a, const QString& b) {
        const auto priority = [&](const QString& id) {
            if (id == featured) return 0;
            if (cameraSessions_.contains(id)) return 1;
            return 2;
        };
        return priority(a) < priority(b);
    });
    tileIndices_.clear();
    for (int i = 0; i < order.size(); ++i) tileIndices_.insert(order.at(i), i);
    featuredSessionId_ = featured;
    if (!rows_.isEmpty())
        emit dataChanged(index(0), index(rows_.size() - 1),
                         {LocalParticipant, ScreenSharing, TileIndex});
    emit presentationChanged();
}

void MobileCalls::refresh()
{
    const auto next = manager_.callsSnapshot();
    if (next.state == CallsState::Failed || next.state == CallsState::Leaving)
        elapsed_.invalidate();
    if (next.state == CallsState::Idle) {
        elapsed_.invalidate();
        cameraAvailable_ = cameraEnabled_ = cameraBusy_ = false;
        if (!pending_ && localError_.isEmpty()) title_.clear();
    } else {
        if (next.state == CallsState::Connected && !elapsed_.isValid()) elapsed_.start();
        if (requestedAccount_ != next.accountId || requestedChannel_ != next.channelId
            || title_.isEmpty())
            title_ = session_ ? session_->conversationTitle() : QString();
    }
    snapshot_ = next;
    bool same = rows_.size() == next.participants.size();
    for (int i = 0; same && i < rows_.size(); ++i)
        same = rows_.at(i).sessionId == next.participants.at(i).sessionId;
    if (!same) {
        beginResetModel();
        rows_ = next.participants;
        for (auto it = videoFrames_.begin(); it != videoFrames_.end();) {
            const bool retained = std::any_of(rows_.cbegin(), rows_.cend(),
                [&it](const auto& row) { return row.sessionId == it.key(); });
            if (!retained) it = videoFrames_.erase(it);
            else ++it;
        }
        endResetModel();
        emit countChanged();
    } else {
        for (int i = 0; i < rows_.size(); ++i) {
            const auto& item = next.participants.at(i);
            if (rows_.at(i).userId != item.userId || rows_.at(i).displayName != item.displayName
                || rows_.at(i).microphoneMuted != item.microphoneMuted) {
                rows_[i] = item;
                emit dataChanged(index(i), index(i));
            }
        }
    }
    updatePresentation();
    emit changed();
}

QString MobileCalls::cardAction(const QString& account, const QString& channel,
                                const QString& post, bool ended) const
{
    if (pending_ || (active() && !finished())) return {};
    const auto action = manager_.callCardAction(account, channel, post, ended);
    if (incoming()) {
        auto* source = qobject_cast<Backend*>(incoming_.accountSession.data());
        if (!source || manager_.accountId(*source) != account || incoming_.postId != post
            || incoming_.channelId != channel || action != QLatin1String("accept")) return {};
    }
    return action;
}

void MobileCalls::activateCard(const QString& account, const QString& channel,
                               const QString& title, const QString& post, const QString& action)
{
    if (post.isEmpty() || pending_ || (active() && !finished())) return;
    if (action == QLatin1String("decline")) {
        if (cardAction(account, channel, post, false) != QLatin1String("accept")) return;
        manager_.activateCallCard(account, channel, post, action, this);
        return;
    }
    if (cardAction(account, channel, post, action == QLatin1String("callback")) != action
        || action.isEmpty()) return;
    if (incoming()) {
        if (action == QLatin1String("accept")) answerIncoming(true);
        return;
    }
    requestJoin(account, channel, title, post, action);
}

void MobileCalls::join(const QString& account, const QString& channel, const QString& title)
{
    requestJoin(account, channel, title);
}

void MobileCalls::requestJoin(const QString& account, const QString& channel, const QString& title,
                              const QString& post, const QString& action)
{
    if ((active() && !finished()) || pending_ || incoming()) {
        emit showRequested();
        return;
    }
    if (account.isEmpty() || channel.isEmpty()) return;
    if (finished()) leave();
    requestedAccount_ = account;
    requestedChannel_ = channel;
    title_ = title;
    localError_.clear();
    QMicrophonePermission permission;
    if (qGuiApp->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        beginJoin(account, channel, post, action);
        return;
    }
    pending_ = true;
    const auto generation = ++requestGeneration_;
    emit changed();
    emit showRequested();
    qGuiApp->requestPermission(permission, this,
        [this, generation, account, channel, post, action](const QPermission& result) {
        if (generation != requestGeneration_) return;
        pending_ = false;
        if (result.status() == Qt::PermissionStatus::Granted)
            beginJoin(account, channel, post, action);
        else {
            localError_ = tr("Microphone permission was denied. Allow it in Android app settings.");
            emit changed();
        }
    });
}

void MobileCalls::beginJoin(const QString& account, const QString& channel,
                            const QString& post, const QString& action)
{
    if (qGuiApp->applicationState() == Qt::ApplicationSuspended
        || qGuiApp->applicationState() == Qt::ApplicationHidden) {
        localError_ = tr("Return to MatterLeast before starting a call.");
    } else if (!post.isEmpty()) {
        const auto generation = ++requestGeneration_;
        pending_ = true;
        if (!manager_.activateCallCard(account, channel, post, action, this,
            [this, generation] { return generation == requestGeneration_
                && qGuiApp->applicationState() == Qt::ApplicationActive; },
            [this, generation](bool ok) {
                if (generation != requestGeneration_) return;
                pending_ = false;
                if (!ok) localError_ = tr("This call is no longer available.");
                emit changed();
            })) {
            pending_ = false;
            localError_ = tr("This call is no longer available.");
        }
    } else if (!manager_.joinCall(account, channel) && !active()) {
        localError_ = tr("Could not join this call. Check the server connection.");
    }
    emit changed();
    emit showRequested();
}

void MobileCalls::leave()
{
    if (incoming()) {
        answerIncoming(false);
        return;
    }
    ++requestGeneration_;
    pending_ = false;
    localError_.clear();
    if (active())
        manager_.leaveCall(snapshot_.accountId);
    emit changed();
}

void MobileCalls::setPresentationVisible(bool visible)
{
    if (session_) session_->setVideoPresentationEnabled(visible);
}

void MobileCalls::showAudioRoutes()
{
    if (!connected()) return;
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
        QJniObject::callStaticMethod<void>(
            "io/github/ri0n/matterleast/CallsConnectionService", "showAudioRoutes",
            "(Landroid/content/Context;)V", QNativeInterface::QAndroidApplication::context().object());
        return {};
    });
}

void MobileCalls::toggleCamera()
{
    if (!session_ || !connected() || !cameraAvailable_ || cameraBusy_) return;
    localError_.clear();
    if (cameraEnabled_) {
        cameraBusy_ = true;
        if (!session_->setCameraEnabled(false)) cameraBusy_ = false;
        emit changed();
        return;
    }
    const auto enable = [this, generation = requestGeneration_, call = snapshot_.callId,
                         account = snapshot_.accountId, channel = snapshot_.channelId](bool granted) {
        if (generation != requestGeneration_ || !session_ || !connected()
            || snapshot_.callId != call || snapshot_.accountId != account || snapshot_.channelId != channel) return;
        cameraBusy_ = false;
        if (granted && qGuiApp->applicationState() == Qt::ApplicationActive) {
            cameraBusy_ = true;
            if (!session_->setCameraEnabled(true)) cameraBusy_ = false;
        }
        else if (!granted)
            localError_ = tr("Camera permission was denied. Allow it in Android app settings.");
        emit changed();
    };
    const QCameraPermission permission;
    if (qGuiApp->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        enable(true);
        return;
    }
    cameraBusy_ = true;
    emit changed();
    qGuiApp->requestPermission(permission, this, [enable](const QPermission& result) {
        enable(result.status() == Qt::PermissionStatus::Granted);
    });
}

void MobileCalls::toggleScreen()
{
    if (!session_ || !connected()) return;
    if (screenPending() || screenActive()) {
        session_->stopScreenSharing();
    } else if (screenAvailable() && qGuiApp->applicationState() == Qt::ApplicationActive) {
        localError_.clear();
        session_->startScreenSharing(QStringLiteral("android-system-picker"));
    }
    emit changed();
}

void MobileCalls::switchCamera()
{
    if (session_ && connected() && cameraEnabled_ && !cameraBusy_
        && qGuiApp->applicationState() == Qt::ApplicationActive) {
        cameraBusy_ = true;
        session_->setVideoInputDevice(QStringLiteral("switch"));
        emit changed();
    }
}

void MobileCalls::toggleMute()
{
    if (connected()) manager_.setCallMicrophoneMuted(!muted());
}
} // namespace Mattermost
