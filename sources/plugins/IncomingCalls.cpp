#include "PluginManager.h"
#include "IncomingCallState.h"

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"

#include <QDateTime>
#include <QDebug>

#include <algorithm>
#include <utility>

namespace Mattermost {

using MatterLeast::PluginApi::CallsState;

namespace {
constexpr auto CallsPrefix = "custom_com.mattermost.calls_";
constexpr auto CallsApiRoot = "plugins/com.mattermost.calls/";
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
        // A dismiss event can precede the REST reconciliation response.
        if (!channelId.isEmpty()) {
            callReconciliations_.remove(incomingKey(accountId, channelId));
        } else {
            for (auto it = callReconciliations_.begin(); it != callReconciliations_.end();) {
                if (it.key().startsWith(accountId + QChar(0x1f)))
                    it = callReconciliations_.erase(it);
                else ++it;
            }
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
        // The event contains no call identity. A stale end must not dismiss
        // a newer invitation or cancel its join. Exact terminal post events
        // still take the immediate path in PluginManager.
        const auto key = incomingKey(accountId, channelId);
        const auto pending = incomingCalls_.constFind(key);
        const auto expected = pending != incomingCalls_.cend() ? pending->call.id
            : joiningCall_.accountId == accountId && joiningCall_.channelId == channelId
                ? joiningCall_.id : QString();
        if (expected.isEmpty() || channelId.isEmpty()) return;
        const QPointer<Backend> owner(backend);
        const auto generation = incomingCallsGeneration_;
        const auto accountGeneration = incomingCallsAccountGeneration_.value(accountId);
        backend->requestCallsPlugin(QStringLiteral("GET"), QLatin1String(CallsApiRoot) + channelId,
            {}, this, [this, owner, accountId, channelId, key, expected, generation, accountGeneration]
            (int status, const QJsonObject& response) {
                if (!owner || backendForAccount(accountId) != owner.data()
                    || generation != incomingCallsGeneration_
                    || accountGeneration != incomingCallsAccountGeneration_.value(accountId)
                    || !confirmedCallAbsent(status, response, expected)) return;
                if (joiningCall_.accountId == accountId && joiningCall_.channelId == channelId
                    && joiningCall_.id == expected)
                    cancelExpectedJoin(accountId, channelId);
                const auto current = incomingCalls_.constFind(key);
                if (current != incomingCalls_.cend() && current->call.id == expected)
                    endIncomingCall(accountId, channelId, true);
            });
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
        || call.ownerId.isEmpty() || !recentIncomingCallStart(startAt)) {
        return;
    }

    const auto previous = incomingCalls_.constFind(incomingKey(accountId, channelId));
    if (previous != incomingCalls_.cend()
        && (previous->call.id == call.id || previous->startAt > startAt)) {
        return;
    }

    callReconciliations_.remove(incomingKey(accountId, channelId));
    if (joiningCall_.accountId == accountId && joiningCall_.channelId == channelId
        && joiningCall_.id != call.id) cancelExpectedJoin(accountId, channelId);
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
    if (previous != incomingCalls_.cend() && previous->call.postId == postId) {
        announceIncomingCall(accountId, channelId);
        return;
    }
    const auto key = incomingKey(accountId, channelId);
    const auto existing = callReconciliations_.constFind(key);
    if (existing != callReconciliations_.cend() && existing->postId == postId) return;
    const auto serial = ++callReconciliationSerial_;
    callReconciliations_.insert(key, {postId, serial});
    const QPointer<Backend> owner(backend);
    const auto generation = incomingCallsGeneration_;
    const auto accountGeneration = incomingCallsAccountGeneration_.value(accountId);
    backend->requestCallsPlugin(QStringLiteral("GET"), QLatin1String(CallsApiRoot) + channelId,
        {}, this, [this, owner, generation, accountGeneration, accountId, channelId, postId, key, serial]
        (int status, const QJsonObject& response) {
            const auto request = callReconciliations_.constFind(key);
            if (request == callReconciliations_.cend() || request->serial != serial) return;
            callReconciliations_.remove(key);
            if (!owner || backendForAccount(accountId) != owner.data() || !owner->loggedIn()
                || generation != incomingCallsGeneration_
                || accountGeneration != incomingCallsAccountGeneration_.value(accountId)
                || status < 200 || status >= 300 || !callsAvailable()) return;
            auto active = response.value(QStringLiteral("call")).toObject();
            const auto user = owner->getLoginUser().id;
            if (!verifiedIncomingCallState(active, user, postId)) return;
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

    if (!recentIncomingCallStart(invitation->startAt)) {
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
        || !MatterLeast::PluginApi::canStartCall(callsSnapshot().state)) return {};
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
                                && !MatterLeast::PluginApi::canStartCall(callsSnapshot().state))) return false;
        answerIncomingCall(accountId, callId, action == QLatin1String("accept"));
        if (completed) completed(true);
        return true;
    }
    if (action != QLatin1String("join") && action != QLatin1String("callback")) return false;
    if (callCardAction(accountId, channelId, postId, action == QLatin1String("callback")) != action)
        return false;
    const QPointer<Backend> owner(backend);
    const QPointer<QObject> lifetime(context);
    const QPointer<PluginManager> manager(this);
    const auto generation = incomingCallsGeneration_;
    const auto accountGeneration = incomingCallsAccountGeneration_.value(accountId);
    backend->requestCallsPlugin(QStringLiteral("GET"), QLatin1String(CallsApiRoot) + channelId,
        {}, context, [this, manager, owner, lifetime, accountId, channelId, postId, action,
                      generation, accountGeneration, stillWanted = std::move(stillWanted), completed = std::move(completed)]
                     (int status, const QJsonObject& response) {
        if (!lifetime) return;
        if (!manager || generation != incomingCallsGeneration_
            || accountGeneration != incomingCallsAccountGeneration_.value(accountId)
            || (stillWanted && !stillWanted())) {
            if (completed) completed(false);
            return;
        }
        bool ok = false;
        if (owner && backendForAccount(accountId) == owner.data() && status >= 200 && status < 300
            && callCardAction(accountId, channelId, postId, action == QLatin1String("callback")) == action) {
            const auto active = response.value(QStringLiteral("call")).toObject();
            const auto id = active.value(QStringLiteral("id")).toString();
            if (action == QLatin1String("join") && !id.isEmpty()
                && active.value(QStringLiteral("post_id")).toString() == postId
                && prepareCallAdmission()) {
                joiningCall_ = {accountId, id, channelId, postId, {}, {}};
                ok = joinCall(accountId, channelId);
                if (!ok) joiningCall_ = {};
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
        || (accept && !MatterLeast::PluginApi::canStartCall(callsSnapshot().state))) {
        if (accept) emit incomingCallAnswerFailed(accountId, callId);
        return;
    }

    auto invitation = std::find_if(incomingCalls_.begin(), incomingCalls_.end(),
                                   [&callId, &accountId](const IncomingInvitation& item) {
        return item.call.accountId == accountId && item.pending
            && item.announced && item.call.id == callId;
    });
    if (invitation == incomingCalls_.end()) {
        if (accept) emit incomingCallAnswerFailed(accountId, callId);
        return;
    }
    if (accept && invitation->checking) return;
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
            if (accept) emit incomingCallAnswerFailed(accountId, callId);
            return;
        }
        const auto active = response.value(QStringLiteral("call")).toObject();
        if (active.value(QStringLiteral("id")).toString() != callId) {
            endIncomingCall(accountId, channelId);
            return;
        }

        if (!accept) {
            auto* source = backendForAccount(accountId);
            const auto* channel = source->getStorage().getChannelById(channelId);
            const bool direct = channel && channel->type == BackendChannel::directChannel;
            const QPointer<Backend> owner(source);
            // Only a DM decline ends the call for the other party. Group
            // invitations retain the original dismiss-notification behavior.
            source->requestCallsPlugin(QStringLiteral("POST"),
                declineIncomingCallPath(channelId, direct), {}, this,
                [this, owner, accountId, callId, channelId, generation,
                 accountGeneration, direct](int code, const QJsonObject&) {
                if (code >= 200 && code < 300) return;
                if (!owner || backendForAccount(accountId) != owner.data()
                    || generation != incomingCallsGeneration_
                    || accountGeneration != incomingCallsAccountGeneration_.value(accountId))
                    return;
                if (!direct || code != 404) {
                    qWarning() << "Calls invitation dismissal failed, HTTP" << code;
                    return;
                }
                // A missing route on an older plugin is a definitive failure,
                // unlike a timeout or 5xx. Verify the same call again before
                // the channel-scoped compatibility request.
                const auto current = incomingCalls_.constFind(incomingKey(accountId, channelId));
                if (current == incomingCalls_.cend() || current->pending
                    || current->call.id != callId) return;
                owner->requestCallsPlugin(QStringLiteral("GET"), QLatin1String(CallsApiRoot) + channelId,
                    {}, this, [this, owner, accountId, channelId, callId, generation,
                               accountGeneration](int status, const QJsonObject& response) {
                    if (!owner || backendForAccount(accountId) != owner.data()
                        || generation != incomingCallsGeneration_
                        || accountGeneration != incomingCallsAccountGeneration_.value(accountId)
                        || status < 200 || status >= 300) return;
                    const auto current = incomingCalls_.constFind(incomingKey(accountId, channelId));
                    if (current == incomingCalls_.cend() || current->pending
                        || current->call.id != callId
                        || response.value(QStringLiteral("call")).toObject()
                               .value(QStringLiteral("id")).toString() != callId) return;
                    owner->requestCallsPlugin(QStringLiteral("POST"), dismissIncomingCallPath(channelId),
                        {}, this, [](int result, const QJsonObject&) {
                        if (result < 200 || result >= 300)
                            qWarning() << "Calls invitation dismissal failed, HTTP" << result;
                    });
                });
            });
        } else if (MatterLeast::PluginApi::canStartCall(callsSnapshot().state)) {
            // Retire an old terminal result before arming the new expected
            // join. Its Idle/Leaving signals must not cancel this invitation.
            const auto invitation = current->call;
            if (!prepareCallAdmission()) {
                emit incomingCallAnswerFailed(accountId, callId);
                return;
            }
            const auto live = incomingCalls_.constFind(incomingKey(accountId, channelId));
            if (live == incomingCalls_.cend() || !live->pending || live->call.id != callId) {
                emit incomingCallAnswerFailed(accountId, callId);
                return;
            }
            // An end event during ICE configuration cancels the new join.
            joiningCall_ = invitation;
            if (!joinCall(accountId, channelId)) {
                joiningCall_ = {};
                emit incomingCallAnswerFailed(accountId, callId);
            }
        } else {
            emit incomingCallAnswerFailed(accountId, callId);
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
                                    const QString& channelId, bool serverEnded)
{
    const auto invitation = incomingCalls_.take(incomingKey(accountId, channelId));
    if (invitation.call.id.isEmpty()) {
        return;
    }
    if (joiningCall_.id == invitation.call.id)
        cancelExpectedJoin(accountId, channelId);
    if (invitation.pending && invitation.announced) {
        emit incomingCallClosed(accountId, invitation.call.id);
        // Only authoritative end of a still-pending invitation is a missed
        // call. Decline, joining, replacement and session loss are not.
        if (serverEnded) emit incomingCallMissed(invitation.call);
    }
}

void PluginManager::cancelExpectedJoin(const QString& accountId, const QString& channelId)
{
    if (joiningCall_.id.isEmpty() || joiningCall_.accountId != accountId
        || joiningCall_.channelId != channelId) return;
    const auto snapshot = callsSnapshot();
    const bool matching = snapshot.accountId == accountId && snapshot.channelId == channelId;
    joiningCall_ = {};
    if (matching) leaveCall(snapshot.accountId);
}

void PluginManager::handleIncomingCallSnapshot()
{
    const auto snapshot = callsSnapshot();
    if (!joiningCall_.id.isEmpty()) {
        if (snapshot.accountId != joiningCall_.accountId || snapshot.channelId != joiningCall_.channelId
            || (snapshot.state != CallsState::Connecting && snapshot.state != CallsState::Connected)) {
            joiningCall_ = {};
        } else if (!snapshot.callId.isEmpty()) {
            if (snapshot.callId != joiningCall_.id) {
                cancelExpectedJoin(snapshot.accountId, snapshot.channelId);
                return;
            }
            if (snapshot.state == CallsState::Connected) joiningCall_ = {};
        }
    }
    if (snapshot.state == CallsState::Connecting || snapshot.state == CallsState::Connected) {
        closeIncomingCall(snapshot.accountId, snapshot.channelId);
    }
}

void PluginManager::clearIncomingCalls(const QString& accountId)
{
    if (accountId.isEmpty()) ++incomingCallsGeneration_;
    else ++incomingCallsAccountGeneration_[accountId];
    for (auto it = callReconciliations_.begin(); it != callReconciliations_.end();) {
        if (accountId.isEmpty() || it.key().startsWith(accountId + QChar(0x1f)))
            it = callReconciliations_.erase(it);
        else ++it;
    }
    if (!joiningCall_.id.isEmpty() && (accountId.isEmpty() || joiningCall_.accountId == accountId))
        cancelExpectedJoin(joiningCall_.accountId, joiningCall_.channelId);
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
