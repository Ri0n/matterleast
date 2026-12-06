#include "PluginManager.h"

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"

#include <QDateTime>

#include <algorithm>
#include <utility>

namespace Mattermost {

using MatterLeast::PluginApi::CallsState;

namespace {
constexpr auto CallsPrefix = "custom_com.mattermost.calls_";
constexpr auto CallsApiRoot = "plugins/com.mattermost.calls/";
constexpr qint64 InvitationFreshnessMs = 60000;

bool isRecentStart(qint64 startAt)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    return startAt >= now - InvitationFreshnessMs && startAt <= now + InvitationFreshnessMs;
}
}

QString PluginManager::incomingKey(const QString& accountId, const QString& channelId)
{
    // Account identifiers and server channel IDs are never interchangeable.
    return accountId + QChar(0x1f) + channelId;
}

void PluginManager::handleIncomingCallEvent(const QString& accountId,
                                            const QString& name, const QJsonObject& data,
                                            const QJsonObject& broadcast)
{
    Backend* backend = backendForAccount(accountId);
    if (!backend) return;
    const QString event = name.mid(int(qstrlen(CallsPrefix)));
    QString channelId = data.value(QStringLiteral("channelID")).toString();
    if (channelId.isEmpty()) {
        channelId = broadcast.value(QStringLiteral("channel_id")).toString();
    }
    if (event == QLatin1String("user_dismissed_notification")) {
        if (data.value(QStringLiteral("userID")).toString() != backend->getLoginUser().id) {
            return;
        }
        const QString id = data.value(QStringLiteral("callID")).toString();
        for (const auto& invitation : std::as_const(incomingCalls_)) {
            if (invitation.call.accountId == accountId && invitation.call.id == id) {
                closeIncomingCall(accountId, invitation.call.channelId);
                break;
            }
        }
        return;
    }
    if (event == QLatin1String("call_end")) {
        endIncomingCall(accountId, channelId);
        return;
    }
    if (event != QLatin1String("call_start")) {
        return;
    }

    IncomingCall call {
        accountId,
        data.value(QStringLiteral("id")).toString(),
        channelId,
        data.value(QStringLiteral("post_id")).toString(),
        data.value(QStringLiteral("thread_id")).toString(),
        data.value(QStringLiteral("owner_id")).toString(),
    };
    const qint64 startAt = data.value(QStringLiteral("start_at")).toVariant().toLongLong();
    if (call.id.isEmpty() || channelId.isEmpty() || call.postId.isEmpty()
        || call.ownerId.isEmpty() || !isRecentStart(startAt)) {
        return;
    }

    const auto previous = incomingCalls_.constFind(incomingKey(accountId, channelId));
    if (previous != incomingCalls_.cend()
        && (previous->call.id == call.id || previous->startAt > startAt)) {
        return;
    }

    endIncomingCall(accountId, channelId);
    const auto session = callsSnapshot();
    if (call.ownerId == backend->getLoginUser().id
        || (session.accountId == accountId && session.channelId == channelId
            && (session.state == CallsState::Connecting
                                               || session.state == CallsState::Connected))) {
        return;
    }
    incomingCalls_.insert(incomingKey(accountId, channelId), {std::move(call), startAt});
    announceIncomingCall(accountId, channelId);
}

void PluginManager::reconcileIncomingCall(const QString& accountId, const QString& channelId,
                                          const QString& postId)
{
    auto* backend = backendForAccount(accountId);
    if (!backend || !backend->loggedIn() || !callsAvailable()
        || channelId.isEmpty() || postId.isEmpty()) return;
    const auto previous = incomingCalls_.constFind(incomingKey(accountId, channelId));
    if (previous != incomingCalls_.cend() && previous->call.postId == postId) return;
    const QPointer<Backend> owner(backend);
    const auto generation = incomingCallsGeneration_;
    const auto accountGeneration = incomingCallsAccountGeneration_.value(accountId);
    backend->requestCallsPlugin(QStringLiteral("GET"), QLatin1String(CallsApiRoot) + channelId,
        {}, this, [this, owner, generation, accountGeneration, accountId, channelId, postId]
        (int status, const QJsonObject& response) {
            if (!owner || backendForAccount(accountId) != owner.data() || !owner->loggedIn()
                || generation != incomingCallsGeneration_
                || accountGeneration != incomingCallsAccountGeneration_.value(accountId)
                || status < 200 || status >= 300 || !callsAvailable()) return;
            auto active = response.value(QStringLiteral("call")).toObject();
            const auto user = owner->getLoginUser().id;
            if (active.value(QStringLiteral("post_id")).toString() != postId
                || active.value(QStringLiteral("dismissed_notification")).toObject().value(user).toBool()
                || !isRecentStart(active.value(QStringLiteral("start_at")).toVariant().toLongLong())) return;
            // Only the server-confirmed object enters the existing invitation
            // path; that path owns dedup, owner checks and DM/GM admission.
            active.insert(QStringLiteral("channelID"), channelId);
            handleIncomingCallEvent(accountId, QLatin1String(CallsPrefix) + QStringLiteral("call_start"),
                                    active, {});
        });
}

void PluginManager::announceIncomingCall(const QString& accountId,
                                         const QString& channelId)
{
    auto invitation = incomingCalls_.find(incomingKey(accountId, channelId));
    if (invitation == incomingCalls_.end() || !invitation->pending || invitation->announced) {
        return;
    }

    if (!isRecentStart(invitation->startAt)) {
        incomingCalls_.erase(invitation);
        return;
    }
    Backend* backend = backendForAccount(accountId);
    if (!backend) {
        incomingCalls_.erase(invitation);
        return;
    }
    const auto* channel = backend->getStorage().getChannelById(channelId);
    if (!channel) {
        return; // A first DM may still be materializing from its post event.
    }
    if (channel->type != BackendChannel::directChannel
        && channel->type != BackendChannel::groupChannel) {
        incomingCalls_.erase(invitation);
        return;
    }

    invitation->announced = true;
    const auto call = invitation->call;
    emit incomingCallStarted(call);
}

QString PluginManager::incomingCallForPost(const QString& accountId,
                                           const QString& postId) const
{
    for (const auto& invitation : incomingCalls_) {
        if (invitation.call.accountId == accountId && invitation.pending
            && invitation.announced && invitation.call.postId == postId) {
            return invitation.call.id;
        }
    }
    return {};
}

QString PluginManager::callCardAction(const QString& accountId, const QString& channelId,
                                      const QString& postId, bool ended) const
{
    auto* backend = backendForAccount(accountId);
    if (!callsAvailable() || !backend || !backend->loggedIn() || postId.isEmpty()
        || callsSnapshot().state != CallsState::Idle) return {};
    const auto* channel = backend->getStorage().getChannelById(channelId);
    if (!channel) return {};
    if (ended) {
        return channel->type == BackendChannel::directChannel || channel->type == BackendChannel::groupChannel
            ? QStringLiteral("callback") : QString();
    }
    return incomingCallForPost(accountId, postId).isEmpty()
        ? QStringLiteral("join") : QStringLiteral("accept");
}

bool PluginManager::activateCallCard(const QString& accountId, const QString& channelId,
                                     const QString& postId, const QString& action,
                                     QObject* context, std::function<bool()> stillWanted,
                                     std::function<void(bool)> completed)
{
    auto* backend = backendForAccount(accountId);
    if (!context || !backend || !backend->loggedIn() || !callsAvailable()) return false;
    if (action == QLatin1String("accept") || action == QLatin1String("decline")) {
        const auto callId = incomingCallForPost(accountId, postId);
        if (callId.isEmpty() || (action == QLatin1String("accept")
                                && callsSnapshot().state != CallsState::Idle)) return false;
        answerIncomingCall(accountId, callId, action == QLatin1String("accept"));
        if (completed) completed(true);
        return true;
    }
    if (action != QLatin1String("join") && action != QLatin1String("callback")) return false;
    if (callCardAction(accountId, channelId, postId, action == QLatin1String("callback")) != action)
        return false;
    const QPointer<Backend> owner(backend);
    const QPointer<QObject> lifetime(context);
    backend->requestCallsPlugin(QStringLiteral("GET"), QLatin1String(CallsApiRoot) + channelId,
        {}, context, [this, owner, lifetime, accountId, channelId, postId, action,
                      stillWanted = std::move(stillWanted), completed = std::move(completed)]
                     (int status, const QJsonObject& response) {
        if (!lifetime) return;
        if (stillWanted && !stillWanted()) {
            if (completed) completed(false);
            return;
        }
        bool ok = false;
        if (owner && backendForAccount(accountId) == owner.data() && callsAvailable()
            && callsSnapshot().state == CallsState::Idle && status >= 200 && status < 300) {
            const auto active = response.value(QStringLiteral("call")).toObject();
            const auto id = active.value(QStringLiteral("id")).toString();
            if (action == QLatin1String("join") && !id.isEmpty()
                && active.value(QStringLiteral("post_id")).toString() == postId) {
                joiningIncomingCallId_ = id;
                ok = joinCall(accountId, channelId);
                if (!ok) joiningIncomingCallId_.clear();
            } else if (action == QLatin1String("callback") && id.isEmpty()) {
                ok = startCall(accountId, channelId);
            }
        }
        if (lifetime && completed) completed(ok);
    });
    return true;
}

void PluginManager::answerIncomingCall(const QString& accountId,
                                       const QString& callId, bool accept)
{
    Backend* backend = backendForAccount(accountId);
    if (!backend || callId.isEmpty() || !callsAvailable() || !backend->loggedIn()
        || (accept && callsSnapshot().state != CallsState::Idle)) {
        return;
    }

    auto invitation = std::find_if(incomingCalls_.begin(), incomingCalls_.end(),
                                   [&callId, &accountId](const IncomingInvitation& item) {
        return item.call.accountId == accountId && item.pending
            && item.announced && item.call.id == callId;
    });
    if (invitation == incomingCalls_.end() || (accept && invitation->checking)) {
        return;
    }
    const QString channelId = invitation->call.channelId;
    const auto generation = incomingCallsGeneration_;
    const auto accountGeneration = incomingCallsAccountGeneration_.value(accountId);
    if (accept) {
        invitation->checking = true;
    } else {
        closeIncomingCall(accountId, channelId);
    }

    // Both server actions address the channel. Verify the invitation's ID so
    // an outdated action cannot knowingly start or dismiss a different call.
    backend->requestCallsPlugin(QStringLiteral("GET"),
        QLatin1String(CallsApiRoot) + channelId, {}, this,
        [this, accountId, callId, channelId, accept, generation, accountGeneration](int status,
               const QJsonObject& response) {
        if (!backendForAccount(accountId)) return;
        auto current = incomingCalls_.find(incomingKey(accountId, channelId));
        if (generation != incomingCallsGeneration_
            || accountGeneration != incomingCallsAccountGeneration_.value(accountId)
            || current == incomingCalls_.end()
            || current->call.id != callId || current->pending != accept) {
            return;
        }
        current->checking = false;
        if (status < 200 || status >= 300) {
            return;
        }
        const auto active = response.value(QStringLiteral("call")).toObject();
        if (active.value(QStringLiteral("id")).toString() != callId) {
            endIncomingCall(accountId, channelId);
            return;
        }

        if (!accept) {
            backendForAccount(accountId)->requestCallsPlugin(QStringLiteral("POST"),
                QLatin1String(CallsApiRoot) + QStringLiteral("calls/%1/dismiss-notification").arg(channelId),
                {}, this, [](int, const QJsonObject&) {});
        } else if (callsSnapshot().state == CallsState::Idle) {
            // The provider can still be waiting for ICE configuration after
            // joinCall(). An end event for this invitation cancels that join.
            joiningIncomingCallId_ = callId;
            if (!joinCall(accountId, channelId)) {
                joiningIncomingCallId_.clear();
            }
        }
    });
}

void PluginManager::closeIncomingCall(const QString& accountId,
                                      const QString& channelId)
{
    const auto call = incomingCalls_.find(incomingKey(accountId, channelId));
    if (call != incomingCalls_.end() && call->pending) {
        call->pending = false;
        if (call->announced) {
            const QString id = call->call.id;
            emit incomingCallClosed(accountId, id);
        }
    }
}

void PluginManager::endIncomingCall(const QString& accountId,
                                    const QString& channelId)
{
    const auto invitation = incomingCalls_.take(incomingKey(accountId, channelId));
    if (invitation.call.id.isEmpty()) {
        return;
    }
    if (joiningIncomingCallId_ == invitation.call.id
        && callsSnapshot().accountId == accountId) {
        joiningIncomingCallId_.clear();
        leaveCall(accountId);
    }
    if (invitation.pending && invitation.announced) {
        emit incomingCallClosed(accountId, invitation.call.id);
    }
}

void PluginManager::handleIncomingCallSnapshot()
{
    const auto snapshot = callsSnapshot();
    if (!joiningIncomingCallId_.isEmpty() && !snapshot.callId.isEmpty()
        && snapshot.callId != joiningIncomingCallId_) {
        joiningIncomingCallId_.clear();
        leaveCall(snapshot.accountId);
        return;
    }
    if (snapshot.state != CallsState::Connecting) {
        joiningIncomingCallId_.clear();
    }
    if (snapshot.state == CallsState::Connecting || snapshot.state == CallsState::Connected) {
        closeIncomingCall(snapshot.accountId, snapshot.channelId);
    }
}

void PluginManager::clearIncomingCalls(const QString& accountId)
{
    if (accountId.isEmpty()) ++incomingCallsGeneration_;
    else ++incomingCallsAccountGeneration_[accountId];
    const auto snapshot = callsSnapshot();
    if (!joiningIncomingCallId_.isEmpty()
        && (accountId.isEmpty() || snapshot.accountId == accountId)) {
        joiningIncomingCallId_.clear();
        if (!snapshot.accountId.isEmpty()) leaveCall(snapshot.accountId);
    }
    for (auto it = incomingCalls_.begin(); it != incomingCalls_.end();) {
        if (!accountId.isEmpty() && it->call.accountId != accountId) {
            ++it;
            continue;
        }
        const IncomingInvitation invitation = it.value();
        it = incomingCalls_.erase(it);
        if (invitation.pending && invitation.announced) {
            emit incomingCallClosed(invitation.call.accountId, invitation.call.id);
        }
    }
}

} // namespace Mattermost
