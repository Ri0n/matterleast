/**
 * @file ConversationsManager.cpp
 * @brief Mattermost sidebar categories and per-channel notification state.
 */

#include "ConversationsManager.h"
#include "SidebarConversationSearchPolicy.h"

#include <algorithm>
#include <memory>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>

#include "backend/Backend.h"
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

SidebarCategory SidebarCategory::fromJson(const QJsonObject& object)
{
    SidebarCategory category;
    category.id = object.value(QStringLiteral("id")).toString();
    category.userId = object.value(QStringLiteral("user_id")).toString();
    category.teamId = object.value(QStringLiteral("team_id")).toString();
    category.sortOrder = object.value(QStringLiteral("sort_order")).toVariant().toLongLong();
    category.sorting = object.value(QStringLiteral("sorting")).toString();
    category.type = object.value(QStringLiteral("type")).toString();
    category.displayName = object.value(QStringLiteral("display_name")).toString();
    category.muted = object.value(QStringLiteral("muted")).toBool();
    category.collapsed = object.value(QStringLiteral("collapsed")).toBool();

    for (const auto& channelId : object.value(QStringLiteral("channel_ids")).toArray()) {
        category.channelIds.push_back(channelId.toString());
    }

    return category;
}

QJsonObject SidebarCategory::toJson() const
{
    QJsonArray channels;
    for (const auto& channelId : channelIds) {
        channels.push_back(channelId);
    }

    return QJsonObject {
        {QStringLiteral("id"), id},
        {QStringLiteral("user_id"), userId},
        {QStringLiteral("team_id"), teamId},
        {QStringLiteral("sort_order"), static_cast<double>(sortOrder)},
        {QStringLiteral("sorting"), sorting},
        {QStringLiteral("type"), type},
        {QStringLiteral("display_name"), displayName},
        {QStringLiteral("muted"), muted},
        {QStringLiteral("collapsed"), collapsed},
        {QStringLiteral("channel_ids"), channels},
    };
}

SidebarCategory* SidebarTeamState::category(const QString& categoryId)
{
    auto it = categories.find(categoryId);
    return it == categories.end() ? nullptr : &it.value();
}

const SidebarCategory* SidebarTeamState::category(const QString& categoryId) const
{
    auto it = categories.constFind(categoryId);
    return it == categories.cend() ? nullptr : &it.value();
}

SidebarCategory* SidebarTeamState::categoryByType(const QString& type)
{
    for (auto it = categories.begin(); it != categories.end(); ++it) {
        if (it->type == type) {
            return &it.value();
        }
    }
    return nullptr;
}

const SidebarCategory* SidebarTeamState::categoryByType(const QString& type) const
{
    for (auto it = categories.cbegin(); it != categories.cend(); ++it) {
        if (it->type == type) {
            return &it.value();
        }
    }
    return nullptr;
}

ConversationsManager::ConversationsManager(Storage& storage, QObject* parent)
    : QObject(parent), storage_(storage)
{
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
    connect(session, &Backend::sessionEnding, context,
            [this, session] { detachBackend(*session); });
    connect(session, &Backend::realtimeGapCatalogRecovered, context, [this] {
        activityTracker.beginMembershipEpoch();
        ++membershipRequestGeneration;
        ++preferenceRequestGeneration;
        ++catalogSnapshotGeneration;
        membershipsLoading = false;
        preferencesLoading = false;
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
    connect(session, &Backend::onNewPost, sessionConnections.data(),
            [this](BackendChannel& channel, const BackendPost& post) {
        recordChannelPost(channel, post);
    });
    connect(session, &Backend::onAllTeamChannelsPopulated, sessionConnections.data(),
            [this] {
        for (auto it = categoriesByTeam.begin(); it != categoriesByTeam.end();) {
            if (!storage_.getTeamById(it.key()))
                it = categoriesByTeam.erase(it);
            else
                ++it;
        }
        rebuildMutedCategoryIndex();
        synchronizeChannelActivity();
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
    connect(backend.data(), &Backend::onNewPost, context,
            [this](BackendChannel& channel, const BackendPost& post) {
        if (channel.type != BackendChannel::directChannel
            && channel.type != BackendChannel::groupChannel)
            return;
        resurfaceDirectConversation(channel, post.create_at);
        admitStoredConversation(channel);
    });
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

void ConversationsManager::detachBackend(Backend& session)
{
    if (backend != &session)
        return;
    backend.clear();
    activityTracker.beginMembershipEpoch();
    ++membershipRequestGeneration;
    ++preferenceRequestGeneration;
    ++catalogSnapshotGeneration;
    sessionProjectionStarted = false;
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
    preferencesLoading = false;
    _pendingDeletedUnreadChecks.clear();
    pendingReadCheckpoints_.clear();
    recentReadCheckpointIds_.clear();
}

void ConversationsManager::invalidateCachedReads()
{
    // Keep the current snapshot visible until the replacement arrives.
    // Existing retrieval APIs coalesce concurrent loads.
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
    ++preferenceRequestGeneration;
    ++catalogSnapshotGeneration;
    if (httpConnector) httpConnector->reset();
    mutedChannelIds.clear();
    mutedCategoryChannelIds.clear();
    _conversationSearchTerm.clear();
    categoriesByTeam.clear();
    activityTracker.clear();
    _pendingDeletedUnreadChecks.clear();
    pendingReadCheckpoints_.clear();
    recentReadCheckpointIds_.clear();
    directChannelVisibility.clear();
    groupChannelVisibility.clear();
    visibleDirectMessagesLimit = defaultVisibleDirectMessages;
    membershipWaiters.clear();
    preferenceWaiters.clear();
    membershipsLoading = false;
    membershipsLoaded = false;
    preferencesLoading = false;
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
    if (!destination || channelId.isEmpty()
        || !storage_.getChannelById(channelId)) {
        if (callback) callback(false);
        return;
    }

    const SidebarCategory* source = nullptr;
    for (const QString& id : state->order) {
        const SidebarCategory* candidate = state->category(id);
        if (candidate && candidate->channelIds.contains(channelId)) {
            source = candidate;
            break;
        }
    }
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
    if (!state || !channel) {
        if (callback) callback(false);
        return;
    }
    const SidebarCategory* source = nullptr;
    for (const QString& id : state->order) {
        const SidebarCategory* candidate = state->category(id);
        if (candidate && candidate->channelIds.contains(channelId)) {
            source = candidate;
            break;
        }
    }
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
    if (category->channelIds.isEmpty()) {
        if (callback) callback(true);
        return;
    }

    // Official API supports one request with all category members, including
    // currently hidden/capped DMs: POST /channels/members/{user_id}/mark_read.
    QJsonArray payload;
    for (const QString& id : category->channelIds) {
        payload.append(id);
    }
    NetworkRequest request(backend->networkSession(), QStringLiteral("channels/members/")
                           + currentUserId() + QStringLiteral("/mark_read"));
    httpConnector->post(request, QByteArrayCreator(payload),
        HttpResponseCallback([this, callback](QVariant status,
                                             const QJsonDocument& doc) {
        const bool success = status.toInt() == QNetworkReply::NoError
            && doc.isObject();
        if (success) {
            const QJsonObject viewedTimes = doc.object().value(
                QStringLiteral("last_viewed_at_times")).toObject();
            for (auto it = viewedTimes.constBegin(); it != viewedTimes.constEnd(); ++it) {
                BackendChannel* channel =
                    storage_.getChannelById(it.key());
                if (channel) {
                    applyServerChannelViewed(*channel,
                        it.value().toVariant().toULongLong());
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

void ConversationsManager::rebuildMutedCategoryIndex()
{
    QSet<QString> next;
    for (auto teamIt = categoriesByTeam.cbegin(); teamIt != categoriesByTeam.cend(); ++teamIt) {
        for (auto it = teamIt->categories.cbegin();
             it != teamIt->categories.cend(); ++it) {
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
    if (!activityTracker.isTracked(channelId)) {
        return false;
    }

    for (auto teamIt = categoriesByTeam.cbegin(); teamIt != categoriesByTeam.cend(); ++teamIt) {
        const SidebarTeamState& state = teamIt.value();
        for (auto categoryIt = state.categories.cbegin(); categoryIt != state.categories.cend(); ++categoryIt) {
            if (visibleChannelIds(*categoryIt).contains(channelId)) {
                return true;
            }
        }
    }
    return false;
}

bool ConversationsManager::isChannelUnread(const BackendChannel& channel) const
{
    return activityTracker.isUnread(channel.id);
}

bool ConversationsManager::usesRootUnreadCounts(const BackendChannel& channel) const
{
    return activityTracker.usesRootUnreadCounts(channel.id);
}

uint64_t ConversationsManager::channelActivityTime(const BackendChannel& channel) const
{
    return std::max(activityTracker.activityTime(channel.id), channel.last_post_at);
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

void ConversationsManager::setConversationSearchTerm(const QString& term)
{
    const QString normalized = term.trimmed();
    if (_conversationSearchTerm == normalized)
        return;
    _conversationSearchTerm = normalized;
    emit conversationSearchChanged();
}

QStringList ConversationsManager::visibleDirectConversationIds(const BackendChannel* current) const
{
    struct Candidate {
        const BackendChannel* channel;
        bool unread;
        bool pinned;
    };
    const auto& storage = storage_;
    if (current && &current->storage != &storage_)
        current = nullptr;
    const bool searching = conversationSearchActive();

    // Favorites can belong to any team but must survive a DM history limit.
    // Build the set once, rather than searching every team for every DM.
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

    QVector<Candidate> candidates;
    const auto consider = [&](const BackendChannel* channel) {
        if (!channel || (channel->type != BackendChannel::directChannel
                          && channel->type != BackendChannel::groupChannel))
            return;
        if (channel->type == BackendChannel::directChannel
            && storage.loginUser && channel->name == storage.loginUser->id)
            return; // Self DM has a dedicated Personal destination.
        if (channel->delete_at != 0 && (searching || channel != current))
            return;
        const bool unread = isChannelUnread(*channel);
        const bool favorite = favorites.contains(channel->id);
        if (!searching && isDirectChannelManuallyHidden(*channel)
            && !unread && !favorite && channel != current)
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
        candidates.push_back({channel, unread,
                              unread || favorite || channel == current});
    };

    // Storage owns each channel once, independent of Mattermost team categories.
    for (const auto& channel : storage.directChannels.channels)
        consider(channel.get());
    for (const auto& channel : storage.groupChannels.channels)
        consider(channel.get());

    if (!searching) {
        std::stable_sort(candidates.begin(), candidates.end(),
                         [this, current](const Candidate& a, const Candidate& b) {
            if (a.pinned != b.pinned)
                return a.pinned;
            if (a.channel == current && b.channel != current)
                return true;
            if (b.channel == current && a.channel != current)
                return false;
            if (a.unread != b.unread)
                return a.unread;
            return std::max({channelRecentTime(*a.channel),
                             a.channel->last_post_at, a.channel->create_at})
                > std::max({channelRecentTime(*b.channel),
                            b.channel->last_post_at, b.channel->create_at});
        });
        int pinned = 0;
        for (const Candidate& candidate : candidates)
            pinned += candidate.pinned ? 1 : 0;
        const int limit = std::max(visibleDirectMessagesLimit, pinned);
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
    if (currentChannel && &currentChannel->storage != &storage_)
        currentChannel = nullptr;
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
        if (channel->delete_at != 0
            && (searchingDirects || channel != currentChannel)) {
            continue;
        }
        if (searchingDirects && !matchesSearch(channel)) {
            continue;
        }

        const bool unread = isChannelUnread(*channel);
        if (!searchingDirects && directs
            && isDirectChannelManuallyHidden(*channel)
            && !unread && channel != currentChannel) {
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
                         [this, currentChannel](const Candidate& a, const Candidate& b) {
            if (a.channel == currentChannel && b.channel != currentChannel) {
                return true;
            }
            if (b.channel == currentChannel && a.channel != currentChannel) {
                return false;
            }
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
        for (auto it = storage_.directChannelsByUser.cbegin();
             it != storage_.directChannelsByUser.cend(); ++it) {
            BackendChannel* channel = it.value();
            if (channel && channel->name != currentUserId()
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
        std::sort(result.begin(), result.end(),
                  [this, &displayName](const QString& leftId, const QString& rightId) {
            const BackendChannel* left =
                storage_.getChannelById(leftId);
            const BackendChannel* right =
                storage_.getChannelById(rightId);
            if (!left || !right) {
                return left != nullptr;
            }
            return conversationSearchOrderBefore(
                left->last_post_at, displayName(left), leftId,
                right->last_post_at, displayName(right), rightId);
        });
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

uint64_t ConversationsManager::channelUnreadMessageCount(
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
    activityTracker.markUnread(
        channelId,
        field("last_viewed_at"),
        field("msg_count"),
        field("msg_count_root"),
        data.contains(QStringLiteral("msg_count_root")),
        field("mention_count"),
        field("mention_count_root"),
        data.contains(QStringLiteral("mention_count_root")));
    if (wasMentioned != activityTracker.hasMention(channelId)) {
        emit channelMentionedChanged(channelId,
                                     activityTracker.hasMention(channelId));
    }
    emit channelActivityChanged(channelId);
    const bool ownReadCheckpoint = recentReadCheckpointIds_.contains(
        data.value(QStringLiteral("post_id")).toString());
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

    markPostUnread(nextUnreadPostId,
        [this, channelId, callback = std::move(callback)](bool success) mutable {
        const PendingReadCheckpoint pending =
            pendingReadCheckpoints_.take(channelId);
        // Even if the originating ChatLogWidget was closed, complete a
        // full-read transition that overtook the older partial checkpoint.
        if (pending.fullReadRequested) {
            if (BackendChannel* channel =
                    storage_.getChannelById(channelId)) {
                markChannelViewedLocally(*channel);
                if (backend) backend->markChannelAsViewed(*channel);
            }
        }
        if (callback) {
            callback(success);
        }
    });
}

void ConversationsManager::markPostUnread(const QString& postId,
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
        HttpResponseCallback([this, callback = std::move(callback)](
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

            applyServerPostUnread(channelId, object);
            if (callback) {
                callback(true);
            }
        }));
}

void ConversationsManager::synchronizeChannelActivity()
{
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
            collapsedThreadsEnabled);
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
                               !post.root_id.isEmpty(), post.currentUserMentioned);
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
            muted);
        if (partial)
            activityTracker.reconcileObservedActivity(channelId);
    }

    synchronizeChannelActivity();
}

void ConversationsManager::finishPreferenceLoad()
{
    preferencesLoading = false;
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
    if (!backend || !httpConnector) {
        return;
    }
    if (preferencesLoaded) {
        if (callback) {
            callback();
        }
        return;
    }
    if (callback) {
        preferenceWaiters.push_back(std::move(callback));
    }
    if (preferencesLoading) {
        return;
    }
    preferencesLoading = true;

    if (currentUserId().isEmpty()) {
        finishPreferenceLoad();
        return;
    }

    NetworkRequest request(backend->networkSession(), QStringLiteral("users/") + currentUserId() + QStringLiteral("/preferences"));
    const QPointer<QObject> context(sessionConnections);
    httpConnector->get(request, HttpResponseCallback(
        [this, context, generation = ++preferenceRequestGeneration](QVariant status, const QJsonDocument& doc) {
        if (!context || generation != preferenceRequestGeneration)
            return;
        if (status.toInt() != QNetworkReply::NoError || !doc.isArray()) {
            preferencesLoading = false;
            QTimer::singleShot(5000, context.data(), [this, generation] {
                if (generation == preferenceRequestGeneration)
                    retrieveChannelPreferences();
            });
            return;
        }
        QMap<QString, uint64_t> approximateViewTimes;
        QMap<QString, uint64_t> openTimes;
        directChannelVisibility.clear();
        groupChannelVisibility.clear();
        visibleDirectMessagesLimit = defaultVisibleDirectMessages;
        hasCollapsedThreadsPreference = false;

        for (const auto& value : doc.array()) {
            const QJsonObject object = value.toObject();
            const QString category = object.value(QStringLiteral("category")).toString();
            const QString name = object.value(QStringLiteral("name")).toString();
            const QString preferenceValue = object.value(QStringLiteral("value")).toString();

            if (category == channelApproximateViewTimeCategory) {
                approximateViewTimes.insert(name, preferenceValue.toULongLong());
            } else if (category == channelOpenTimeCategory) {
                openTimes.insert(name, preferenceValue.toULongLong());
            } else if (category == displaySettingsCategory && name == collapsedReplyThreadsName) {
                hasCollapsedThreadsPreference = true;
                collapsedThreadsPreference = preferenceValue == QStringLiteral("on");
            } else if (category == sidebarSettingsCategory && name == visibleDirectMessagesName) {
                bool ok = false;
                const int limit = preferenceValue.toInt(&ok);
                if (ok && limit > 0) {
                    visibleDirectMessagesLimit = std::min(limit, defaultVisibleDirectMessages);
                }
            } else if (category == directChannelShowCategory) {
                directChannelVisibility.insert(name, preferenceValue != QStringLiteral("false"));
            } else if (category == groupChannelShowCategory) {
                groupChannelVisibility.insert(name, preferenceValue != QStringLiteral("false"));
            }
        }

        QSet<QString> channelIds;
        for (auto it = approximateViewTimes.cbegin(); it != approximateViewTimes.cend(); ++it) {
            channelIds.insert(it.key());
        }
        for (auto it = openTimes.cbegin(); it != openTimes.cend(); ++it) {
            channelIds.insert(it.key());
        }
        for (const QString& channelId : channelIds) {
            activityTracker.setRecencyTimes(
                channelId,
                approximateViewTimes.value(channelId, 0),
                openTimes.value(channelId, 0));
        }

        updateCollapsedThreadsMode();
        emit channelActivityReset();
        finishPreferenceLoad();
    }));
}

void ConversationsManager::retrieveClientConfig(std::function<void()> callback)
{
    if (!backend || !httpConnector) {
        return;
    }
    NetworkRequest request(backend->networkSession(), QStringLiteral("config/client?format=old"));
    httpConnector->get(request, HttpResponseCallback([this, callback](const QJsonDocument& doc) {
        collapsedThreadsConfig = doc.object().value(QStringLiteral("CollapsedThreads")).toString();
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
                        categoriesByTeam.insert(teamId, *statePtr);
                        rebuildMutedCategoryIndex();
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
    rebuildMutedCategoryIndex();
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
        rebuildMutedCategoryIndex();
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
            rebuildMutedCategoryIndex();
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
            rebuildMutedCategoryIndex();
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
