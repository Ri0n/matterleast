#include "AccountNotifications.h"

#include <utility>
#include <QDateTime>
#include <QLoggingCategory>
#include <QPointer>
#include <QTimer>
#include "RootNotificationPolicy.h"
#include "DesktopPostFreshnessPolicy.h"
#include "Settings.h"
#include "backend/Backend.h"
#include "backend/PendingPostService.h"
#include "backend/KTalkService.h"
#include "backend/Account.h"
#include "backend/FollowingModel.h"
#include "backend/ConversationsManager.h"
#include "backend/ServerUiService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendUser.h"
#include "chat-area/PostFilterPolicy.h"
#include "options/MLOptions.h"
#include "plugins/PluginManager.h"

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(accountNotificationLog, "mattermost.notifications")

bool soundAllowed(Backend& source)
{
    const auto* user = source.getStorage().loginUser;
    return user && user->status != QLatin1String("dnd");
}
}

AccountNotifications::AccountNotifications(PluginManager& plugins, Visibility visible,
                                           QObject* parent)
    : QObject(parent), plugins_(plugins), visible_(std::move(visible))
{
    connect(&plugins_, &PluginManager::incomingCallStarted,
            this, [this](const IncomingCall& call) { incomingCall(call); });
    connect(&plugins_, &PluginManager::incomingCallMissed,
            this, [this](const IncomingCall& call) { incomingCall(call, true); });
    connect(&plugins_, &PluginManager::outgoingCallDeclined, this,
            [this](const QString& accountId, const QString& channelId, const QString&, const QString&) {
        auto* source = sourceForAccount(accountId);
        if (!source || !soundAllowed(*source)) return;
        const auto* channel = source->getStorage().getChannelById(channelId);
        if (channel && channel->type == BackendChannel::directChannel)
            emit localSoundRequested(SoundEvent::Declined);
    });
    connect(&plugins_, &PluginManager::incomingCallClosed, this,
            [this](const QString& accountId, const QString& callId) {
        if (auto* source = sourceForAccount(accountId)) {
            stopRinging(source, callId);
            emit callClosed(*source, callId);
        }
    });
}

void AccountNotifications::answerIncomingCall(const NotificationTarget& target, bool accept)
{
    auto* source = qobject_cast<Backend*>(target.accountSession.data());
    const auto subscription = subscriptions_.value(source);
    if (!source || target.callId.isEmpty() || !subscription.owner
        || subscription.owner->backend() != source) return;
    plugins_.answerIncomingCall(plugins_.accountId(*source), target.callId, accept);
}

AccountNotifications::~AccountNotifications()
{
    // Disconnect callbacks before the monitor's own members disappear.
    for (const auto& subscription : subscriptions_)
        delete subscription.context;
}

void AccountNotifications::setPersonalMentionDetector(PersonalMentionDetector detector)
{
    personalMention_ = std::move(detector);
}

void AccountNotifications::enableDesktopMessageDelivery(OpenThreadTabDetector detector)
{
    openThreadTab_ = std::move(detector);
}

void AccountNotifications::watch(Account& owner)
{
    auto* session = owner.backend();
    if (!session || subscriptions_.contains(session)) return;
    auto& source = *session;
    // Install the same frontend Markdown recognizer for Activity, independently
    // of mute, visibility and sound delivery decisions.
    owner.following().setPersonalMentionDetector(personalMention_);
    auto* context = new QObject(this);
    subscriptions_.insert(&source, {&owner, &source, context});
    const QPointer<Backend> guard(&source);
    connect(&source, &Backend::onNewPost, context,
            [this, guard, account = QPointer<Account>(&owner)](BackendChannel& channel, const BackendPost& post) {
        if (account && guard && account->backend() == guard.data())
            notify(*account, *guard, channel, post);
    });
    connect(&owner.outbox(), &PendingPostService::postConfirmed, context,
        [this, guard, account = QPointer<Account>(&owner)](const QString&, const QString& serverPostId) {
            if (account && guard && account->backend() == guard.data()
                && !serverPostId.isEmpty() && soundAllowed(*guard))
                emit localSoundRequested(SoundEvent::Sent);
        });
    const auto refreshRinging = [this, guard, account = QPointer<Account>(&owner)] {
        if (!guard || !account || account->backend() != guard.data()) return;
        auto invitations = ringing_.find(guard.data());
        if (invitations == ringing_.end()) return;
        const bool previous = hasAudibleRinging();
        for (auto& invitation : invitations.value()) {
            const auto rule = account->conversations().effectiveNotifications(invitation.channelId);
            invitation.audible = !rule.paused() && !rule.silent() && soundAllowed(*guard);
        }
        if (previous != hasAudibleRinging()) emit ringingChanged(hasAudibleRinging());
    };
    if (auto* user = source.getStorage().loginUser)
        connect(user, &BackendUser::onStatusChanged, context, refreshRinging);
    connect(&owner.conversations(), &ConversationsManager::notificationRulesChanged, context, refreshRinging);
    connect(&owner.conversations(), &ConversationsManager::channelMutedChanged, context, refreshRinging);
    connect(&source, &QObject::destroyed, context, [this, key = &source] {
        unwatch(key);
    });
    connect(&ServerUiService::instance(source), &ServerUiService::ephemeralMessageReceived,
            context, [this](const QString& message) {
        emit notificationRequested(tr("Mattermost"), message, NotificationTarget{}, false);
    });
}

void AccountNotifications::unwatch(const Backend* source)
{
    const auto subscription = subscriptions_.take(source);
    delete subscription.context;
    if (subscription.source)
        emit sessionCleared(*subscription.source);
    const bool wasRinging = hasAudibleRinging();
    ringing_.remove(source);
    if (wasRinging && !hasAudibleRinging()) emit ringingChanged(false);
}

Backend* AccountNotifications::sourceForAccount(const QString& accountId) const
{
    if (accountId.isEmpty()) return nullptr;
    for (const auto& subscription : subscriptions_) {
        if (subscription.source && plugins_.accountId(*subscription.source) == accountId)
            return subscription.source.data();
    }
    return nullptr;
}

void AccountNotifications::incomingCall(const IncomingCall& call, bool missed)
{
    Backend* source = sourceForAccount(call.accountId);
    if (!source || call.id.isEmpty()) return;
    const auto* channel = source->getStorage().getChannelById(call.channelId);
    auto* owner = subscriptions_.value(source).owner.data();
    if (!owner || !channel) return;
    const auto rule = owner->conversations().effectiveNotifications(call.channelId);
    if (rule.paused()) return;
    const auto* caller = source->getStorage().getUserById(call.ownerId);
    const QString callerName = caller ? caller->getDisplayName() : channel->localDisplayName();
    if (missed) {
        // Navigate to the original post, not the expired invitation.
        emit missedCallRequested(tr("Missed call"), callerName,
            {call.channelId, call.postId,
             call.threadId == call.postId ? QString() : call.threadId, {}, source,
             SoundEvent::Missed, !rule.silent() && soundAllowed(*source)});
        return;
    }
    // Account + call ID is the key, not a server-wide call ID alone. A late
    // timeout for a previous invitation cannot stop a replacement.
    const bool audible = !rule.silent() && soundAllowed(*source);
    const quint64 generation = ++callGeneration_;
    const bool wasRinging = hasAudibleRinging();
    ringing_[source].insert(call.id, {generation, audible, call.channelId});
    if (wasRinging != hasAudibleRinging()) emit ringingChanged(!wasRinging);
    QPointer<Backend> guard(source);
    QTimer::singleShot(RingingDurationMs, this, [this, guard, id = call.id, generation] {
        if (guard) stopRinging(guard.data(), id, generation);
    });
    NotificationTarget target{call.channelId, call.postId,
                              call.threadId == call.postId ? QString() : call.threadId,
                              call.id, source};
    target.soundEvent = SoundEvent::IncomingCall;
    target.soundAllowed = audible;
    emit notificationRequested(tr("Incoming audio call"), callerName, target, false);
}

bool AccountNotifications::hasAudibleRinging() const
{
    for (const auto& account : ringing_)
        for (const auto& invitation : account)
            if (invitation.audible) return true;
    return false;
}

void AccountNotifications::stopRinging(Backend* source, const QString& callId,
                                            quint64 generation)
{
    auto account = ringing_.find(source);
    if (account == ringing_.end()) return;
    auto invitation = account->find(callId);
    if (invitation == account->end() || (generation && invitation->generation != generation))
        return;
    const bool wasRinging = hasAudibleRinging();
    account->erase(invitation);
    if (account->isEmpty())
        ringing_.erase(account);
    if (wasRinging && !hasAudibleRinging()) emit ringingChanged(false);
    emit invitationRingingStopped(*source, callId);
}

void AccountNotifications::notify(Account& owner, Backend& source, BackendChannel& channel,
                                      const BackendPost& post)
{
    const bool threadReply = !post.root_id.isEmpty();
    const auto skipped = [threadReply](const char* reason) {
        qCDebug(accountNotificationLog) << "MESSAGE_NOTIFICATION_SKIPPED"
                                       << "reply=" << threadReply << "reason=" << reason;
    };
    qCDebug(accountNotificationLog) << "MESSAGE_NOTIFICATION_RECEIVED" << "reply=" << threadReply;
    if (post.type == QLatin1String("custom_calls")
        && (channel.type == BackendChannel::directChannel
            || channel.type == BackendChannel::groupChannel)
        && plugins_.callsAvailable()) {
        skipped("call-managed");
        return;  // Calls owns the live invitation notification.
    }
    if (post.isOwnPost()) {
        skipped("own-post");
        return;
    }

    const BackendUser* loginUser = source.getStorage().loginUser;
    if (!shouldShowMainTimelinePost(post.type, post.props.toObject(),
                                    loginUser ? loginUser->username : QString())) {
        // Also keep suppressed membership events out of the explicit mention
        // path, not just the desktop notification path.
        skipped("filtered-post-type");
        return;
    }

    auto& sidebar = owner.conversations();
    // ConversationsManager::recordChannelPost() already tracks reply mentions in
    // the thread domain. Never promote a reply mention to a root-channel
    // mention: with CRT enabled this would pin the parent DM in Attention
    // even after the thread's read acknowledgement succeeds.
    // WebSocket recovery may replay historical posted events. Keep the
    // notification-only mention side effect out of stale replay too; actual
    // unread/Attention reconciliation is handled independently in the backend.
    if (!isFreshDesktopPost(post.create_at,
                            static_cast<quint64>(QDateTime::currentMSecsSinceEpoch()))) {
        skipped("not-fresh");
        return;
    }

    // Membership and CRT snapshots expose different read watermarks. Do not
    // use the optimistic local read cursor (or the channel cursor for CRT
    // replies): only server-confirmed progress suppresses a desktop popup.
    const FollowingModel::Entry* threadState = post.root_id.isEmpty()
        ? nullptr : owner.following().findEntry(channel.id, post.root_id);
    const quint64 threadServerReadAt = threadState && threadState->isThread()
        && !threadState->synthetic ? threadState->lastViewedAt : 0;
    const bool rootOnly = sidebar.usesRootUnreadCounts(channel);
    const quint64 channelServerReadAt = sidebar.channelLastServerViewedTime(channel.id);
    if (!isUnreadDesktopPost(post.create_at, threadReply, rootOnly,
                             channelServerReadAt, threadServerReadAt)) {
        qCDebug(accountNotificationLog) << "MESSAGE_NOTIFICATION_READ_BOUNDARY"
            << "rootOnly=" << rootOnly
            << "channelRead=" << (channelServerReadAt != 0 && post.create_at <= channelServerReadAt)
            << "threadRead=" << (threadServerReadAt != 0 && post.create_at <= threadServerReadAt);
        skipped("server-read");
        return;
    }
    if (post.currentUserMentioned && post.root_id.isEmpty()) {
        sidebar.setChannelMentioned(channel.id, true);
    }
    const auto rule = sidebar.effectiveNotifications(channel.id);
    if (rule.paused()) {
        skipped("muted-channel");
        return;
    }

    const bool directConversation = channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel;
    const auto read = [](const QString& key, const QVariant& fallback) {
        return MLOptions::instance()->value(key, fallback);
    };
    // Android retains the legacy checkbox policy until it has a delivery
    // implementation capable of honoring per-category sound settings.
    const auto settings = openThreadTab_ ? messageNotificationDelivery(read)
                                       : legacyNotificationDelivery(read);
    const bool followed = threadState && threadState->isThread() && !threadState->synthetic;
    const bool favorite = sidebar.isChannelFavorite(channel);
    const bool openThreadTab = !post.root_id.isEmpty() && openThreadTab_
        && openThreadTab_(owner, channel.id, post.root_id);
    auto delivery = post.root_id.isEmpty()
        ? rootPostDelivery(directConversation, post.currentUserMentioned,
                           favorite, settings)
        : threadReplyDelivery(post.currentUserMentioned, openThreadTab, followed, settings);
    // Never subscribe the user to unrelated threads by enabling a category.
    if (openThreadTab_ && (!threadReply || delivery != NotificationDelivery::Off)) {
        using Mode = ConversationsManager::NotificationRule::Mode;
        switch (rule.mode) {
        case Mode::AlwaysSound: delivery = NotificationDelivery::PopupAndSound; break;
        case Mode::AlwaysPopup: delivery = NotificationDelivery::PopupOnly; break;
        case Mode::Off: delivery = NotificationDelivery::Off; break;
        case Mode::Silent:
        case Mode::Inherit: break;
        }
    }
    qCDebug(accountNotificationLog) << "MESSAGE_NOTIFICATION_POLICY"
        << "desktop=" << bool(openThreadTab_) << "reply=" << threadReply
        << "mentioned=" << post.currentUserMentioned << "favorite=" << favorite
        << "followed=" << followed << "openThreadTab=" << openThreadTab
        << "delivery=" << int(delivery);
    if (delivery == NotificationDelivery::Off) {
        skipped("delivery-off");
        return;
    }

    // A parent channel, another central tab and a docked/detached thread are
    // independent reading surfaces. Suppress only when this exact destination
    // is visibly presented in its focused window, not merely because a parent
    // channel is selected somewhere in the sidebar.
    if (visible_ && visible_(source, channel.id, post.root_id)) {
        skipped("visible-focused");
        return;
    }

    QString title;
    if (!post.root_id.isEmpty() && openThreadTab && !followed && !post.currentUserMentioned) {
        title = tr("%1 replied in a thread").arg(post.getDisplayAuthorName());
    } else if (!post.root_id.isEmpty()) {
        title = post.getDisplayAuthorName()
            + (post.currentUserMentioned
                ? " mentioned you in a thread"
                : " replied in a followed thread");
    } else if (channel.type == BackendChannel::directChannel) {
        title = post.getDisplayAuthorName() + " messaged you";
    } else {
        title = post.getDisplayAuthorName() + " posted in '" + channel.localDisplayName() + "'";
    }

    const bool ktalk = KTalkService::supports(post);
    const bool personal = !ktalk && post.currentUserMentioned && loginUser
        && personalMention_ && personalMention_(post.message, loginUser->username);
    NotificationTarget target{channel.id, post.id, post.root_id, {}, &source};
    target.soundEvent = postSoundEvent(ktalk, post.currentUserMentioned, personal, favorite);
    target.soundAllowed = !rule.silent() && delivery == NotificationDelivery::PopupAndSound && soundAllowed(source);
    qCDebug(accountNotificationLog) << "MESSAGE_NOTIFICATION_REQUESTED"
                                   << "soundAllowed=" << target.soundAllowed;
    emit notificationRequested(title, post.message, target, true);
}


} // namespace Mattermost
