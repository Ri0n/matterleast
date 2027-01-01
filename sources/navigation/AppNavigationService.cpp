#include "AppNavigationService.h"

#include <functional>
#include <utility>

#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QPointer>

#include "backend/Backend.h"
#include "backend/ChannelReferenceService.h"
#include "backend/HTTPConnector.h"
#include "backend/HttpResponseCallback.h"
#include "backend/NetworkRequest.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "navigation/MattermostUrlRouter.h"
#include "navigation/HashtagLink.h"
#include "options/MLOptions.h"
#include "Settings.h"

namespace Mattermost {
namespace {

bool automaticallyOpenThreads()
{
    return MLOptions::instance()->value<bool>(
        OPEN_UNREAD_CONVERSATION_THREAD, OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT);
}

Q_LOGGING_CATEGORY(lcNavigationResolve, "mattermost.navigation.resolve", QtWarningMsg)

/**
 * Resolve a cold permalink without assuming that its channel is already in
 * Storage. PostRepository deliberately cannot materialize a post until its
 * BackendChannel exists, so navigation first resolves the post identity, then
 * lazily fetches the missing channel, and finally hands the authoritative post
 * snapshot back to PostRepository for normal resident/cache ingestion.
 */
class NavigationPostResolver final : public QObject
{
public:
    using Callback = std::function<void(BackendChannel*)>;

    NavigationPostResolver(Backend& sourceBackend, PostRepository& sourceRepository,
                           QString targetPostId,
                           Callback completed,
                           QObject* parent)
        : QObject(parent)
        , backend(sourceBackend)
        , repository(sourceRepository)
        , postId(std::move(targetPostId))
        , callback(std::move(completed))
        , httpConnector(sourceBackend.httpTransport())
    {
        // Cold permalink resolution uses the existing account transport.
    }

    void start()
    {
        if (postId.isEmpty()) {
            qCWarning(lcNavigationResolve) << "Cannot resolve an empty post id";
            finish(nullptr);
            return;
        }

        qCDebug(lcNavigationResolve) << "Resolving post" << postId;
        QPointer<NavigationPostResolver> guard(this);
        NetworkRequest request(backend.networkSession(), QStringLiteral("posts/") + postId);
        httpConnector.get(request, HttpResponseCallback(
            [guard](QVariant status, const QJsonDocument& doc) {
                if (guard) {
                    guard->handlePost(status, doc);
                }
            }));
    }

private:
    void handlePost(QVariant status, const QJsonDocument& doc)
    {
        if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
            qCWarning(lcNavigationResolve)
                << "Failed to resolve post" << postId
                << "network status" << status.toInt();
            finish(nullptr);
            return;
        }

        postObject = doc.object();
        channelId = postObject.value(QStringLiteral("channel_id")).toString();
        if (channelId.isEmpty()) {
            qCWarning(lcNavigationResolve)
                << "Resolved post has no channel id" << postId;
            finish(nullptr);
            return;
        }

        if (BackendChannel* channel = backend.getStorage().getChannelById(channelId)) {
            finishWithChannel(channel);
            return;
        }

        qCDebug(lcNavigationResolve)
            << "Post" << postId << "requires missing channel" << channelId;
        requestChannel();
    }

    void requestChannel()
    {
        QPointer<NavigationPostResolver> guard(this);
        NetworkRequest request(backend.networkSession(), QStringLiteral("channels/") + channelId);
        httpConnector.get(request, HttpResponseCallback(
            [guard](QVariant status, const QJsonDocument& doc) {
                if (guard) {
                    guard->handleChannel(status, doc);
                }
            }));
    }

    void handleChannel(QVariant status, const QJsonDocument& doc)
    {
        if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
            qCWarning(lcNavigationResolve)
                << "Failed to load channel" << channelId
                << "for post" << postId
                << "network status" << status.toInt();
            finish(nullptr);
            return;
        }

        channelObject = doc.object();
        const QString returnedId = channelObject.value(QStringLiteral("id")).toString();
        if (returnedId != channelId) {
            qCWarning(lcNavigationResolve)
                << "Channel lookup returned unexpected id" << returnedId
                << "while resolving" << channelId;
            finish(nullptr);
            return;
        }

        if (BackendChannel* existing = backend.getStorage().getChannelById(channelId)) {
            finishWithChannel(existing);
            return;
        }

        const QString type = channelObject.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("D") || type == QLatin1String("G")) {
            finishWithChannel(materializeChannel());
            return;
        }

        const QString teamId = channelObject.value(QStringLiteral("team_id")).toString();
        if (teamId.isEmpty()) {
            qCWarning(lcNavigationResolve)
                << "Channel" << channelId << "has no team id";
            finish(nullptr);
            return;
        }

        if (backend.getStorage().getTeamById(teamId)) {
            finishWithChannel(materializeChannel());
            return;
        }

        requestTeam(teamId);
    }

    void requestTeam(const QString& teamId)
    {
        qCDebug(lcNavigationResolve)
            << "Channel" << channelId << "requires missing team" << teamId;
        QPointer<NavigationPostResolver> guard(this);
        NetworkRequest request(backend.networkSession(), QStringLiteral("teams/") + teamId);
        httpConnector.get(request, HttpResponseCallback(
            [guard, teamId](QVariant status, const QJsonDocument& doc) {
                if (guard) {
                    guard->handleTeam(teamId, status, doc);
                }
            }));
    }

    void handleTeam(const QString& teamId, QVariant status, const QJsonDocument& doc)
    {
        if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
            qCWarning(lcNavigationResolve)
                << "Failed to load team" << teamId
                << "for channel" << channelId
                << "network status" << status.toInt();
            finish(nullptr);
            return;
        }

        Storage& storage = backend.getStorage();
        BackendTeam* team = storage.getTeamById(teamId);
        if (!team) {
            storage.addTeam(doc.object());
            team = storage.getTeamById(teamId);
        }
        if (!team) {
            qCWarning(lcNavigationResolve)
                << "Could not materialize team" << teamId
                << "for channel" << channelId;
            finish(nullptr);
            return;
        }

        finishWithChannel(materializeChannel());
    }

    BackendChannel* materializeChannel()
    {
        Storage& storage = backend.getStorage();
        if (BackendChannel* existing = storage.getChannelById(channelId)) {
            return existing;
        }

        const QString type = channelObject.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("D")) {
            return storage.addDirectChannel(channelObject);
        }
        if (type == QLatin1String("G")) {
            return storage.addGroupChannel(channelObject);
        }

        const QString teamId = channelObject.value(QStringLiteral("team_id")).toString();
        BackendTeam* team = storage.getTeamById(teamId);
        if (!team) {
            return nullptr;
        }
        return storage.addTeamChannel(*team, channelObject, false);
    }

    void finishWithChannel(BackendChannel* channel)
    {
        if (!channel) {
            qCWarning(lcNavigationResolve)
                << "Could not materialize channel" << channelId
                << "for post" << postId;
            finish(nullptr);
            return;
        }

        if (!repository.ingestFetchedPost(postObject)) {
            qCWarning(lcNavigationResolve)
                << "Could not ingest resolved post" << postId
                << "into channel" << channel->id;
        }

        qCDebug(lcNavigationResolve)
            << "Resolved post" << postId << "to channel" << channel->id;
        finish(channel);
    }

    void finish(BackendChannel* channel)
    {
        Callback completed = std::move(callback);
        deleteLater();
        if (completed) {
            completed(channel);
        }
    }

    Backend& backend;
    PostRepository& repository;
    QString postId;
    QString channelId;
    QJsonObject postObject;
    QJsonObject channelObject;
    Callback callback;
    HTTPConnector& httpConnector;
};

} // namespace

AppNavigationService::AppNavigationService(Storage& accountStorage, PostRepository& accountRepository,
                                           QObject* parent)
    : QObject(parent)
    , storage(accountStorage)
    , repository(accountRepository)
{
    setObjectName(QStringLiteral("appNavigationService"));
}

void AppNavigationService::setBackend(Backend* session)
{
    if (session && &session->getStorage() != &storage)
        return;
    if (backend == session)
        return;
    disconnect(sessionEndingConnection);
    cancelPendingNavigation();
    // Invalidate only transport requests. The presentation belongs to the
    // retained service and resolves the current session when necessary.
    backend = session;
    if (session)
        sessionEndingConnection = connect(session, &Backend::sessionEnding, this,
            [this, session] { detachBackend(*session); });
}

void AppNavigationService::detachBackend(Backend& session)
{
    if (backend == &session)
        setBackend(nullptr);
}

bool AppNavigationService::bindPresentation(QObject& owner, ExistingDestinationActivator activate,
                                             UnreadContextRequired needsContext)
{
    if (presentationOwner == &owner)
        return false;

    if (presentationOwner)
        unbindPresentation(*presentationOwner);
    presentationOwner = &owner;
    existingDestinationActivator = std::move(activate);
    unreadContextRequired = std::move(needsContext);
    presentationDestroyed = connect(&owner, &QObject::destroyed, this, [this] {
        cancelPendingNavigation();
        presentationOwner.clear();
        existingDestinationActivator = {};
        unreadContextRequired = {};
    });
    return true;
}

void AppNavigationService::unbindPresentation(QObject& owner)
{
    if (presentationOwner != &owner)
        return;
    cancelPendingNavigation();
    disconnect(this, nullptr, &owner, nullptr);
    disconnect(presentationDestroyed);
    presentationOwner.clear();
    existingDestinationActivator = {};
    unreadContextRequired = {};
}

quint64 AppNavigationService::beginNavigation()
{
    const quint64 generation = navigationRequests.begin();
    emit navigationStarted();
    return generation;
}

bool AppNavigationService::activateExistingDestination(
    const QString& channelId,
    const QString& rootId,
    bool restoreBookmark)
{
    if (channelId.isEmpty() || !presentationOwner || !existingDestinationActivator)
        return false;
    const auto activate = existingDestinationActivator;
    return activate(channelId, rootId, restoreBookmark);
}

BackendChannel* AppNavigationService::findChannel(const QString& teamName,
                                                   const QString& channelName) const
{
    for (BackendChannel* channel : storage.channels) {
        if (!channel
            || (channel->name != channelName && channel->id != channelName)) {
            continue;
        }
        if (teamName.isEmpty()
            || (channel->team && channel->team->name == teamName)) {
            return channel;
        }
    }
    return nullptr;
}

BackendChannel* AppNavigationService::findPostChannel(const QString& postId) const
{
    if (postId.isEmpty()) {
        return nullptr;
    }

    for (BackendChannel* channel : storage.channels) {
        if (channel && channel->postIdToPost.contains(postId)) {
            return channel;
        }
    }
    return nullptr;
}

bool AppNavigationService::openChannel(const QString& channelId)
{
    const auto generation = beginNavigation();
    auto* channel = storage.getChannelById(channelId);
    if (!channel) {
        emit navigationFailed(tr("Could not load the channel."));
        return false;
    }
    if (storage.channelMembershipUnconfirmed(channelId)) {
        if (!backend) {
            emit navigationFailed(tr("Reconnect to open this channel."));
            return false;
        }
        QPointer<AppNavigationService> guard(this);
        backend->ensureChannelMembership(*channel, [guard, generation, channelId](bool ok) {
            if (!guard || !guard->isNavigationCurrent(generation))
                return;
            if (ok)
                guard->openChannel(channelId);
            else
                emit guard->navigationFailed(guard->tr("Could not load the channel."));
        });
        return true;
    }

    // Ordinary semantic navigation reuses an already represented destination.
    // Explicit openChannelInTab() asks for tab presentation too, but tab
    // destinations themselves are unique and therefore remain idempotent.
    if (activateExistingDestination(channelId)) {
        return true;
    }

    emit channelRequested(channelId, QString(), QString(), QStringList(),
                          false, false, false);
    return true;
}

bool AppNavigationService::openChannelInTab(const QString& channelId)
{
    const auto generation = beginNavigation();
    auto* channel = storage.getChannelById(channelId);
    if (!channel) return false;
    if (storage.channelMembershipUnconfirmed(channelId)) {
        if (!backend) return false;
        QPointer<AppNavigationService> guard(this);
        backend->ensureChannelMembership(*channel, [guard, generation, channelId](bool ok) {
            if (guard && ok && guard->isNavigationCurrent(generation)) guard->openChannelInTab(channelId);
        });
        return true;
    }
    emit tabRequested(channelId, QString(), QString(), QStringList(),
                      false, false);
    return true;
}

void AppNavigationService::openThread(const QString& channelId, const QString& rootId,
                                      bool revealRootInParent)
{
    beginNavigation();
    if (channelId.isEmpty() || rootId.isEmpty()
        || !storage.getChannelById(channelId)) {
        emit navigationFailed(tr("Could not open the thread."));
        return;
    }

    // Thread activation preserves an existing thread viewport. A click in
    // the parent timeline also opts out of revealing the root there.
    // Reuse a tabbed representation first; otherwise
    // MainWindow/NavigationUiController decide whether that means creating a
    // docked thread, revealing an existing docked one, or raising a detached
    // window. New threads still start at the newest edge.
    if (activateExistingDestination(channelId, rootId)) {
        return;
    }

    emit channelRequested(channelId, QString(), rootId, QStringList(),
                          false, true, true, revealRootInParent);
}

bool AppNavigationService::openThreadInTab(const QString& channelId,
                                             const QString& rootId)
{
    beginNavigation();
    if (channelId.isEmpty() || rootId.isEmpty()
        || !storage.getChannelById(channelId)) {
        return false;
    }
    emit tabRequested(channelId, rootId, QString(), QStringList(),
                      false, false);
    return true;
}

MattermostUrlRoute AppNavigationService::classifyUrl(const QUrl& url) const
{
    return MattermostUrlRouter::classify(url, QUrl(storage.serverEndpoint()),
                                         mirrorUrls ? mirrorUrls() : QStringList{});
}

void AppNavigationService::openUrl(const QUrl& url)
{
    openUrlImpl(url, false);
}

void AppNavigationService::openUrlInTab(const QUrl& url)
{
    openUrlImpl(url, true);
}

void AppNavigationService::openUrlImpl(const QUrl& url, bool inTab)
{
    if (!url.isValid()) {
        return;
    }

    if (url.scheme() == QLatin1String("mattermost-hashtag")) {
        const auto term = HashtagLink::term(url);
        if (!term.isEmpty()) {
            beginNavigation();
            emit hashtagSearchRequested(term);
        }
        return;
    }

    const QUrl serverUrl(storage.serverEndpoint());
    MattermostUrlRoute route =
        classifyUrl(url);

    if (route.kind == MattermostUrlRoute::Kind::Channel) {
        if (route.teamName.isEmpty()) {
            // A teamless mention cannot select an arbitrary team by map order.
            for (const auto& entry : storage.teams) {
                if (entry.second.delete_at)
                    continue;
                if (!route.teamName.isEmpty()) {
                    beginNavigation();
                    emit navigationFailed(tr("Channel mention has no team context."));
                    return;
                }
                route.teamName = entry.second.name;
            }
            if (route.teamName.isEmpty()) {
                beginNavigation();
                emit navigationFailed(tr("Channel mention has no team context."));
                return;
            }
        }
        if (BackendChannel* channel = findChannel(route.teamName, route.target)) {
            if (inTab) {
                openChannelInTab(channel->id);
            } else {
                openChannel(channel->id);
            }
            return;
        }

        // A valid Mattermost channel URL must never fall through to the web
        // browser solely because this channel isn't yet in local Storage.
        // Messages and topics both call this service. Resolve the channel ID
        // using the same API/cache as ~channel display-name lookups, then
        // materialize the channel before navigating to it.
        const quint64 generation = beginNavigation();
        if (!backend) {
            emit navigationFailed(tr("Reconnect to open this channel."));
            return;
        }
        QPointer<AppNavigationService> guard(this);
        const QString teamName = route.teamName;
        ChannelReferenceService::instance(*backend).resolveId(
            teamName, route.target,
            [guard, generation, inTab, teamName](const QString& channelId) {
                if (!guard || !guard->backend || !guard->navigationRequests.isCurrent(generation)) {
                    return;
                }
                if (channelId.isEmpty()) {
                    qCWarning(lcNavigationResolve)
                        << "Channel URL could not be resolved in application:"
                        << teamName;
                    emit guard->navigationFailed(guard->tr("Could not resolve the channel."));
                    return;
                }

                auto navigate = [guard, generation, inTab](
                                    BackendChannel& channel) {
                    if (!guard || !guard->navigationRequests.isCurrent(generation)) {
                        return;
                    }
                    if (inTab) {
                        guard->openChannelInTab(channel.id);
                    } else {
                        guard->openChannel(channel.id);
                    }
                };

                if (BackendChannel* channel =
                        guard->storage.getChannelById(channelId)) {
                    if (channel->team && channel->team->name == teamName) {
                        navigate(*channel);
                    } else {
                        emit guard->navigationFailed(guard->tr("Channel belongs to another team."));
                    }
                    return;
                }

                for (auto& entry : guard->storage.teams) {
                    BackendTeam& team = entry.second;
                    if (team.name != teamName) {
                        continue;
                    }
                    guard->backend->retrieveChannel(
                        team, channelId,
                        [navigate, teamName](BackendChannel& loaded) {
                            if (loaded.team && loaded.team->name == teamName) {
                                navigate(loaded);
                            }
                        }, false, [guard, generation] {
                            if (guard && guard->isNavigationCurrent(generation))
                                emit guard->navigationFailed(guard->tr("Could not load the channel."));
                        });
                    return;
                }
                qCWarning(lcNavigationResolve)
                    << "Channel URL team not present in local storage:"
                    << teamName;
                emit guard->navigationFailed(guard->tr("Channel team is unavailable."));
            });
        return;
    } else if (route.kind == MattermostUrlRoute::Kind::DirectMessage) {
        QString username = route.target;
        if (username.startsWith(QLatin1Char('@'))) {
            username.remove(0, 1);
        }
        for (const auto& entry : storage.getAllUsers()) {
            const BackendUser& user = entry.second;
            if (QString::compare(user.username, username, Qt::CaseInsensitive) != 0) {
                continue;
            }
            if (BackendChannel* channel =
                    storage.getDirectChannelByUserId(user.id)) {
                if (inTab) {
                    openChannelInTab(channel->id);
                } else {
                    openChannel(channel->id);
                }
                return;
            }
            break;
        }
    } else if (route.kind == MattermostUrlRoute::Kind::GroupMessage) {
        for (BackendChannel* channel : storage.channels) {
            if (!channel || channel->type != BackendChannel::groupChannel
                || channel->name != route.target) {
                continue;
            }
            if (inTab) {
                openChannelInTab(channel->id);
            } else {
                openChannel(channel->id);
            }
            return;
        }
    } else if (route.kind == MattermostUrlRoute::Kind::Post) {
        if (inTab) {
            openPostInTab(route.target);
        } else {
            openPost(route.target);
        }
        return;
    }

    if (url.scheme() == QLatin1String("mattermost-channel"))
        return;
    const QUrl browserUrl = route.kind == MattermostUrlRoute::Kind::LocalOther
        ? route.resolvedUrl
        : (url.isRelative() ? serverUrl.resolved(url) : url);
    beginNavigation();
    emit externalUrlRequested(browserUrl);
}

void AppNavigationService::openPost(const QString& postId)
{
    openPostImpl(postId, false);
}

void AppNavigationService::openUnreadConversationPost(const QString& postId, bool targetAlreadyFetched)
{
    // A docked thread still needs the first unread root as the initial
    // position of its parent. Resolve that window before showing either pane.
    const auto destination = !automaticallyOpenThreads() ? PostTarget::ReplyThreadOnly
        : (backend && unreadContextRequired ? PostTarget::UnreadAutomatic : PostTarget::Automatic);
    openPostImpl(postId, false, destination, targetAlreadyFetched);
}

bool AppNavigationService::openPostInTab(const QString& postId)
{
    return openPostImpl(postId, true);
}

void AppNavigationService::openThreadRootInChannel(QString channelId, QString rootId, bool inTab)
{
    const auto generation = beginNavigation();
    auto* channel = storage.getChannelById(channelId);
    if (!channel || rootId.isEmpty()) {
        emit navigationFailed(tr("Could not resolve the message."));
        return;
    }
    openPostInChannel(*channel, rootId, generation, inTab, PostTarget::ParentChannel);
}

bool AppNavigationService::openPostImpl(const QString& postId, bool inTab,
                                        PostTarget destination, bool targetAlreadyFetched)
{
    if (destination == PostTarget::MessageLink && automaticallyOpenThreads())
        destination = PostTarget::Automatic;
    const quint64 navigationGeneration = beginNavigation();
    if (postId.isEmpty()) {
        qCWarning(lcNavigationResolve) << "Ignoring navigation to an empty post id";
        return false;
    }

    if (BackendChannel* channel = findPostChannel(postId)) {
        openPostInChannel(*channel, postId, navigationGeneration, inTab, destination, targetAlreadyFetched);
        return true;
    }

    if (!backend) {
        emit navigationFailed(tr("Reconnect to open this message."));
        return false;
    }
    QPointer<AppNavigationService> guard(this);
    auto* resolver = new NavigationPostResolver(
        *backend, repository,
        postId,
        [guard, postId, navigationGeneration, inTab, destination](BackendChannel* channel) {
            if (!guard || !guard->navigationRequests.isCurrent(navigationGeneration)) {
                return;
            }
            if (!channel) {
                qCWarning(lcNavigationResolve)
                    << "Navigation target could not be resolved" << postId;
                emit guard->navigationFailed(guard->tr("Could not resolve the message."));
                return;
            }
            guard->openPostInChannel(
                *channel, postId, navigationGeneration, inTab, destination, true);
        },
        backend.data());
    resolver->start();
    return true;
}

void AppNavigationService::openThreadAtLastViewed(const QString& channelId,
                                                  const QString& rootId,
                                                  uint64_t lastViewedAt,
                                                  const QString& fallbackPostId,
                                                  NavigationCallback callback,
                                                  bool preserveIfOpen)
{
    const quint64 navigationGeneration = beginNavigation();
    BackendChannel* channel = storage.getChannelById(channelId);
    if (!channel || rootId.isEmpty()) {
        if (callback)
            callback(false);
        else
            emit navigationFailed(tr("Could not open the thread."));
        return;
    }

    QPointer<AppNavigationService> guard(this);
    repository.loadThreadFromTime(
        *channel, rootId, 30, lastViewedAt,
        [guard, channelId, rootId, lastViewedAt, fallbackPostId, preserveIfOpen,
         navigationGeneration, callback = std::move(callback)](const PostRepository::Page& page) mutable {
            if (!guard || !guard->navigationRequests.isCurrent(navigationGeneration)) {
                if (callback) {
                    callback(false);
                }
                return;
            }

            BackendChannel* currentChannel = guard->storage.getChannelById(channelId);
            QString targetPostId;
            if (page.success && currentChannel) {
                for (const QString& postId : page.postIds) {
                    BackendPost* post = currentChannel->postIdToPost.value(postId, nullptr);
                    if (post && post->root_id == rootId && post->create_at > lastViewedAt) {
                        targetPostId = postId;
                        break;
                    }
                }
            }

            if (targetPostId.isEmpty() && !fallbackPostId.isEmpty()) {
                targetPostId = fallbackPostId;
            }

            if (!targetPostId.isEmpty()) {
                // Callers choose whether an already-open thread should preserve
                // its viewport (Following) or jump/highlight again (Attention).
                // The same policy applies when the existing representation is
                // a tab rather than the docked thread pane.
                if (preserveIfOpen
                    && guard->activateExistingDestination(channelId, rootId)) {
                    if (callback) {
                        callback(true);
                    }
                    return;
                }

                guard->activateExistingDestination(
                    channelId, rootId, false);
                emit guard->channelRequested(channelId,
                                             targetPostId,
                                             rootId,
                                             QStringList(),
                                             false,
                                             false,
                                             preserveIfOpen);
                if (callback) {
                    callback(true);
                }
                return;
            }

            if (page.success && currentChannel) {
                // Nothing exists after last_viewed_at. This is the normal path
                // for a previously read followed thread, and can also happen if
                // server unread metadata races the thread page. Open the thread
                // without an explicit post target; callers still decide whether
                // an existing viewport is preserved or repositioned.
                if (guard->activateExistingDestination(channelId, rootId)) {
                    if (callback) {
                        callback(true);
                    }
                    return;
                }

                emit guard->channelRequested(channelId,
                                             QString(),
                                             rootId,
                                             QStringList(),
                                             false,
                                             true,
                                             preserveIfOpen);
                if (callback) {
                    callback(true);
                }
                return;
            }

            if (callback)
                callback(false);
            else
                emit guard->navigationFailed(guard->tr("Could not open the thread."));
        });
}

void AppNavigationService::presentPost(
    const QString& channelId,
    const QString& postId,
    const QString& rootId,
    const QStringList& contextPostIds,
    bool reachedOldest,
    bool reachedNewest,
    bool inTab,
    bool unreadTarget)
{
    if (inTab) {
        // Keep explicit target semantics separate from passive tab bookmarks.
        // The tab controller activates/creates the destination first and then
        // runs MainWindow::openChannelPostForBackend() with this complete resolved context.
        emit tabRequested(channelId, rootId, postId, contextPostIds,
                          reachedOldest, reachedNewest);
        return;
    }

    // Reusing an existing tab is only a presentation decision. Suppress its
    // passive bookmark restore because this explicit target is authoritative,
    // then continue through the normal prepare/lock/highlight pipeline.
    activateExistingDestination(channelId, rootId, false);

    emit channelRequested(channelId,
                          postId,
                          rootId,
                          contextPostIds,
                          reachedOldest,
                          reachedNewest,
                          false, true, unreadTarget);
}

void AppNavigationService::openPostInChannel(BackendChannel& channel,
                                             const QString& postId,
                                             quint64 navigationGeneration,
                                             bool inTab,
                                             PostTarget destination, bool targetAlreadyFetched)
{
    if (!navigationRequests.isCurrent(navigationGeneration)) {
        return;
    }
    if (storage.channelMembershipUnconfirmed(channel.id)) {
        if (!backend) {
            emit navigationFailed(tr("Reconnect to open this message."));
            return;
        }
        const QString channelId = channel.id;
        QPointer<AppNavigationService> guard(this);
        backend->ensureChannelMembership(channel,
            [guard, navigationGeneration, channelId, postId, inTab, destination](bool ok) {
            if (!guard || !guard->isNavigationCurrent(navigationGeneration))
                return;
            auto* current = ok ? guard->storage.getChannelById(channelId) : nullptr;
            if (current)
                guard->openPostInChannel(*current, postId, navigationGeneration, inTab, destination);
            else
                emit guard->navigationFailed(guard->tr("Could not load the channel."));
        });
        return;
    }
    const bool mixed = inlineThreadsEnabled && inlineThreadsEnabled(channel.id);
    const bool latest = latestResponseEnabled && latestResponseEnabled(channel.id);
    const bool inlineTarget = mixed && (destination == PostTarget::Automatic
                                        || destination == PostTarget::MessageLink);
    if (BackendPost* cached = channel.postIdToPost.value(postId, nullptr)) {
        if (unreadContextRequired && cached->root_id.isEmpty()
            && (destination == PostTarget::UnreadAutomatic || destination == PostTarget::ReplyThreadOnly)) {
            const QString rootId = destination == PostTarget::UnreadAutomatic && cached->reply_count > 0
                ? postId : QString();
            if (!unreadContextRequired(channel, postId, rootId)) {
                // The retained page owns the exact row, or only an independent
                // thread is needed. Leave any missing neighbours to the viewport.
                presentPost(channel.id, postId, rootId, {postId}, false, false, inTab, true);
                return;
            }
        }
        if (inlineTarget) targetAlreadyFetched = true;
        if (!mixed && destination == PostTarget::Automatic
            && cached->root_id.isEmpty() && cached->reply_count > 0) {
            presentPost(channel.id, postId, postId, {}, false, false, inTab);
            return;
        }
        if (!inlineTarget && !cached->root_id.isEmpty()) {
            const QString channelId = channel.id;
            const QString rootId = cached->root_id;
            const auto presentReply = [this, channelId, postId, rootId,
                                       navigationGeneration, inTab] {
                if (!navigationRequests.isCurrent(navigationGeneration)) {
                    return;
                }
                presentPost(channelId, postId, rootId, QStringList(),
                            false, false, inTab);
            };

            // ThreadPostSource derives its logical length and time anchors from
            // the root's reply_count/last_reply_at metadata. A direct permalink
            // can make the reply resident before its root is present, in which
            // case creating the thread immediately yields a zero-row source.
            if (channel.postIdToPost.contains(rootId)) {
                presentReply();
                return;
            }

            QPointer<AppNavigationService> guard(this);
            repository.loadPost(
                rootId,
                [guard, channelId, postId, rootId, navigationGeneration, inTab](
                    const PostRepository::PostResult& result) {
                    if (!guard
                        || !guard->navigationRequests.isCurrent(navigationGeneration)) {
                        return;
                    }

                    BackendChannel* currentChannel = result.success && result.channelId == channelId
                        ? guard->storage.getChannelById(channelId) : nullptr;
                    BackendPost* root = currentChannel
                        ? currentChannel->postIdToPost.value(rootId, nullptr) : nullptr;
                    BackendPost* target = currentChannel
                        ? currentChannel->postIdToPost.value(postId, nullptr) : nullptr;
                    if (!root || !target || target->root_id != rootId) {
                        emit guard->navigationFailed(guard->tr("Could not open the thread."));
                        return;
                    }

                    guard->presentPost(channelId, postId, rootId, QStringList(),
                                       false, false, inTab);
                });
            return;
        }
    }

    if (!backend) {
        // A cached body can be opened without claiming authoritative context
        // or forcing a network operation while the account is disconnected.
        if (const auto* cached = channel.postIdToPost.value(postId, nullptr))
            presentPost(channel.id, postId, inlineTarget ? QString() : cached->root_id, QStringList(), false, false, inTab);
        else
            emit navigationFailed(tr("Reconnect to open this message."));
        return;
    }

    QPointer<AppNavigationService> guard(this);
    const QString channelId = channel.id;
    repository.loadChannelAround(
        channel, postId,
        [guard, channelId, postId, navigationGeneration, inTab, destination, mixed, latest, inlineTarget](
            const PostRepository::Context& context) {
            if (!guard || !guard->navigationRequests.isCurrent(navigationGeneration))
                return;
            if (!context.success) {
                emit guard->navigationFailed(guard->tr("Could not resolve the message."));
                return;
            }

            if (latest != (guard->latestResponseEnabled && guard->latestResponseEnabled(channelId))
                || mixed != (guard->inlineThreadsEnabled && guard->inlineThreadsEnabled(channelId)))
                return;
            if (destination == PostTarget::ParentChannel || inlineTarget) {
                guard->presentPost(channelId, postId, {}, context.postIds,
                                   context.reachedOldest, context.reachedNewest, inTab);
                return;
            }
            QString rootId;
            if (BackendChannel* currentChannel =
                    guard->storage.getChannelById(channelId)) {
                if (BackendPost* target =
                        currentChannel->postIdToPost.value(postId, nullptr)) {
                    rootId = (destination == PostTarget::Automatic
                              || destination == PostTarget::UnreadAutomatic)
                            && target->root_id.isEmpty() && target->reply_count > 0
                        ? target->id : target->root_id;
                }
            }

            const bool channelTarget = rootId.isEmpty()
                || (destination == PostTarget::UnreadAutomatic && rootId == postId);
            guard->presentPost(channelId, postId, rootId,
                               channelTarget ? context.postIds : QStringList(),
                               channelTarget && context.reachedOldest,
                               channelTarget && context.reachedNewest,
                               inTab, destination == PostTarget::UnreadAutomatic
                                   || destination == PostTarget::ReplyThreadOnly);
        },
        true, contextFetchPerSide, targetAlreadyFetched, channelHistoryMode(mixed || latest));
}

} // namespace Mattermost
