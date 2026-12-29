/**
 * @file ConversationsManager.cpp
 * @brief Mattermost sidebar categories and per-channel notification state.
 */

#include "ConversationsManager.h"
#include "SidebarConversationSearchPolicy.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QDateTime>
#include "options/MLOptions.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

#include "backend/Backend.h"
#include "backend/UserPreferencesSync.h"
#include "backend/ReadReceiptService.h"
#include "backend/DeletedUnreadPostPolicy.h"
#include "backend/NetworkRequest.h"
#include "backend/SidebarCategoryOrderPolicy.h"
#include "backend/PostUnreadRequest.h"
#include "backend/PostVisibilityPolicy.h"
#include "backend/QByteArrayCreator.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {

namespace {

Q_LOGGING_CATEGORY(lcRootRead, "mattermost.activity.trace", QtWarningMsg)

const QString channelOpenTimeCategory = QStringLiteral("channel_open_time");
const QString channelApproximateViewTimeCategory = QStringLiteral("channel_approximate_view_time");
const QString displaySettingsCategory = QStringLiteral("display_settings");
const QString collapsedReplyThreadsName = QStringLiteral("collapsed_reply_threads");
const QString sidebarSettingsCategory = QStringLiteral("sidebar_settings");
const QString visibleDirectMessagesName = QStringLiteral("limit_visible_dms_gms");
const QString directChannelShowCategory = QStringLiteral("direct_channel_show");
const QString groupChannelShowCategory = QStringLiteral("group_channel_show");
constexpr int defaultVisibleDirectMessages = 40;

} // namespace

ConversationsManager::ConversationsManager(Storage& storage, QObject* parent)
    : QObject(parent), storage_(storage)
{
    // Register before external observers so even synchronous queue reads see
    // the updated index. The tracker remains authoritative for unread state.
    connect(this, &ConversationsManager::channelActivityChanged, this, [this](const QString& id) {
        if (activityTracker.isUnread(id))
            unreadIds_.insert(id);
        else
            unreadIds_.remove(id);
    });
}

ConversationsManager::~ConversationsManager()
{
    if (backend)
        detachBackend(*backend);
}

void ConversationsManager::setBackend(Backend* session)
{
    if (backend == session || (session && &session->getStorage() != &storage_))
        return;
    if (backend)
        detachBackend(*backend);
    if (!session)
        return;
    backend = session;
    sessionConnections = new QObject(this);
    httpConnector = new HTTPConnector(&session->networkSession());
    httpConnector->setParent(session);
    connect(httpConnector.data(), &HTTPConnector::onNetworkError,
            session, &Backend::onNetworkError);
    connect(httpConnector.data(), &HTTPConnector::onHttpError,
            session, &Backend::onHttpError);
    auto* context = sessionConnections.data();
    connect(&session->preferences(), &UserPreferencesSync::snapshotReceived, context,
            [this](const QJsonArray& values) { applyChannelPreferences(values); });
    connect(&session->preferences(), &UserPreferencesSync::changed, context,
            [this, session](const QJsonArray& values, bool deleted) {
        if (session->preferences().loaded())
            applyChannelPreferences(values, false, deleted);
    });
    connect(session, &Backend::sessionEnding, context,
            [this, session] { detachBackend(*session); });
    connect(session, &Backend::realtimeGapCatalogRecovered, context, [this] {
        activityTracker.beginMembershipEpoch();
        ++membershipRequestGeneration;
        ++catalogSnapshotGeneration;
        membershipsLoading = false;
        invalidateCachedReads();
    });
    connect(session, &Backend::serverChannelActivitySnapshot, context,
            [this](const QJsonArray& memberships) { applyChannelMemberships(memberships, true); });
    connect(session, &Backend::serverChannelViewed, context,
            [this](const BackendChannel& channel, uint64_t viewedAt) {
        applyServerChannelViewed(channel, viewedAt);
    });
    connect(session, &Backend::serverPostUnread, context,
            [this](const QString& channelId, const QJsonObject& data) {
        applyServerPostUnread(channelId, data);
    });
    connect(session, &Backend::serverPostDeleted, context,
            [this](const QString& channelId, uint64_t createdAt,
                   const QString& authorId, bool threadReply) {
        reconcileDeletedUnreadPost(channelId, createdAt, authorId, threadReply);
    });
    connect(session, &Backend::groupChannelConverted, context,
            [this] { refreshAccountSnapshot(); });
    connect(session, &Backend::onNewPost, context,
            [this](BackendChannel& channel, const BackendPost& post) {
        recordChannelPost(channel, post);
    });
    connect(session, &Backend::localPostAccepted, context,
            [this](BackendChannel& channel, const BackendPost& post) {
        // The HTTP acknowledgement can win the race with the WS echo. It is
        // proof of activity, not another unread-count/notification event.
        resurfaceDirectConversation(channel, post.create_at);
        emit channelActivityChanged(channel.id);
    });
    connect(session, &Backend::onAllTeamChannelsPopulated, sessionConnections.data(),
            [this] {
        for (auto it = categoriesByTeam.begin(); it != categoriesByTeam.end();) {
            if (!storage_.getTeamById(it.key()))
                it = categoriesByTeam.erase(it);
            else
                ++it;
        }
        rebuildCategoryIndexes();
        synchronizeChannelActivity();
        QStringList changed;
        for (const auto& id : notificationRuleIds(false)) {
            const auto name = notificationChannelName(id);
            if (name.isEmpty() || notificationChannelNames.value(id) == name) continue;
            notificationChannelNames.insert(id, name);
            changed.append(id);
        }
        if (!changed.isEmpty()) saveNotificationRules();
        for (const auto& id : changed) emit notificationChannelNameChanged(id);
    });
    connect(&UserProfileService::instance(*session), &UserProfileService::profileResolved, context,
            [this](const QString& peer) {
        const auto* dm = storage_.getDirectChannelByUserId(peer);
        if (dm && conversationRules.contains(dm->id) && !dm->display_name.isEmpty()
            && dm->display_name != peer && dm->display_name != dm->id)
            resolveNotificationChannelName(dm->id);
    });
    connect(session, &Backend::accountDataStarting, sessionConnections.data(),
            [this] { startSessionProjection(); });
    if (session->accountDataStarted())
        startSessionProjection();
    QTimer::singleShot(0, sessionConnections.data(), [this] {
        if (currentUserId().isEmpty())
            return;
        retrieveClientConfig();
        retrieveChannelPreferences();
    });
}

void ConversationsManager::startSessionProjection()
{
    if (!backend || !sessionConnections || sessionProjectionStarted)
        return;
    sessionProjectionStarted = true;
    invalidateCachedReads();
    auto* context = sessionConnections.data();
    connect(&storage_.directChannels, &BackendDirectChannelsTeam::onNewChannel,
            context, [this](BackendChannel& channel) { admitStoredConversation(channel); });
    connect(&storage_.groupChannels, &BackendDirectChannelsTeam::onNewChannel,
            context, [this](BackendChannel& channel) { admitStoredConversation(channel); });
    connect(backend.data(), &Backend::onChannelViewed, context,
            [this](const BackendChannel& channel) {
        setChannelMentioned(channel.id, false);
    });
    connect(backend.data(), &Backend::onAllTeamChannelsPopulated, context, [this] {
        for (auto& team : storage_.teams)
            retrieveCategories(team.second);
    });
    connect(backend.data(), &Backend::onRealtimeRecovered, context,
            [this] { refreshAccountSnapshot(); });
    retrieveChannelMemberships();
}

QJsonObject ConversationsManager::sidebarSnapshot() const
{
    // A failed or unfinished bootstrap must not overwrite the last useful
    // disk snapshot with an empty or partially populated one.
    if (!membershipsLoaded || !preferencesLoaded)
        return {};
    QJsonObject teams;
    for (const auto& entry : storage_.teams) {
        if (entry.second.delete_at)
            continue;
        const auto it = categoriesByTeam.constFind(entry.first);
        if (it == categoriesByTeam.cend() || !refreshedCategoryTeams.contains(entry.first))
            return {};
        QJsonArray categories;
        for (const auto& category : it->categories)
            categories.append(category.toJson());
        teams.insert(entry.first, QJsonObject{{"categories", categories},
            {"order", QJsonArray::fromStringList(it->order)}});
    }
    QJsonArray memberships, preferences;
    const auto pref = [&preferences](const QString& category, const QString& name, const QString& value) {
        preferences.append(QJsonObject{{"category", category}, {"name", name}, {"value", value}});
    };
    for (auto it = directChannelVisibility.cbegin(); it != directChannelVisibility.cend(); ++it)
        pref(directChannelShowCategory, it.key(), it.value() ? "true" : "false");
    for (auto it = groupChannelVisibility.cbegin(); it != groupChannelVisibility.cend(); ++it)
        pref(groupChannelShowCategory, it.key(), it.value() ? "true" : "false");
    pref(sidebarSettingsCategory, visibleDirectMessagesName, QString::number(visibleDirectMessagesLimit));
    if (hasCollapsedThreadsPreference)
        pref(displaySettingsCategory, collapsedReplyThreadsName, collapsedThreadsPreference ? "on" : "off");
    for (const auto* channel : storage_.channels) {
        if (!channel || channel->delete_at || storage_.channelMembershipUnconfirmed(channel->id))
            continue;
        const auto membership = activityTracker.sidebarMembership(channel->id);
        if (!membership.isEmpty())
            memberships.append(membership);
        if (const auto viewed = activityTracker.approximateViewTime(channel->id))
            pref(channelApproximateViewTimeCategory, channel->id, QString::number(qulonglong(viewed)));
        if (const auto opened = activityTracker.openTime(channel->id))
            pref(channelOpenTimeCategory, channel->id, QString::number(qulonglong(opened)));
    }
    return {{"teams", teams}, {"memberships", memberships}, {"preferences", preferences},
            {"collapsedThreads", collapsedThreadsConfig}};
}

void ConversationsManager::restoreSidebarSnapshot(const QJsonObject& snapshot, const QJsonObject& catalog,
                                                   const QString& savedUserId)
{
    if (backend || !categoriesByTeam.isEmpty() || !snapshot.value("teams").isObject()
        || !snapshot.value("memberships").isArray() || !snapshot.value("preferences").isArray())
        return;
    QMap<QString, SidebarTeamState> restored;
    const auto teams = snapshot.value("teams").toObject();
    const auto storedTeams = catalog.value("teams").toArray();
    if (storedTeams.size() != teams.size())
        return;
    for (const auto& entry : storedTeams) {
        const auto teamId = entry.toObject().value("id").toString();
        const auto team = teams.value(teamId).toObject();
        if (!team.value("categories").isArray() || !team.value("order").isArray())
            return;
        SidebarTeamState state;
        for (const auto& row : team.value("categories").toArray()) {
            auto category = SidebarCategory::fromJson(row.toObject());
            const auto id = category.id;
            if (id.isEmpty() || category.teamId != teamId || state.categories.contains(id))
                return;
            state.categories.insert(id, std::move(category));
        }
        for (const auto& row : team.value("order").toArray()) {
            const auto id = row.toString();
            if (state.categories.contains(id) && !state.order.contains(id))
                state.order.append(id);
        }
        for (const auto& id : state.categories.keys())
            if (!state.order.contains(id))
                state.order.append(id);
        restored.insert(teamId, std::move(state));
    }

    // Validate both parts before publishing any provisional data.
    if (!storage_.restoreSidebarCatalog(catalog, savedUserId))
        return;
    categoriesByTeam = std::move(restored);
    collapsedThreadsConfig = snapshot.value("collapsedThreads").toString();
    applyChannelPreferences(snapshot.value("preferences").toArray());
    applyChannelMemberships(snapshot.value("memberships").toArray());
    rebuildCategoryIndexes();
    activityTracker.beginMembershipEpoch();
    invalidateCachedReads();
}

void ConversationsManager::detachBackend(Backend& session)
{
    if (backend != &session)
        return;
    backend.clear();
    activityTracker.beginMembershipEpoch();
    ++membershipRequestGeneration;
    ++catalogSnapshotGeneration;
    sessionProjectionStarted = false;
    sidebarMutationGeneration.clear();
    pendingCategoryCollapses.clear();
    pendingDirectHides.clear();
    delete sessionConnections.data();
    if (httpConnector) {
        httpConnector->reset();
        httpConnector->deleteLater();
        httpConnector.clear();
    }
    invalidateCachedReads();
    membershipWaiters.clear();
    preferenceWaiters.clear();
    membershipsLoading = false;
    _pendingDeletedUnreadChecks.clear();
    pendingReadCheckpoints_.clear();
    recentReadCheckpointIds_.clear();
}

void ConversationsManager::invalidateCachedReads()
{
    // Keep the current snapshot visible until the replacement arrives.
    // Existing retrieval APIs coalesce concurrent loads.
    refreshedCategoryTeams.clear();
    membershipsLoaded = false;
    preferencesLoaded = false;
}

void ConversationsManager::refreshAccountSnapshot()
{
    invalidateCachedReads();
    retrieveChannelMemberships([this] {
        retrieveChannelPreferences([this] {
            // Replay continuity preserves the catalog. Refresh only the
            // independent server-owned sidebar snapshots, never teams/channels.
            for (auto& team : storage_.teams)
                retrieveCategories(team.second);
        });
    });
}

void ConversationsManager::clear()
{
    ++membershipRequestGeneration;
    ++catalogSnapshotGeneration;
    if (httpConnector) httpConnector->reset();
    mutedChannelIds.clear();
    mutedCategoryChannelIds.clear();
    inheritedRules.clear();
    _conversationSearchTerm.clear();
    categoriesByTeam.clear();
    refreshedCategoryTeams.clear();
    sidebarMutationGeneration.clear();
    pendingCategoryCollapses.clear();
    activityTracker.clear();
    unreadIds_.clear();
    nonDirectCategoryTeams_.clear();
    _pendingDeletedUnreadChecks.clear();
    pendingReadCheckpoints_.clear();
    recentReadCheckpointIds_.clear();
    directChannelVisibility.clear();
    groupChannelVisibility.clear();
    pendingDirectHides.clear();
    visibleDirectMessagesLimit = defaultVisibleDirectMessages;
    membershipWaiters.clear();
    preferenceWaiters.clear();
    membershipsLoading = false;
    membershipsLoaded = false;
    preferencesLoaded = false;
    collapsedThreadsConfig.clear();
    hasCollapsedThreadsPreference = false;
    collapsedThreadsPreference = false;
    collapsedThreadsEnabled = false;
    emit channelActivityReset();
}

QString ConversationsManager::currentUserId() const
{
    const auto* user = storage_.loginUser;
    return user ? user->id : QString();
}

QString ConversationsManager::categoriesPath(const QString& teamId) const
{
    return QStringLiteral("users/") + currentUserId() + QStringLiteral("/teams/") + teamId
        + QStringLiteral("/channels/categories");
}

bool ConversationsManager::isChannelFavorite(const BackendChannel& channel,
                                       const QString& teamId) const
{
    // DM and GM BackendChannel objects do not necessarily have a team, but
    // they can be favorites in each team's server-owned sidebar.
    const QString preferred = !teamId.isEmpty() ? teamId
        : channel.team ? channel.team->id : QString();
    const SidebarTeamState* preferredState = teamState(preferred);
    if (preferredState) {
        const SidebarCategory* favorites =
            preferredState->categoryByType(QStringLiteral("favorites"));
        return favorites && favorites->channelIds.contains(channel.id);
    }

    for (auto it = categoriesByTeam.cbegin(); it != categoriesByTeam.cend(); ++it) {
        const SidebarCategory* favorites =
            it.value().categoryByType(QStringLiteral("favorites"));
        if (favorites && favorites->channelIds.contains(channel.id)) {
            return true;
        }
    }
    return false;
}

void ConversationsManager::setChannelFavorite(
    const QString& teamId, const QString& channelId, bool favorite,
    std::function<void(bool)> callback)
{
    SidebarTeamState* state = teamState(teamId);
    BackendChannel* channel = storage_.getChannelById(channelId);
    if (!state || !channel || channelId.isEmpty()) {
        if (callback) callback(false);
        return;
    }
    const SidebarCategory* favorites = state->categoryByType(
        QStringLiteral("favorites"));
    if (!favorites) {
        if (callback) callback(false);
        return;
    }

    const bool alreadyFavorite = favorites->channelIds.contains(channelId);
    if (alreadyFavorite == favorite) {
        if (callback) callback(true);
        return;
    }

    // All category moves, including Favorites, share one server update
    // operation and never modify the destination's sorting mode.
    const bool direct = channel->type == BackendChannel::directChannel
        || channel->type == BackendChannel::groupChannel;
    const SidebarCategory* destination = favorite ? favorites
        : state->categoryByType(direct ? QStringLiteral("direct_messages")
                                       : QStringLiteral("channels"));
    if (!destination) {
        if (callback) callback(false);
        return;
    }
    moveChannelToCategory(teamId, channelId, destination->id,
                          std::move(callback));
}

void ConversationsManager::moveChannelToCategory(
    const QString& teamId, const QString& channelId,
    const QString& targetCategoryId, std::function<void(bool)> callback)
{
    const SidebarTeamState* state = teamState(teamId);
    const SidebarCategory* destination =
        state ? state->category(targetCategoryId) : nullptr;
    const auto* channel = storage_.getChannelById(channelId);
    if (!destination || !state->order.contains(targetCategoryId) || !channel
        || (channel->team && channel->team->id != teamId)) {
        if (callback) callback(false);
        return;
    }
    const bool direct = channel->type == BackendChannel::directChannel
        || channel->type == BackendChannel::groupChannel;
    if ((destination->type == QLatin1String("channels") && direct)
        || (destination->type == QLatin1String("direct_messages") && !direct)) {
        if (callback) callback(false);
        return;
    }

    const auto* source = state->categoryForChannel(channelId);
    if (source && source->id == destination->id) {
        if (callback) callback(true);
        return;
    }

    QVector<SidebarCategory> updates;
    if (source) {
        SidebarCategory changedSource = *source;
        changedSource.channelIds.removeAll(channelId);
        updates.push_back(std::move(changedSource));
    }
    SidebarCategory changedDestination = *destination;
    changedDestination.channelIds.removeAll(channelId);
    changedDestination.channelIds.append(channelId);
    updates.push_back(std::move(changedDestination));

    // A move (unlike positional DnD) never changes either category's sorting
    // policy. In particular, the Favorites order must remain as configured.
    updateCategories(teamId, updates,
        [callback](const SidebarTeamState&) {
            if (callback) callback(true);
        },
        [callback] {
            if (callback) callback(false);
        });
}

void ConversationsManager::removeChannelFromCustomCategory(
    const QString& teamId, const QString& channelId,
    std::function<void(bool)> callback)
{
    const SidebarTeamState* state = teamState(teamId);
    BackendChannel* channel = storage_.getChannelById(channelId);
    if (!state || !channel || (channel->team && channel->team->id != teamId)) {
        if (callback) callback(false);
        return;
    }
    const auto* source = state->categoryForChannel(channelId);
    if (!source || (source->type != QLatin1String("custom")
                    && source->type != QLatin1String("favorites"))) {
        if (callback) callback(false);
        return;
    }
    const bool direct = channel->type == BackendChannel::directChannel
        || channel->type == BackendChannel::groupChannel;
    const SidebarCategory* fallback = state->categoryByType(
        direct ? QStringLiteral("direct_messages") : QStringLiteral("channels"));
    if (!fallback) {
        if (callback) callback(false);
        return;
    }
    moveChannelToCategory(teamId, channelId, fallback->id, std::move(callback));
}

void ConversationsManager::markCategoryRead(
    const QString& teamId, const QString& categoryId,
    std::function<void(bool)> callback)
{
    if (!backend || !httpConnector) {
        if (callback) callback(false);
        return;
    }
    const SidebarTeamState* state = teamState(teamId);
    const SidebarCategory* category = state ? state->category(categoryId) : nullptr;
    if (!category) {
        if (callback) callback(false);
        return;
    }
    markChannelsRead(category->channelIds, std::move(callback));
}

void ConversationsManager::markChannelsRead(const QStringList& channelIds,
                                            std::function<void(bool)> callback)
{
    if (!backend || !httpConnector || currentUserId().isEmpty()) {
        if (callback) callback(false);
        return;
    }
    if (channelIds.isEmpty()) {
        if (callback) callback(true);
        return;
    }
    QJsonArray payload;
    for (const auto& id : channelIds)
        payload.append(id);
    NetworkRequest request(backend->networkSession(), QStringLiteral("channels/members/")
                           + currentUserId() + QStringLiteral("/mark_read"));
    httpConnector->post(request, QByteArrayCreator(payload),
        HttpResponseCallback([guard = QPointer<ConversationsManager>(this),
                              session = QPointer<Backend>(backend.data()), channelIds,
                              callback = std::move(callback)](QVariant status,
                                                              const QJsonDocument& doc) {
        if (!guard || !session || guard->backend != session) {
            if (callback) callback(false);
            return;
        }
        bool success = status.toInt() == QNetworkReply::NoError && doc.isObject();
        if (success) {
            const QJsonObject viewedTimes = doc.object().value(
                QStringLiteral("last_viewed_at_times")).toObject();
            for (const auto& id : channelIds) {
                const auto viewedAt = viewedTimes.value(id).toVariant().toULongLong();
                if (!viewedAt) {
                    success = false;
                    continue;
                }
                if (auto* channel = guard->storage_.getChannelById(id)) {
                    const auto tail = guard->usesRootUnreadCounts(*channel)
                        ? channel->last_root_post_at : channel->last_post_at;
                    // A delayed HTTP response must not consume newer posts.
                    if (tail <= viewedAt) {
                        auto pending = guard->pendingReadCheckpoints_.find(id);
                        if (pending != guard->pendingReadCheckpoints_.end())
                            pending->bulkViewedAt = viewedAt;
                        guard->applyServerChannelViewed(*channel, viewedAt);
                    }
                    emit guard->explicitChannelReadAcknowledged(id, viewedAt);
                    session->readReceipts().notifyDirect(id);
                }
            }
        }
        if (callback) callback(success);
    }));
}

bool ConversationsManager::isChannelMuted(const BackendChannel& channel) const
{
    return isChannelMuted(channel.id);
}

bool ConversationsManager::isChannelMuted(const QString& channelId) const
{
    return mutedChannelIds.contains(channelId)
        || mutedCategoryChannelIds.contains(channelId);
}

bool ConversationsManager::NotificationRule::paused() const
{
    return until < 0 || (until > 0 && until > QDateTime::currentMSecsSinceEpoch());
}

void ConversationsManager::NotificationRule::include(NotificationRule other)
{
    until = until < 0 || other.until < 0 ? -1 : qMax(until, other.until);
    mode = qMax(mode, other.mode);
}

void ConversationsManager::loadNotificationRules(const QString& accountId)
{
    notificationSettingsKey = QStringLiteral("notifications/conversations/") + accountId;
    const auto saved = MLOptions::instance()->value<QVariantMap>(notificationSettingsKey);
    auto restore = [](auto& rules, const QVariantMap& values) {
        rules.clear();
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const auto fields = it.value().toMap();
            using Mode = NotificationRule::Mode;
            const int value = fields.value(QStringLiteral("mode")).toInt();
            const auto mode = value >= int(Mode::AlwaysSound) && value <= int(Mode::Off)
                ? Mode(value) : fields.value(QStringLiteral("silent")).toBool() ? Mode::Silent : Mode::Inherit;
            NotificationRule rule{fields.value(QStringLiteral("until")).toLongLong(), mode};
            if (rule.active()) rules.insert(it.key(), rule);
        }
    };
    const auto channels = saved.value(QStringLiteral("channels")).toMap();
    restore(conversationRules, channels);
    notificationChannelNames.clear();
    for (auto it = channels.cbegin(); it != channels.cend(); ++it) {
        const auto name = it.value().toMap().value(QStringLiteral("label")).toString();
        if (!name.isEmpty() && conversationRules.contains(it.key()))
            notificationChannelNames.insert(it.key(), name);
    }
    restore(categoryRules, saved.value(QStringLiteral("categories")).toMap());
    rebuildCategoryIndexes();
}

QStringList ConversationsManager::notificationRuleIds(bool category) const
{
    QStringList ids;
    const auto& rules = category ? categoryRules : conversationRules;
    for (auto it = rules.cbegin(); it != rules.cend(); ++it)
        if (it->active()) ids.append(it.key());
    return ids;
}

const SidebarCategory* ConversationsManager::notificationCategory(const QString& id) const
{
    for (const auto& team : categoriesByTeam)
        if (const auto* category = team.category(id)) return category;
    return nullptr;
}

ConversationsManager::NotificationRule ConversationsManager::notificationRule(
    const QString& id, bool category) const
{
    return (category ? categoryRules : conversationRules).value(id);
}

ConversationsManager::NotificationRule ConversationsManager::effectiveNotifications(
    const QString& channelId) const
{
    const auto specific = conversationRules.value(channelId);
    auto rule = inheritedRules.value(channelId);
    rule.include(specific);
    if (specific.mode != NotificationRule::Mode::Inherit) rule.mode = specific.mode;
    if (isChannelMuted(channelId)) rule.until = -1;
    return rule;
}

void ConversationsManager::setNotificationRule(const QString& id, bool category, NotificationRule rule)
{
    auto& rules = category ? categoryRules : conversationRules;
    if (rule.active()) rules.insert(id, rule);
    else rules.remove(id);
    if (category) rebuildCategoryIndexes();
    if (!category) {
        if (rule.active()) notificationChannelNames.insert(id, notificationChannelName(id));
        else notificationChannelNames.remove(id);
    }
    saveNotificationRules();
    emit notificationRulesChanged();
}

void ConversationsManager::saveNotificationRules()
{
    if (notificationSettingsKey.isEmpty()) return;
    auto serialize = [this](const auto& source, bool category) {
        QVariantMap result;
        for (auto it = source.cbegin(); it != source.cend(); ++it) {
            if (!it->active()) continue;
            QVariantMap fields{{QStringLiteral("until"), it->until},
                               {QStringLiteral("mode"), int(it->mode)}};
            if (!category && !notificationChannelNames.value(it.key()).isEmpty())
                fields.insert(QStringLiteral("label"), notificationChannelNames.value(it.key()));
            result.insert(it.key(), fields);
        }
        return result;
    };
    MLOptions::instance()->setValue(notificationSettingsKey,
        QVariantMap{{QStringLiteral("channels"), serialize(conversationRules, false)},
                    {QStringLiteral("categories"), serialize(categoryRules, true)}});
}

static QString liveNotificationName(const BackendChannel* channel)
{
    if (!channel || channel->display_name == channel->id) return {};
    if (channel->type == BackendChannel::directChannel && channel->display_name == channel->name)
        return {}; // Storage uses the peer ID until its profile arrives.
    return channel->display_name;
}

QString ConversationsManager::notificationChannelName(const QString& id) const
{
    const auto name = liveNotificationName(storage_.getChannelById(id));
    return name.isEmpty() ? notificationChannelNames.value(id) : name;
}

void ConversationsManager::restoreNotificationLabels(const QHash<QString, QString>& names)
{
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        if (!notificationRule(it.key(), false).active() || !notificationChannelName(it.key()).isEmpty())
            continue;
        notificationChannelNames.insert(it.key(), it.value());
        emit notificationChannelNameChanged(it.key());
    }
}

void ConversationsManager::resolveNotificationChannelName(const QString& id)
{
    if (!notificationRule(id, false).active()) return;
    const auto remember = [this, id, session = sessionConnections](const QString& name) {
        if (!session || name.isEmpty() || !notificationRule(id, false).active()) return;
        if (notificationChannelNames.value(id) == name) return;
        notificationChannelNames.insert(id, name);
        saveNotificationRules();
        emit notificationChannelNameChanged(id);
    };
    if (!backend || !httpConnector || currentUserId().isEmpty()) return;
    const auto resolvePeer = [this, remember](const QString& peer) {
        UserProfileService::instance(*backend).ensureUser(peer, [remember](const BackendUser* user) {
            if (user) remember(user->getDisplayName());
        });
    };
    if (const auto* channel = storage_.getChannelById(id)) {
        const auto name = liveNotificationName(channel);
        if (!name.isEmpty()) {
            remember(name);
            return;
        }
        if (channel->type == BackendChannel::directChannel) {
            resolvePeer(channel->name);
            return;
        }
    }

    // A lookup for a hidden or former conversation must not admit it to the sidebar.
    static const QRegularExpression channelId(QStringLiteral("^[a-z0-9]{26}$"));
    if (!channelId.match(id).hasMatch()) return;
    NetworkRequest request(backend->networkSession(), QStringLiteral("channels/") + id);
    httpConnector->get(request, HttpResponseCallback(
        [this, session = sessionConnections, id, remember, resolvePeer](QVariant status, const QJsonDocument& doc) {
            if (!session || status.toInt() != QNetworkReply::NoError) return;
            const auto data = doc.object();
            if (data.value("id").toString() != id) return;
            if (BackendChannel::getChannelType(data) == BackendChannel::directChannel) {
                auto peers = data.value("name").toString().split(QStringLiteral("__"));
                if (peers.size() != 2 || !peers.removeOne(currentUserId())) return;
                resolvePeer(peers.first());
            } else {
                remember(data.value("display_name").toString());
            }
        }));
}

void ConversationsManager::rebuildCategoryIndexes()
{
    inheritedRules.clear();
    nonDirectCategoryTeams_.clear();
    QSet<QString> next;
    for (auto teamIt = categoriesByTeam.cbegin(); teamIt != categoriesByTeam.cend(); ++teamIt) {
        for (auto it = teamIt->categories.cbegin();
             it != teamIt->categories.cend(); ++it) {
            if (it->type != QLatin1String("direct_messages")) {
                for (const auto& id : it->channelIds)
                    nonDirectCategoryTeams_.insert(id, it->teamId);
            }
            const auto rule = categoryRules.value(it->id);
            if (rule.active()) {
                for (const QString& id : it->channelIds)
                    inheritedRules[id].include(rule);
            }
            if (!it->muted) {
                continue;
            }
            for (const QString& id : it->channelIds) {
                next.insert(id);
            }
        }
    }
    const QSet<QString> previous = std::move(mutedCategoryChannelIds);
    mutedCategoryChannelIds = std::move(next);
    // Update only rows whose effective category-mute membership changed.
    for (const QString& id : mutedCategoryChannelIds) {
        if (!previous.contains(id)) {
            emit channelMutedChanged(id, isChannelMuted(id));
        }
    }
    for (const QString& id : previous) {
        if (!mutedCategoryChannelIds.contains(id)) {
            emit channelMutedChanged(id, isChannelMuted(id));
        }
    }
}

bool ConversationsManager::hasUnreadMention(const QString& channelId) const
{
    return activityTracker.hasMention(channelId);
}

void ConversationsManager::setChannelMentioned(const QString& channelId, bool mentioned)
{
    if (channelId.isEmpty()) {
        return;
    }

    const bool wasMentioned = activityTracker.hasMention(channelId);
    activityTracker.setMentioned(channelId, mentioned);
    const bool isMentioned = activityTracker.hasMention(channelId);
    if (wasMentioned == isMentioned) {
        return;
    }

    emit channelMentionedChanged(channelId, isMentioned);
    emit channelActivityChanged(channelId);
}

bool ConversationsManager::isChannelTracked(const QString& channelId) const
{
    const auto* channel = storage_.getChannelById(channelId);
    if (!activityTracker.isTracked(channelId) || !channel || channel->delete_at)
        return false;

    // Ordinary category membership does not depend on sorting or the DM
    // history limit. Reject stale cross-team entries after a GM conversion.
    const bool direct = channel->type == BackendChannel::directChannel
        || channel->type == BackendChannel::groupChannel;
    if (nonDirectCategoryTeams_.contains(channelId)
        && (direct || !channel->team || nonDirectCategoryTeams_.contains(channelId, QString())
            || nonDirectCategoryTeams_.contains(channelId, channel->team->id)))
        return true;
    if (!direct)
        return false;
    for (const auto& team : categoriesByTeam) {
        if (const auto* category = team.categoryByType(QStringLiteral("direct_messages"));
            category && visibleChannelIds(*category).contains(channelId))
            return true;
    }
    return false;
}

bool ConversationsManager::isChannelUnread(const BackendChannel& channel) const
{
    if (!activityTracker.isUnread(channel.id))
        return false;
    const auto roots = readRoots(channel.id);
    if (roots.isEmpty() || hasUnreadMention(channel.id))
        return true;
    // The span already includes live roots. last_root_post_at may be a
    // fallback to last_post_at, which can refer to a reply.
    return channelUnreadSpan(channel, true) > uint64_t(roots.size());
}

bool ConversationsManager::usesRootUnreadCounts(const BackendChannel& channel) const
{
    return activityTracker.usesRootUnreadCounts(channel.id);
}

uint64_t ConversationsManager::channelActivityTime(const BackendChannel& channel) const
{
    return std::max(activityTracker.activityTime(channel.id), channel.last_post_at);
}

uint64_t ConversationsManager::channelLastMessageTime(const BackendChannel& channel) const
{
    return std::max(activityTracker.lastMessageTime(channel.id), channel.last_post_at);
}

uint64_t ConversationsManager::channelRecentTime(const BackendChannel& channel) const
{
    return activityTracker.recentTime(channel.id);
}

bool ConversationsManager::isDirectChannelManuallyHidden(const BackendChannel& channel) const
{
    if (channel.type == BackendChannel::directChannel) {
        const auto it = directChannelVisibility.constFind(channel.name);
        return it != directChannelVisibility.cend() && !it.value();
    }
    if (channel.type == BackendChannel::groupChannel) {
        const auto it = groupChannelVisibility.constFind(channel.id);
        return it != groupChannelVisibility.cend() && !it.value();
    }
    return false;
}

bool ConversationsManager::setConversationSearchTerm(const QString& term)
{
    const QString normalized = term.trimmed();
    if (_conversationSearchTerm == normalized)
        return false;
    _conversationSearchTerm = normalized;
    emit conversationSearchChanged();
    return true;
}

QSet<QString> ConversationsManager::favoriteChannelIds() const
{
    QSet<QString> favorites;
    for (auto it = categoriesByTeam.cbegin(); it != categoriesByTeam.cend(); ++it) {
        for (auto category = it->categories.cbegin();
             category != it->categories.cend(); ++category) {
            if (category->type != QLatin1String("favorites"))
                continue;
            for (const QString& id : category->channelIds)
                favorites.insert(id);
        }
    }
    return favorites;
}

QStringList ConversationsManager::visibleDirectConversationIds(const BackendChannel* current,
                                                               bool applySearch, int extra, bool* more) const
{
    if (more) *more = false;
    struct Candidate {
        const BackendChannel* channel;
        bool unread;
        bool pinned;
        uint64_t recentAt;
    };
    const auto& storage = storage_;
    Q_UNUSED(current);
    const bool searching = applySearch && conversationSearchActive();

    // Favorites can belong to any team but must survive a DM history limit.
    // Build the set once, rather than searching every team for every DM.
    const auto favorites = favoriteChannelIds();

    QVector<Candidate> candidates;
    const auto* personal = storage.sidebarPersonalChannel();
    const auto consider = [&](const BackendChannel* channel) {
        if (!channel || (channel->type != BackendChannel::directChannel
                          && channel->type != BackendChannel::groupChannel))
            return;
        if (channel == personal)
            return; // Self DM has a dedicated Personal destination.
        if (channel->delete_at != 0)
            return;
        const bool unread = isChannelUnread(*channel);
        const bool favorite = favorites.contains(channel->id);
        if (!searching && isDirectChannelManuallyHidden(*channel)
            && !unread && !favorite)
            return;
        if (searching) {
            const BackendUser* user = channel->type == BackendChannel::directChannel
                ? storage.getUserById(channel->name) : nullptr;
            if (!matchesConversationSearch(
                    _conversationSearchTerm, channel->display_name,
                    user ? user->getDisplayName() : QString(),
                    user ? user->username : QString(),
                    user ? user->email : QString()))
                return;
        }
        candidates.push_back({channel, unread, unread || favorite,
            searching ? 0 : std::max({channelRecentTime(*channel),
                                      channel->last_post_at, channel->create_at})});
    };

    // Storage owns each channel once, independent of Mattermost team categories.
    for (const auto& channel : storage.directChannels.channels)
        consider(channel.get());
    for (const auto& channel : storage.groupChannels.channels)
        consider(channel.get());

    if (!searching) {
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const Candidate& a, const Candidate& b) {
            if (a.pinned != b.pinned)
                return a.pinned;
            if (a.unread != b.unread)
                return a.unread;
            return a.recentAt > b.recentAt;
        });
        int pinned = 0;
        for (const Candidate& candidate : candidates)
            pinned += candidate.pinned ? 1 : 0;
        const int limit = std::max(visibleDirectMessagesLimit, pinned) + extra;
        if (more) *more = candidates.size() > limit;
        if (candidates.size() > limit)
            candidates.resize(limit);
    }

    QStringList result;
    result.reserve(candidates.size());
    for (const Candidate& candidate : candidates)
        result.push_back(candidate.channel->id);
    return result;
}

QStringList ConversationsManager::visibleChannelIds(const SidebarCategory& category, bool applySearch,
                                                    const BackendChannel* currentChannel) const
{
    struct Candidate {
        QString id;
        BackendChannel* channel = nullptr;
        bool unread = false;
    };

    QVector<Candidate> candidates;
    candidates.reserve(category.channelIds.size());
    Q_UNUSED(currentChannel);
    const bool directs = category.type == QLatin1String("direct_messages");
    const bool searchingDirects = directs && applySearch && conversationSearchActive();

    // A filtered directory is independent of which conversation is selected
    // and how its unread/opened state changes during navigation.
    const auto matchesSearch = [this](const BackendChannel* channel) {
        if (!channel) {
            return false;
        }
        const BackendUser* user = channel->type == BackendChannel::directChannel
            ? storage_.getUserById(channel->name) : nullptr;
        return matchesConversationSearch(
            _conversationSearchTerm, channel->display_name,
            user ? user->getDisplayName() : QString(),
            user ? user->username : QString(),
            user ? user->email : QString());
    };

    for (const QString& channelId : category.channelIds) {
        BackendChannel* channel = storage_.getChannelById(channelId);
        if (!channel) {
            continue;
        }
        const bool conversation = channel->type == BackendChannel::directChannel
            || channel->type == BackendChannel::groupChannel;
        // A converted GM can temporarily remain in a cached DM category or
        // another team's old snapshot until the server categories catch up.
        if (!conversation && (directs || (channel->team && !category.teamId.isEmpty()
            && channel->team->id != category.teamId)))
            continue;
        if (channel->delete_at != 0) {
            continue;
        }
        if (searchingDirects && !matchesSearch(channel)) {
            continue;
        }

        const bool unread = isChannelUnread(*channel);
        if (!searchingDirects && directs
            && isDirectChannelManuallyHidden(*channel)
            && !unread) {
            continue;
        }
        candidates.push_back(Candidate {channelId, channel, unread});
    }

    if (directs && !searchingDirects) {
        int unreadCount = 0;
        for (const Candidate& candidate : candidates) {
            unreadCount += candidate.unread ? 1 : 0;
        }

        std::stable_sort(candidates.begin(), candidates.end(),
                         [this](const Candidate& a, const Candidate& b) {
            if (a.unread != b.unread) {
                return a.unread;
            }

            const uint64_t aRecent = std::max({channelRecentTime(*a.channel),
                                                a.channel->last_post_at,
                                                a.channel->create_at});
            const uint64_t bRecent = std::max({channelRecentTime(*b.channel),
                                                b.channel->last_post_at,
                                                b.channel->create_at});
            return aRecent > bRecent;
        });

        const int keep = std::max(visibleDirectMessagesLimit, unreadCount);
        if (candidates.size() > keep) {
            candidates.resize(keep);
        }

        QSet<QString> selected;
        for (const Candidate& candidate : candidates) {
            selected.insert(candidate.id);
        }

        QVector<Candidate> inServerOrder;
        inServerOrder.reserve(candidates.size());
        for (const QString& channelId : category.channelIds) {
            if (!selected.contains(channelId)) {
                continue;
            }
            for (const Candidate& candidate : candidates) {
                if (candidate.id == channelId) {
                    inServerOrder.push_back(candidate);
                    break;
                }
            }
        }
        candidates = std::move(inServerOrder);
    }

    const bool recent = category.sorting == QLatin1String("recent")
        || (directs && category.sorting.isEmpty());
    if (!searchingDirects && recent) {
        std::stable_sort(candidates.begin(), candidates.end(),
                         [this, directs](const Candidate& a, const Candidate& b) {
            if (directs) {
                const auto aActivity = channelActivityTime(*a.channel);
                const auto bActivity = channelActivityTime(*b.channel);
                if (aActivity != bActivity) {
                    return aActivity > bActivity;
                }
            }
            return std::max(a.channel->last_post_at, a.channel->create_at)
                > std::max(b.channel->last_post_at, b.channel->create_at);
        });
    } else if (!searchingDirects && category.sorting == QStringLiteral("alpha")) {
        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
            return QString::compare(a.channel->display_name, b.channel->display_name,
                                    Qt::CaseInsensitive) < 0;
        });
    }

    QStringList result;
    result.reserve(candidates.size());
    for (const Candidate& candidate : candidates) {
        result.push_back(candidate.id);
    }

    // Sidebar categories deliberately cap DM/GM history to recent items.
    // Searching must instead consult the complete cached conversation directory
    // used by the + Direct messages picker, without modifying server categories.
    if (searchingDirects) {
        QSet<QString> seen;
        for (const QString& id : result) seen.insert(id);
        QVector<BackendChannel*> matchesOutsideSidebar;
        const auto* personal = storage_.sidebarPersonalChannel();
        for (auto it = storage_.directChannelsByUser.cbegin();
             it != storage_.directChannelsByUser.cend(); ++it) {
            BackendChannel* channel = it.value();
            if (channel && channel != personal
                && channel->delete_at == 0
                && !seen.contains(channel->id) && matchesSearch(channel)) {
                matchesOutsideSidebar.push_back(channel);
                seen.insert(channel->id);
            }
        }
        for (const auto& owned : storage_.groupChannels.channels) {
            BackendChannel* channel = owned.get();
            if (channel && channel->delete_at == 0
                && !seen.contains(channel->id) && matchesSearch(channel)) {
                matchesOutsideSidebar.push_back(channel);
                seen.insert(channel->id);
            }
        }
        for (const BackendChannel* channel : matchesOutsideSidebar) {
            result.push_back(channel->id);
        }

        // The normal sidebar prioritizes the currently open or unread DM.
        // That makes filtered results jump under the pointer after every
        // activation. Sort the complete search result independently, using
        // only last-post timestamps and deterministic alphabetical ties.
        const auto displayName = [this](const BackendChannel* channel) -> QString {
            if (channel->type == BackendChannel::directChannel) {
                const BackendUser* peer =
                    storage_.getUserById(channel->name);
                if (peer) {
                    return peer->getDisplayName();
                }
            }
            return channel->display_name.isEmpty()
                ? channel->name : channel->display_name;
        };
        struct SearchResult {
            QString id;
            uint64_t lastPostAt;
            QString name;
        };
        QVector<SearchResult> sorted;
        sorted.reserve(result.size());
        for (const auto& id : std::as_const(result)) {
            const auto* channel = storage_.getChannelById(id);
            if (channel)
                sorted.push_back({id, channel->last_post_at, displayName(channel)});
        }
        std::sort(sorted.begin(), sorted.end(), [](const SearchResult& left,
                                                  const SearchResult& right) {
            return conversationSearchOrderBefore(
                left.lastPostAt, left.name, left.id,
                right.lastPostAt, right.name, right.id);
        });
        result.clear();
        for (const auto& match : std::as_const(sorted))
            result.push_back(match.id);
    }
    return result;
}

void ConversationsManager::invalidateDeletedUnreadCheck(const QString& channelId)
{
    _pendingDeletedUnreadChecks.remove(channelId);
}

void ConversationsManager::reconcileDeletedUnreadPost(const QString& channelId,
                                                  uint64_t createdAt,
                                                  const QString& authorId,
                                                  bool threadReply)
{
    if (channelId.isEmpty() || !(backend && backend->loggedIn())
        || !storage_.loginUser
        || !activityTracker.isUnread(channelId)
        || !storage_.getChannelById(channelId)) {
        return;
    }
    if (!deletionMayAffectChannelUnread(
            createdAt, activityTracker.lastViewedTime(channelId), authorId,
            storage_.loginUser->id, threadReply,
            activityTracker.usesRootUnreadCounts(channelId))) {
        return;
    }

    // Multiple deletion events are coalesced. In particular, deleting a root
    // post can cascade into deleted replies.
    const quint64 checkId = ++_nextDeletedUnreadCheckId;
    _pendingDeletedUnreadChecks.insert(channelId, checkId);
    QTimer::singleShot(200, sessionConnections.data(), [this, channelId, checkId] {
        if (_pendingDeletedUnreadChecks.value(channelId) != checkId
            || !(backend && backend->loggedIn()) || !storage_.loginUser
            || !activityTracker.isUnread(channelId)) {
            return;
        }

        BackendChannel* channel = storage_.getChannelById(channelId);
        if (!channel) return;
        const uint64_t lastViewedAt = activityTracker.lastViewedTime(channelId);
        const uint64_t lastPostAt = channel->last_post_at;
        const QString ownUserId = storage_.loginUser->id;

        // /posts/unread is unsafe here: when nothing is unread the Mattermost
        // server returns a normal history page. /posts?since=... instead
        // provides a complete post-since window, including edited/deleted
        // records, which we inspect without trusting stale total_msg_count.
        NetworkRequest request(backend->networkSession(), QStringLiteral("channels/") + channelId
            + QStringLiteral("/posts?since=")
            + QString::number(static_cast<qulonglong>(
                std::max<uint64_t>(1, lastViewedAt))));
        request.setTransferTimeout(10000);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                             QNetworkRequest::AlwaysNetwork);
        httpConnector->get(request, HttpResponseCallback(
            [this, channelId, checkId, lastViewedAt, lastPostAt, ownUserId](
                const QJsonDocument& doc, const QNetworkReply& reply) {
                if (_pendingDeletedUnreadChecks.value(channelId) != checkId) {
                    return;
                }
                _pendingDeletedUnreadChecks.remove(channelId);
                if (reply.error() != QNetworkReply::NoError
                    || !doc.isObject() || !(backend && backend->loggedIn())
                    || !storage_.loginUser
                    || storage_.loginUser->id != ownUserId) {
                    return;
                }

                BackendChannel* channel = storage_.getChannelById(channelId);
                if (!channel || channel->last_post_at != lastPostAt
                    || activityTracker.lastViewedTime(channelId) != lastViewedAt
                    || !activityTracker.isUnread(channelId)) {
                    return; // A new post or a read/unread action overtook us.
                }
                if (checkLiveUnreadPostsAfterDeletion(
                        doc.object(), lastViewedAt, ownUserId)
                    != DeletedUnreadPostCheck::NoUnreadPosts) {
                    return;
                }

                // The "view" endpoint also sets the active channel and
                // must never run for a background deletion. Mark just this
                // channel as read without navigating away from the user's
                // actual conversation. The server retains CRT thread reads.
                const quint64 readCheckId = ++_nextDeletedUnreadCheckId;
                _pendingDeletedUnreadChecks.insert(channelId, readCheckId);
                NetworkRequest readRequest(backend->networkSession(), 
                    QStringLiteral("channels/members/me/mark_read"));
                readRequest.setTransferTimeout(10000);
                httpConnector->post(readRequest,
                    QByteArrayCreator(QJsonArray {channelId}),
                    HttpResponseCallback(
                        [this, channelId, readCheckId, lastViewedAt, lastPostAt,
                         ownUserId](const QJsonDocument& readDoc,
                                    const QNetworkReply& readReply) {
                    if (_pendingDeletedUnreadChecks.value(channelId) != readCheckId) {
                        return;
                    }
                    _pendingDeletedUnreadChecks.remove(channelId);
                    const int code = readReply.attribute(
                        QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    if (readReply.error() != QNetworkReply::NoError
                        || code < 200 || code >= 300
                        || readDoc.object().value(QStringLiteral("status"))
                             .toString() != QLatin1String("OK")
                        || !(backend && backend->loggedIn())
                        || !storage_.loginUser
                        || storage_.loginUser->id != ownUserId) {
                        return;
                    }

                    BackendChannel* updated =
                        storage_.getChannelById(channelId);
                    if (updated && updated->last_post_at == lastPostAt
                        && activityTracker.lastViewedTime(channelId) == lastViewedAt) {
                        markChannelViewedLocally(*updated);
                    }
                }));

            }));
    });
}

void ConversationsManager::acknowledgeChannelRead(BackendChannel& channel)
{
    if (!backend || (!isChannelUnread(channel) && !hasUnreadMention(channel.id)))
        return;
    markChannelViewedLocally(channel);
    if (backend)
        backend->markChannelAsViewed(channel);
}

void ConversationsManager::markChannelViewedLocally(const BackendChannel& channel)
{
    invalidateDeletedUnreadCheck(channel.id);
    if (auto it = pendingReadCheckpoints_.find(channel.id);
        it != pendingReadCheckpoints_.end()) {
        // A late set_unread response must never undo a newer full-view action.
        // Repeat the authoritative full-read request after it completes.
        it->fullReadRequested = true;
    }
    recordChannelViewed(channel);
}

void ConversationsManager::applyServerChannelViewed(const BackendChannel& channel,
                                              uint64_t viewedAt)
{
    invalidateDeletedUnreadCheck(channel.id);
    const bool wasMentioned = activityTracker.hasMention(channel.id);

    activityTracker.recordServerViewed(
        channel.id,
        viewedAt,
        static_cast<uint64_t>(std::max(0, channel.total_msg_count)),
        static_cast<uint64_t>(std::max(0, channel.total_msg_count_root)),
        channel.has_total_msg_count_root);

    if (wasMentioned) {
        emit channelMentionedChanged(channel.id, false);
    }
    emit channelActivityChanged(channel.id);
}

void ConversationsManager::observeThreadRoot(const BackendChannel& channel, const BackendPost& post)
{
    const auto before = channelUnreadMessageCount(channel, true);
    const bool eligible = post.root_id.isEmpty() && post.channel_id == channel.id
        && !post.isDeleted && !post.delete_at && !post.hidden && storage_.loginUser
        && !post.user_id.isEmpty() && post.user_id != storage_.loginUser->id
        && shouldShowMainTimelinePost(post.type, post.props.toObject(), storage_.loginUser->username);
    const bool recorded = eligible && before && activityTracker.recordReadRoot(channel.id, post.id, post.create_at);
    qCDebug(lcRootRead) << "THREAD_ROOT_READ" << "eligible=" << eligible
        << "rootCounters=" << usesRootUnreadCounts(channel) << "before=" << before
        << "recorded=" << recorded << "unreadAfter=" << isChannelUnread(channel);
    if (recorded)
        emit channelActivityChanged(channel.id);
}

uint64_t ConversationsManager::channelUnreadMessageCount(
    const BackendChannel& channel, bool rootsOnly) const
{
    const auto span = channelUnreadSpan(channel, rootsOnly);
    return span - std::min(span, uint64_t(readRoots(channel.id).size()));
}

uint64_t ConversationsManager::channelUnreadSpan(
    const BackendChannel& channel, bool rootsOnly) const
{
    return activityTracker.unreadCount(
        channel.id,
        static_cast<uint64_t>(std::max(0, channel.total_msg_count)),
        static_cast<uint64_t>(std::max(0, channel.total_msg_count_root)),
        rootsOnly && channel.has_total_msg_count_root);
}

void ConversationsManager::applyServerPostUnread(const QString& channelId,
                                          const QJsonObject& data)
{
    invalidateDeletedUnreadCheck(channelId);
    if (channelId.isEmpty()) {
        return;
    }
    const auto field = [&data](const char* key) -> uint64_t {
        return data.value(QString::fromLatin1(key)).toVariant().toULongLong();
    };
    const uint64_t previousBoundary = activityTracker.lastViewedTime(channelId);
    const bool wasMentioned = activityTracker.hasMention(channelId);
    const bool ownReadCheckpoint = recentReadCheckpointIds_.contains(
        data.value(QStringLiteral("post_id")).toString());
    // Our own partial read is monotonic. An explicit set_unread may rewind.
    if (ownReadCheckpoint && field("last_viewed_at") < previousBoundary)
        return;
    activityTracker.markUnread(
        channelId,
        field("last_viewed_at"),
        field("msg_count"),
        field("msg_count_root"),
        data.contains(QStringLiteral("msg_count_root")),
        field("mention_count"),
        field("mention_count_root"),
        data.contains(QStringLiteral("mention_count_root")), ownReadCheckpoint,
        field("urgent_mention_count"));
    if (wasMentioned != activityTracker.hasMention(channelId)) {
        emit channelMentionedChanged(channelId,
                                     activityTracker.hasMention(channelId));
    }
    emit channelActivityChanged(channelId);
    if (!ownReadCheckpoint
        && activityTracker.lastViewedTime(channelId) < previousBoundary) {
        const QString postId = data.value(
            QStringLiteral("post_id")).toString();
        if (!postId.isEmpty()) {
            emit channelUnreadRewound(channelId, postId);
        }
    }
}

void ConversationsManager::checkpointChannelRead(
    const QString& channelId, const QString& nextUnreadPostId,
    std::function<void(bool)> callback)
{
    if (!backend || !httpConnector) {
        if (callback) callback(false);
        return;
    }
    if (channelId.isEmpty() || nextUnreadPostId.isEmpty()
        || pendingReadCheckpoints_.contains(channelId)) {
        if (callback) {
            callback(false);
        }
        return;
    }

    pendingReadCheckpoints_.insert(channelId,
        PendingReadCheckpoint {nextUnreadPostId, false});
    recentReadCheckpointIds_.insert(nextUnreadPostId);
    // WebSocket echo and REST response may arrive in either order. Keep the
    // origin tag briefly after completion to distinguish a read checkpoint
    // from a user's explicit mark-as-unread on another device.
    QTimer::singleShot(60000, sessionConnections.data(), [this, nextUnreadPostId] {
        recentReadCheckpointIds_.remove(nextUnreadPostId);
    });

    sendPostUnread(nextUnreadPostId,
        [this, channelId, callback = std::move(callback)](bool success) mutable {
        const PendingReadCheckpoint pending =
            pendingReadCheckpoints_.take(channelId);
        // Even if the originating ChatLogWidget was closed, complete a
        // full-read transition that overtook the older partial checkpoint.
        bool repair = pending.fullReadRequested;
        if (auto* channel = storage_.getChannelById(channelId)) {
            // A bulk read can overtake this request too. Never extend it to
            // new messages that arrived after the acknowledged boundary.
            if (success && pending.bulkViewedAt) {
                const auto tail = usesRootUnreadCounts(*channel)
                    ? channel->last_root_post_at : channel->last_post_at;
                repair = repair || (tail <= pending.bulkViewedAt
                    && channelLastViewedTime(channelId) >= pending.bulkViewedAt);
            }
            if (repair) {
                markChannelViewedLocally(*channel);
                if (backend) backend->markChannelAsViewed(*channel);
            }
        }
        if (success && backend && !repair)
            backend->readReceipts().notifyDirect(channelId);
        if (callback) {
            callback(success);
        }
    });
}

void ConversationsManager::markPostUnread(const QString& postId,
                                           std::function<void(bool)> callback)
{
    // A deliberate rewind can target the same ID as a recent checkpoint.
    recentReadCheckpointIds_.remove(postId);
    sendPostUnread(postId, std::move(callback));
}

void ConversationsManager::sendPostUnread(const QString& postId,
                                           std::function<void(bool)> callback)
{
    if (!backend || !httpConnector) {
        if (callback) callback(false);
        return;
    }
    const QString userId = currentUserId();
    if (userId.isEmpty() || postId.isEmpty()) {
        if (callback) {
            callback(false);
        }
        return;
    }

    NetworkRequest request(backend->networkSession(), postUnreadPath(userId, postId));
    httpConnector->post(
        request,
        QByteArrayCreator(postUnreadPayload(collapsedThreadsEnabled)),
        HttpResponseCallback([this, postId, callback = std::move(callback)](
                                 QVariant status, const QJsonDocument& doc) mutable {
            if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
                if (callback) {
                    callback(false);
                }
                return;
            }

            const QJsonObject object = doc.object();
            const QString channelId = object.value(QStringLiteral("channel_id")).toString();
            if (channelId.isEmpty()) {
                if (callback) {
                    callback(false);
                }
                return;
            }

            auto response = object;
            if (recentReadCheckpointIds_.contains(postId))
                response.insert(QStringLiteral("post_id"), postId);
            applyServerPostUnread(channelId, response);
            if (callback) {
                callback(true);
            }
        }));
}

void ConversationsManager::synchronizeChannelActivity()
{
    unreadIds_.clear();
    const auto& channels = storage_.channels;
    for (auto it = channels.cbegin(); it != channels.cend(); ++it) {
        const BackendChannel* channel = it.value();
        if (!channel) {
            continue;
        }
        activityTracker.synchronizeChannel(
            channel->id,
            channel->last_post_at,
            static_cast<uint64_t>(std::max(0, channel->total_msg_count)),
            static_cast<uint64_t>(std::max(0, channel->total_msg_count_root)),
            channel->has_total_msg_count_root,
            collapsedThreadsEnabled, channel->last_root_post_at);
        if (activityTracker.isUnread(channel->id))
            unreadIds_.insert(channel->id);
    }
    emit channelActivityReset();
}

void ConversationsManager::recordChannelPost(BackendChannel& channel, const BackendPost& post)
{
    invalidateDeletedUnreadCheck(channel.id);
    const BackendUser* currentUser = storage_.loginUser;
    const bool visible = shouldShowMainTimelinePost(
        post.type, post.props.toObject(),
        currentUser ? currentUser->username : QString());

    if (!visible) {
        // Mattermost stores join/leave posts in channel history but excludes
        // them from TotalMsgCount (Post::ExcludesFromChannelMessageCount).
        // Do not create runtime unread/mentions or fabricate count credits.
        // Real messages retain both websocket and server-count unread paths.
        return;
    }

    activityTracker.recordPost(channel.id, post.create_at, post.isOwnPost(),
                               !post.root_id.isEmpty(), post.currentUserMentioned, post.id,
                               post.priority == QLatin1String("urgent"));
    resurfaceDirectConversation(channel, post.create_at);
    emit channelActivityChanged(channel.id);
}

void ConversationsManager::recordChannelViewed(const BackendChannel& channel)
{
    const bool wasMentioned = activityTracker.hasMention(channel.id);

    activityTracker.recordViewed(
        channel.id,
        channel.last_post_at,
        static_cast<uint64_t>(std::max(0, channel.total_msg_count)),
        static_cast<uint64_t>(std::max(0, channel.total_msg_count_root)),
        channel.has_total_msg_count_root);

    if (wasMentioned) {
        emit channelMentionedChanged(channel.id, false);
    }
    emit channelActivityChanged(channel.id);
}

void ConversationsManager::finishMembershipLoad()
{
    membershipsLoading = false;
    membershipsLoaded = true;
    const auto callbacks = std::move(membershipWaiters);
    membershipWaiters.clear();
    for (const auto& callback : callbacks) {
        if (callback) {
            callback();
        }
    }
}

void ConversationsManager::retrieveChannelMemberships(std::function<void()> callback)
{
    if (!backend || !httpConnector) {
        return;
    }
    if (membershipsLoaded) {
        if (callback) {
            callback();
        }
        return;
    }
    if (callback) {
        membershipWaiters.push_back(std::move(callback));
    }
    if (membershipsLoading) {
        return;
    }
    membershipsLoading = true;

    if (currentUserId().isEmpty()) {
        finishMembershipLoad();
        return;
    }

    const QPointer<QObject> context(sessionConnections);
    backend->fetchChannelMemberships([this, context, generation = ++membershipRequestGeneration](
                                          bool success, const QJsonArray& memberships) {
        if (!context || generation != membershipRequestGeneration)
            return;
        if (!success) {
            membershipsLoading = false;
            QTimer::singleShot(5000, context.data(), [this, generation] {
                if (generation == membershipRequestGeneration)
                    retrieveChannelMemberships();
            });
            return;
        }
        applyChannelMemberships(memberships);
        finishMembershipLoad();
    });
}

void ConversationsManager::applyChannelMemberships(const QJsonArray& memberships, bool partial)
{
    if (!partial)
        mutedChannelIds.clear();
    for (const auto& value : memberships) {
        const auto object = value.toObject();
        const QString channelId = object.value(QStringLiteral("channel_id")).toString();
        const auto notifyProps = object.value(QStringLiteral("notify_props")).toObject();
        const bool muted = notifyProps.value(QStringLiteral("mark_unread")).toString()
            == QStringLiteral("mention");
        const uint64_t readMessageCount = object.value(QStringLiteral("msg_count"))
            .toVariant().toULongLong();
        const bool hasReadRootMessageCount = object.contains(QStringLiteral("msg_count_root"));
        const uint64_t readRootMessageCount = hasReadRootMessageCount
            ? object.value(QStringLiteral("msg_count_root")).toVariant().toULongLong()
            : 0;
        const uint64_t mentionCount = object.value(QStringLiteral("mention_count"))
            .toVariant().toULongLong();
        const bool hasRootMentionCount = object.contains(QStringLiteral("mention_count_root"));
        const uint64_t rootMentionCount = hasRootMentionCount
            ? object.value(QStringLiteral("mention_count_root")).toVariant().toULongLong()
            : 0;

        if (muted)
            mutedChannelIds.insert(channelId);
        else
            mutedChannelIds.remove(channelId);

        activityTracker.setMembership(
            channelId,
            object.value(QStringLiteral("last_viewed_at")).toVariant().toULongLong(),
            readMessageCount,
            readRootMessageCount,
            hasReadRootMessageCount,
            mentionCount,
            rootMentionCount,
            hasRootMentionCount,
            muted, object.value(QStringLiteral("urgent_mention_count")).toVariant().toULongLong());
        if (partial)
            activityTracker.reconcileObservedActivity(channelId);
    }

    synchronizeChannelActivity();
}

void ConversationsManager::finishPreferenceLoad()
{
    preferencesLoaded = true;
    const auto callbacks = std::move(preferenceWaiters);
    preferenceWaiters.clear();
    for (const auto& callback : callbacks) {
        if (callback) {
            callback();
        }
    }
}

void ConversationsManager::retrieveChannelPreferences(std::function<void()> callback)
{
    if (!backend || !httpConnector)
        return;
    if (preferencesLoaded) {
        if (callback)
            callback();
        return;
    }
    if (callback)
        preferenceWaiters.push_back(std::move(callback));
    if (currentUserId().isEmpty()) {
        finishPreferenceLoad();
        return;
    }
    if (backend->preferences().loaded())
        applyChannelPreferences(backend->preferences().snapshot());
    else
        backend->preferences().ensureLoaded();
}

void ConversationsManager::applyChannelPreferences(const QJsonArray& preferences, bool snapshot, bool deleted)
{
    if (snapshot) {
        directChannelVisibility.clear();
        groupChannelVisibility.clear();
        visibleDirectMessagesLimit = defaultVisibleDirectMessages;
        hasCollapsedThreadsPreference = false;
        collapsedThreadsPreference = false;
    }

    bool relevant = snapshot;
    QSet<QString> recencyChanges;
    for (const auto& entry : preferences) {
        const auto object = entry.toObject();
        const auto category = object.value("category").toString();
        const auto name = object.value("name").toString();
        const auto value = object.value("value").toString();
        if (category == directChannelShowCategory || category == groupChannelShowCategory) {
            auto& visibility = category == directChannelShowCategory
                ? directChannelVisibility : groupChannelVisibility;
            if (deleted)
                relevant |= visibility.remove(name) != 0;
            else {
                const bool visible = value != QLatin1String("false");
                relevant |= !visibility.contains(name) || visibility.value(name) != visible;
                visibility.insert(name, visible);
            }
        } else if (category == displaySettingsCategory && name == collapsedReplyThreadsName) {
            const bool enabled = !deleted && value == QLatin1String("on");
            relevant |= hasCollapsedThreadsPreference != !deleted || collapsedThreadsPreference != enabled;
            hasCollapsedThreadsPreference = !deleted;
            collapsedThreadsPreference = enabled;
        } else if (category == sidebarSettingsCategory && name == visibleDirectMessagesName) {
            bool ok = false;
            const int limit = value.toInt(&ok);
            const int next = !deleted && ok && limit > 0
                ? std::min(limit, defaultVisibleDirectMessages) : defaultVisibleDirectMessages;
            relevant |= visibleDirectMessagesLimit != next;
            visibleDirectMessagesLimit = next;
        } else if (!deleted && (category == channelApproximateViewTimeCategory
                                || category == channelOpenTimeCategory)) {
            // A single open/view preference cannot invalidate the account catalog.
            const auto previous = activityTracker.recentTime(name);
            const bool open = category == channelOpenTimeCategory;
            activityTracker.setRecencyTimes(name, open ? 0 : value.toULongLong(),
                                             open ? value.toULongLong() : 0);
            if (!snapshot && previous != activityTracker.recentTime(name))
                recencyChanges.insert(name);
        }
    }
    if (relevant) {
        updateCollapsedThreadsMode();
        emit channelActivityReset();
    } else {
        for (const auto& id : std::as_const(recencyChanges))
            emit channelActivityChanged(id);
    }
    if (snapshot)
        finishPreferenceLoad();
}

int ConversationsManager::maxPostSize() const
{
    return storage_.maxPostSize();
}

void ConversationsManager::retrieveClientConfig(std::function<void()> callback)
{
    if (!backend || !httpConnector) {
        return;
    }
    NetworkRequest request(backend->networkSession(), QStringLiteral("config/client?format=old"));
    httpConnector->get(request, HttpResponseCallback([this, callback](const QJsonDocument& doc) {
        const auto config = doc.object();
        storage_.applyClientLimits(config);
        collapsedThreadsConfig = config.value(QStringLiteral("CollapsedThreads")).toString();
        updateCollapsedThreadsMode();
        if (callback) {
            callback();
        }
    }));
}

void ConversationsManager::updateCollapsedThreadsMode()
{
    bool enabled = false;
    if (collapsedThreadsConfig == QStringLiteral("always_on")) {
        enabled = true;
    } else if (collapsedThreadsConfig == QStringLiteral("disabled")) {
        enabled = false;
    } else if (hasCollapsedThreadsPreference) {
        enabled = collapsedThreadsPreference;
    } else {
        enabled = collapsedThreadsConfig == QStringLiteral("default_on");
    }

    if (collapsedThreadsEnabled == enabled) {
        return;
    }

    collapsedThreadsEnabled = enabled;
    synchronizeChannelActivity();
}

void ConversationsManager::setChannelMuted(BackendChannel& channel, bool muted,
                                     std::function<void(bool)> callback)
{
    if (!backend || !httpConnector) {
        if (callback) callback(false);
        return;
    }
    if (currentUserId().isEmpty()) {
        if (callback) {
            callback(false);
        }
        return;
    }

    NetworkRequest request(backend->networkSession(), QStringLiteral("channels/") + channel.id + QStringLiteral("/members/")
                           + currentUserId() + QStringLiteral("/notify_props"));
    const QJsonObject props {
        {QStringLiteral("mark_unread"), muted ? QStringLiteral("mention") : QStringLiteral("all")},
    };

    httpConnector->put(request, QByteArrayCreator(props),
                      HttpResponseCallback([this, channelId = channel.id, muted, callback](const QJsonDocument&) {
        if (muted) {
            mutedChannelIds.insert(channelId);
        } else {
            mutedChannelIds.remove(channelId);
        }
        activityTracker.setMuted(channelId, muted);
        emit channelMutedChanged(channelId, muted);
        emit channelActivityChanged(channelId);
        if (callback) {
            callback(true);
        }
    }));
}

void ConversationsManager::storeCategories(QString teamId, SidebarTeamState state,
                                     std::function<void(const SidebarTeamState&)> callback,
                                     std::function<void()> errorCallback, bool storeResponse)
{
    QStringList directUserIds;
    for (auto it = state.categories.cbegin(); it != state.categories.cend(); ++it) {
        for (const QString& channelId : visibleChannelIds(*it)) {
            BackendChannel* channel = storage_.getChannelById(channelId);
            if (channel && channel->type == BackendChannel::directChannel && !channel->name.isEmpty()) {
                directUserIds.push_back(channel->name);
            }
        }
    }

    if (!backend || !sessionConnections)
        return;
    const auto statePtr = std::make_shared<SidebarTeamState>(std::move(state));
    const QPointer<QObject> sessionGuard(sessionConnections);
    const auto generation = catalogSnapshotGeneration;
    UserProfileService::instance(*backend).ensureUsers(directUserIds,
        [this, sessionGuard, generation, teamId = std::move(teamId), statePtr, directUserIds, callback, errorCallback, storeResponse] {
            if (!sessionGuard) return;
            if (!backend || generation != catalogSnapshotGeneration || !storage_.getTeamById(teamId)) {
                if (errorCallback) errorCallback();
                return;
            }
            UserProfileService::instance(*backend).ensureStatuses(directUserIds,
                [this, sessionGuard, generation, teamId, statePtr, callback, errorCallback, storeResponse] {
                    if (!sessionGuard) return;
                    if (generation != catalogSnapshotGeneration || !storage_.getTeamById(teamId)) {
                        if (errorCallback) errorCallback();
                        return;
                    }
                    if (storeResponse) {
                        refreshedCategoryTeams.insert(teamId);
                        categoriesByTeam.insert(teamId, *statePtr);
                        rebuildCategoryIndexes();
                        emit categoriesChanged(teamId);
                        if (callback) {
                            callback(categoriesByTeam[teamId]);
                        }
                    } else if (callback) {
                        callback(*statePtr);
                    }
                });
        });
}

void ConversationsManager::retrieveCategories(BackendTeam& team,
                                        std::function<void(const SidebarTeamState&)> callback,
                                        std::function<void()> errorCallback,
                                        bool storeResponse)
{
    if (!backend || !httpConnector) {
        if (errorCallback) errorCallback();
        return;
    }
    const QString teamId = team.id;
    retrieveChannelMemberships([this, teamId, callback, errorCallback, storeResponse] {
        retrieveChannelPreferences([this, teamId, callback, errorCallback, storeResponse] {
            if (!backend || !httpConnector || !storage_.getTeamById(teamId)) {
                if (errorCallback) errorCallback();
                return;
            }
            NetworkRequest request(backend->networkSession(), categoriesPath(teamId));
            const QPointer<QObject> context(sessionConnections);
            httpConnector->get(request, HttpResponseCallback(
                [this, context, generation = catalogSnapshotGeneration, teamId, callback, errorCallback, storeResponse](
                    QVariant status, const QJsonDocument& doc) {
                    if (!context) return;
                    if (generation != catalogSnapshotGeneration || !storage_.getTeamById(teamId)
                        || status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
                        if (errorCallback) {
                            errorCallback();
                        }
                        return;
                    }
                    SidebarTeamState state;
                    const auto object = doc.object();
                    const auto categories = object.value(QStringLiteral("categories"));
                    const auto order = object.value(QStringLiteral("order"));
                    if ((!categories.isArray() && !categories.isNull())
                        || (!order.isArray() && !order.isNull())) {
                        if (errorCallback) errorCallback();
                        return;
                    }

                    for (const auto& categoryValue : categories.toArray()) {
                        SidebarCategory category = SidebarCategory::fromJson(categoryValue.toObject());
                        if (category.id.isEmpty() || state.categories.contains(category.id)) {
                            if (errorCallback) errorCallback();
                            return;
                        }
                        state.categories.insert(category.id, std::move(category));
                    }
                    for (const auto& categoryId : order.toArray()) {
                        state.order.push_back(categoryId.toString());
                    }

                    for (auto it = state.categories.cbegin(); it != state.categories.cend(); ++it) {
                        if (!state.order.contains(it.key())) {
                            state.order.push_back(it.key());
                        }
                    }

                    storeCategories(teamId, std::move(state), callback, errorCallback, storeResponse);
                }));
        });
    });
}

const SidebarTeamState* ConversationsManager::teamState(const QString& teamId) const
{
    auto it = categoriesByTeam.constFind(teamId);
    return it == categoriesByTeam.cend() ? nullptr : &it.value();
}

SidebarTeamState* ConversationsManager::teamState(const QString& teamId)
{
    auto it = categoriesByTeam.find(teamId);
    return it == categoriesByTeam.end() ? nullptr : &it.value();
}

void ConversationsManager::applyLocalTeamState(const QString& teamId, SidebarTeamState state)
{
    if (teamId.isEmpty()) {
        return;
    }
    categoriesByTeam.insert(teamId, std::move(state));
    rebuildCategoryIndexes();
    emit categoriesChanged(teamId);
}

void ConversationsManager::createCategory(
    const QString& teamId,
    const QString& displayName,
    std::function<void(const SidebarCategory&)> callback,
    const QString& insertBeforeCategoryId,
    std::function<void()> errorCallback)
{
    if (!backend || !httpConnector) {
        if (errorCallback) errorCallback();
        return;
    }
    const QString name = displayName.trimmed();
    if (teamId.isEmpty() || name.isEmpty() || currentUserId().isEmpty()) {
        if (errorCallback) errorCallback();
        return;
    }

    SidebarCategory category;
    category.userId = currentUserId();
    category.teamId = teamId;
    category.sorting = QStringLiteral("manual");
    category.type = QStringLiteral("custom");
    category.displayName = name;

    QJsonObject payload = category.toJson();
    payload.remove(QStringLiteral("id"));
    payload.remove(QStringLiteral("sort_order"));

    NetworkRequest request(backend->networkSession(), categoriesPath(teamId));
    httpConnector->post(request, QByteArrayCreator(payload),
        HttpResponseCallback(
            [this, teamId, callback, insertBeforeCategoryId, errorCallback](
                QVariant status, const QJsonDocument& doc) {
        if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
            if (errorCallback) errorCallback();
            return;
        }
        SidebarCategory created = SidebarCategory::fromJson(doc.object());
        if (created.id.isEmpty()) {
            if (errorCallback) errorCallback();
            return;
        }

        SidebarTeamState& state = categoriesByTeam[teamId];
        const bool insertBefore = !insertBeforeCategoryId.isEmpty()
            && state.order.contains(insertBeforeCategoryId);
        const QStringList order = sidebarCategoryOrderBefore(
            state.order, created.id, insertBeforeCategoryId);
        state.categories.insert(created.id, created);
        state.order = order;

        // The server creates a category at the end. Place it correctly in the
        // live sidebar BEFORE notifying the view (no bottom-of-list flash).
        rebuildCategoryIndexes();
        emit categoriesChanged(teamId);
        if (callback) {
            callback(state.categories[created.id]);
        }

        if (insertBefore) {
            // Persist the exact order for other clients and reconnections.
            // The existing order endpoint is also used by category DnD.
            updateCategoryOrder(teamId, order, {}, [this, teamId, errorCallback] {
                if (BackendTeam* team = storage_.getTeamById(teamId)) {
                    retrieveCategories(*team); // Restore authoritative order on failure.
                }
                if (errorCallback) errorCallback();
            });
        }
    }));
}

void ConversationsManager::deleteCategory(const QString& teamId,
                                    const QString& categoryId,
                                    std::function<void(bool)> callback)
{
    if (!backend || !httpConnector) {
        if (callback) callback(false);
        return;
    }
    SidebarTeamState* state = teamState(teamId);
    const SidebarCategory* category = state ? state->category(categoryId) : nullptr;
    if (!category || !category->isCustom()) {
        if (callback) callback(false);
        return;
    }
    NetworkRequest request(backend->networkSession(), categoriesPath(teamId) + QLatin1Char('/') + categoryId);
    httpConnector->del(request, QByteArrayCreator(QJsonObject()),
        HttpResponseCallback([this, teamId, callback](QVariant status,
                                                     const QJsonDocument&) {
        if (status.toInt() != QNetworkReply::NoError) {
            if (callback) callback(false);
            return;
        }
        BackendTeam* team = storage_.getTeamById(teamId);
        if (!team) {
            if (callback) callback(false);
            return;
        }
        // Server moves conversations back to their default categories. Get
        // the authoritative state, including membership and category order.
        retrieveCategories(*team,
            [callback](const SidebarTeamState&) {
                if (callback) callback(true);
            },
            [callback] {
                if (callback) callback(false);
            });
    }));
}

void ConversationsManager::setCategoryCollapsed(const QString& teamId, const QString& categoryId, bool collapsed)
{
    auto* state = teamState(teamId);
    auto* category = state ? state->category(categoryId) : nullptr;
    if (!backend || !category || category->collapsed == collapsed)
        return;
    category->collapsed = collapsed;
    auto pending = pendingCategoryCollapses.find(qMakePair(teamId, categoryId));
    if (pending != pendingCategoryCollapses.end())
        pending.value() = true;
    else
        sendCategoryCollapse(*category);
    emit categoriesChanged(teamId);
}

void ConversationsManager::sendCategoryCollapse(const SidebarCategory& category)
{
    const auto key = qMakePair(category.teamId, category.id);
    pendingCategoryCollapses.insert(key, false);
    const auto finish = [this, key, sent = category.collapsed](bool success) {
        const auto pending = pendingCategoryCollapses.find(key);
        if (pending == pendingCategoryCollapses.end())
            return;
        const bool toggledAgain = pending.value();
        pendingCategoryCollapses.erase(pending);

        auto* state = teamState(key.first);
        auto* item = state ? state->category(key.second) : nullptr;
        // Each PUT flips the last confirmed value. A newer toggle may have
        // returned to the same value as the failed request.
        const bool confirmed = success ? sent : !sent;
        if (!item || item->collapsed == confirmed)
            return;
        if (toggledAgain) {
            sendCategoryCollapse(*item);
        } else if (!success) {
            item->collapsed = confirmed;
            emit categoriesChanged(key.first);
        }
    };
    // The echoed category can predate membership changes. Always send the
    // next toggle from the live category and never reapply that snapshot.
    updateCategory(category, [finish](const SidebarCategory&) { finish(true); },
                   [finish] { finish(false); }, /*storeResponse=*/false);
}

void ConversationsManager::updateCategory(const SidebarCategory& category,
                                    std::function<void(const SidebarCategory&)> callback,
                                    std::function<void()> errorCallback,
                                    bool storeResponse)
{
    if (!backend || !httpConnector) {
        if (errorCallback) errorCallback();
        return;
    }
    NetworkRequest request(backend->networkSession(), categoriesPath(category.teamId) + QLatin1Char('/') + category.id);
    httpConnector->put(request, QByteArrayCreator(category.toJson()),
                      HttpResponseCallback([this, teamId = category.teamId, callback,
                                            errorCallback, storeResponse](
                                               QVariant status, const QJsonDocument& doc) {
        if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
            if (errorCallback) {
                errorCallback();
            }
            return;
        }
        SidebarCategory updated = SidebarCategory::fromJson(doc.object());
        if (updated.id.isEmpty()) {
            if (errorCallback) {
                errorCallback();
            }
            return;
        }
        if (storeResponse) {
            categoriesByTeam[teamId].categories.insert(updated.id, updated);
            rebuildCategoryIndexes();
            emit categoriesChanged(teamId);
            if (callback) {
                callback(categoriesByTeam[teamId].categories[updated.id]);
            }
        } else if (callback) {
            callback(updated);
        }
    }));
}

void ConversationsManager::updateCategories(const QString& teamId, const QVector<SidebarCategory>& categories,
                                      std::function<void(const SidebarTeamState&)> callback,
                                      std::function<void()> errorCallback,
                                      bool storeResponse)
{
    if (!backend || !httpConnector) {
        if (errorCallback) errorCallback();
        return;
    }
    QJsonArray payload;
    for (const auto& category : categories) {
        payload.push_back(category.toJson());
    }

    NetworkRequest request(backend->networkSession(), categoriesPath(teamId));
    httpConnector->put(request, QByteArrayCreator(payload),
                      HttpResponseCallback([this, teamId, callback, errorCallback,
                                            storeResponse](QVariant status,
                                                           const QJsonDocument& doc) {
        if (status.toInt() != QNetworkReply::NoError || !doc.isArray()) {
            if (errorCallback) {
                errorCallback();
            }
            return;
        }

        SidebarTeamState responseState = categoriesByTeam.value(teamId);
        for (const auto& value : doc.array()) {
            SidebarCategory updated = SidebarCategory::fromJson(value.toObject());
            if (!updated.id.isEmpty()) {
                responseState.categories.insert(updated.id, std::move(updated));
            }
        }

        if (storeResponse) {
            categoriesByTeam.insert(teamId, std::move(responseState));
            rebuildCategoryIndexes();
            emit categoriesChanged(teamId);
            if (callback) {
                callback(categoriesByTeam[teamId]);
            }
        } else if (callback) {
            callback(responseState);
        }
    }));
}

void ConversationsManager::updateCategoryOrder(const QString& teamId, const QStringList& order,
                                         std::function<void()> callback,
                                         std::function<void()> errorCallback,
                                         bool storeResponse)
{
    if (!backend || !httpConnector) {
        if (errorCallback) errorCallback();
        return;
    }
    QJsonArray payload;
    for (const auto& categoryId : order) {
        payload.push_back(categoryId);
    }

    NetworkRequest request(backend->networkSession(), categoriesPath(teamId) + QStringLiteral("/order"));
    httpConnector->put(request, QByteArrayCreator(payload),
                      HttpResponseCallback([this, teamId, callback, errorCallback,
                                            storeResponse](QVariant status,
                                                           const QJsonDocument& doc) {
        if (status.toInt() != QNetworkReply::NoError || !doc.isArray()) {
            if (errorCallback) {
                errorCallback();
            }
            return;
        }
        QStringList updatedOrder;
        for (const auto& value : doc.array()) {
            updatedOrder.push_back(value.toString());
        }
        if (storeResponse) {
            categoriesByTeam[teamId].order = updatedOrder;
            emit categoriesChanged(teamId);
        }
        if (callback) {
            callback();
        }
    }));
}

} // namespace Mattermost
