// SPDX-License-Identifier: MIT
#include "MobileCalls.h"
#include "plugins/PluginManager.h"

#include <QGuiApplication>
#include <QPermissions>

namespace Mattermost {
using MatterLeast::PluginApi::CallsState;

MobileCalls::MobileCalls(PluginManager& manager, CallsSession& session)
    : manager_(manager), session_(&session)
{
    connect(&manager_, &PluginManager::callsSnapshotChanged, this, &MobileCalls::refresh);
    connect(&session, &CallsSession::callOpened, this, &MobileCalls::showRequested);
    connect(&session, &CallsSession::participantSpeakingChanged, this,
            [this](const QString& id, bool) {
        for (int i = 0; i < rows_.size(); ++i)
            if (rows_.at(i).sessionId == id) {
                emit dataChanged(index(i), index(i), {Speaking});
                break;
            }
    });
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
        // No foreground service/background-capture contract in this MVP.
        if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden)
            if (active()) leave();
    });
    refresh();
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
    default: return {};
    }
}

QHash<int, QByteArray> MobileCalls::roleNames() const
{
    return {{UserId, "userId"}, {DisplayName, "displayName"}, {Muted, "microphoneMuted"},
            {Speaking, "speaking"}};
}

bool MobileCalls::active() const { return snapshot_.state != CallsState::Idle; }
bool MobileCalls::connected() const { return snapshot_.state == CallsState::Connected; }

QString MobileCalls::status() const
{
    if (pending_) return tr("Waiting for microphone permission…");
    switch (snapshot_.state) {
    case CallsState::Connecting: return tr("Connecting…");
    case CallsState::Connected: return tr("Connected");
    case CallsState::Leaving: return tr("Leaving…");
    case CallsState::Failed: return tr("Call failed");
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

void MobileCalls::refresh()
{
    const auto next = manager_.callsSnapshot();
    if (next.state == CallsState::Idle) {
        elapsed_.invalidate();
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
    emit changed();
}

void MobileCalls::join(const QString& account, const QString& channel, const QString& title)
{
    if (active() || pending_) {
        emit showRequested();
        return;
    }
    if (account.isEmpty() || channel.isEmpty()) return;
    requestedAccount_ = account;
    requestedChannel_ = channel;
    title_ = title;
    localError_.clear();
    QMicrophonePermission permission;
    if (qGuiApp->checkPermission(permission) == Qt::PermissionStatus::Granted) {
        beginJoin(account, channel);
        return;
    }
    pending_ = true;
    const auto generation = ++requestGeneration_;
    emit changed();
    emit showRequested();
    qGuiApp->requestPermission(permission, this,
        [this, generation, account, channel](const QPermission& result) {
        if (generation != requestGeneration_) return;
        pending_ = false;
        if (result.status() == Qt::PermissionStatus::Granted)
            beginJoin(account, channel);
        else {
            localError_ = tr("Microphone permission was denied. Allow it in Android app settings.");
            emit changed();
        }
    });
}

void MobileCalls::beginJoin(const QString& account, const QString& channel)
{
    if (qGuiApp->applicationState() == Qt::ApplicationSuspended
        || qGuiApp->applicationState() == Qt::ApplicationHidden) {
        localError_ = tr("Return to MatterLeast before starting a call.");
    } else if (!manager_.joinCall(account, channel) && !active()) {
        localError_ = tr("Could not join this call. Check the server connection.");
    }
    emit changed();
    emit showRequested();
}

void MobileCalls::leave()
{
    ++requestGeneration_;
    pending_ = false;
    localError_.clear();
    if (active())
        manager_.leaveCall(snapshot_.accountId);
    emit changed();
}

void MobileCalls::toggleMute()
{
    if (connected()) manager_.setCallMicrophoneMuted(!muted());
}
} // namespace Mattermost
