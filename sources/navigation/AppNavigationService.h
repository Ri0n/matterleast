#pragma once

#include <cstdint>
#include <functional>

#include <QObject>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>

#include "NavigationRequestGate.h"

namespace Mattermost {

struct MattermostUrlRoute;
class Backend;
class BackendChannel;
class Storage;
class PostRepository;

/** Semantic application navigation. Post retrieval belongs to PostRepository. */
class AppNavigationService final : public QObject
{
    Q_OBJECT
public:
    using NavigationCallback = std::function<void(bool)>;

    AppNavigationService(Storage& storage, PostRepository& repository, QObject* parent = nullptr);
    void setBackend(Backend* session);
    std::function<bool(const QString&)> inlineThreadsEnabled;
    std::function<bool(const QString&)> latestResponseEnabled;
    void detachBackend(Backend& session);
    using ExistingDestinationActivator =
        std::function<bool(const QString&, const QString&, bool)>;
    using UnreadContextRequired =
        std::function<bool(const BackendChannel&, const QString&, const QString&)>;
    // One optional frontend binding per account; the owner is weakly held.
    bool bindPresentation(QObject& owner, ExistingDestinationActivator activate,
                          UnreadContextRequired needsContext = {});
    void unbindPresentation(QObject& owner);
    void cancelPendingNavigation() { navigationRequests.begin(); }
    quint64 beginNavigation();
    bool isNavigationCurrent(quint64 generation) const { return navigationRequests.isCurrent(generation); }

    std::function<QStringList()> mirrorUrls;
    MattermostUrlRoute classifyUrl(const QUrl& url) const;
    void openUrl(const QUrl& url);
    void openUrlInTab(const QUrl& url);
    bool openChannel(const QString& channelId);
    bool openChannelInTab(const QString& channelId);
    // Zero preserves the default desktop context policy.
    void setContextFetchPerSide(int count) { contextFetchPerSide = count; }
    void openPost(const QString& postId);
    // Resume a channel row, respecting the optional root-to-thread promotion.
    // An actual reply still requires its thread regardless of the preference.
    void openUnreadConversationPost(const QString& postId, bool targetAlreadyFetched = false);
    bool openPostInTab(const QString& postId);
    void openThreadRootInChannel(QString channelId, QString rootId, bool inTab);
    void openThread(const QString& channelId, const QString& rootId,
                    bool revealRootInParent = true);
    bool openThreadInTab(const QString& channelId, const QString& rootId);
    void openThreadAtLastViewed(const QString& channelId,
                                const QString& rootId,
                                uint64_t lastViewedAt,
                                const QString& fallbackPostId = QString(),
                                NavigationCallback callback = {},
                                bool preserveIfOpen = true);

signals:
    /** Emitted synchronously whenever a newer semantic navigation supersedes pending work. */
    void navigationStarted();
    // Select a resolved conversation exactly as a sidebar row would.
    void conversationSelectionRequested(const QString& channelId);
    void requestScheduledEdit(const QJsonObject& post);
    void externalUrlRequested(const QUrl& url);
    void hashtagSearchRequested(const QString& term);
    void navigationFailed(const QString& reason);

    void channelRequested(const QString& channelId,
                          const QString& postId,
                          const QString& rootId,
                          const QStringList& contextPostIds,
                          bool reachedOldest,
                          bool reachedNewest,
                          bool preserveIfOpen,
                          bool revealRootInParent = true,
                          bool unreadTarget = false);
    void tabRequested(const QString& channelId,
                      const QString& rootId,
                      const QString& postId,
                      const QStringList& contextPostIds,
                      bool reachedOldest,
                      bool reachedNewest);

private:
    void openUrlImpl(const QUrl& url, bool inTab);
    enum class PostTarget { Automatic, MessageLink, UnreadAutomatic, ParentChannel, ReplyThreadOnly };
    bool openPostImpl(const QString& postId, bool inTab,
                      PostTarget destination = PostTarget::MessageLink,
                      bool targetAlreadyFetched = false);
    bool activateExistingDestination(const QString& channelId,
                                     const QString& rootId = QString(),
                                     bool restoreBookmark = true);
    BackendChannel* findChannel(const QString& teamName,
                                const QString& channelName) const;
    BackendChannel* findPostChannel(const QString& postId) const;
    void openPostInChannel(BackendChannel& channel, const QString& postId,
                           quint64 navigationGeneration, bool inTab,
                           PostTarget destination,
                           bool targetAlreadyFetched = false);
    void presentPost(const QString& channelId,
                     const QString& postId,
                     const QString& rootId,
                     const QStringList& contextPostIds,
                     bool reachedOldest,
                     bool reachedNewest,
                     bool inTab,
                     bool unreadTarget = false);

    Storage& storage;
    PostRepository& repository;
    QPointer<Backend> backend;
    QMetaObject::Connection sessionEndingConnection;
    QPointer<QObject> presentationOwner;
    ExistingDestinationActivator existingDestinationActivator;
    UnreadContextRequired unreadContextRequired;
    QMetaObject::Connection presentationDestroyed;
    NavigationRequestGate navigationRequests;
    int contextFetchPerSide = 0;
};

} // namespace Mattermost
