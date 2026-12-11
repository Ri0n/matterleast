#pragma once

#include <functional>

#include <QJsonObject>
#include <QJsonArray>
#include <QNetworkReply>
#include <QList>
#include <QObject>
#include <QString>
#include <QSet>
#include <QHash>

#include "HTTPConnector.h"

namespace Mattermost {

class Backend;
class BackendChannel;
class BackendPost;
struct DraftEntry;
struct PendingAttachment;
struct BackendNewPollData;

/**
 * HTTP owner for composer post mutations.
 *
 * A successful REST response is the authoritative acknowledgement. WebSocket
 * events remain a realtime synchronization path and may arrive before or after
 * the corresponding HTTP response.
 */
class PostCreateService final : public QObject
{
public:
    struct CreatePostResult {
        BackendPost* post = nullptr;
        QNetworkReply::NetworkError networkError = QNetworkReply::NoError;
        int httpStatus = 0;
        QString errorText;
        bool localRejection = false; // no HTTP request was issued

        bool success() const { return post != nullptr; }
        bool retryable() const
        {
            if (success()) {
                return false;
            }
            if (httpStatus == 408 || httpStatus == 425 || httpStatus == 429
                || httpStatus >= 500) {
                return true;
            }
            return httpStatus == 0 && networkError != QNetworkReply::NoError;
        }
    };

    using PostCallback = std::function<void(BackendPost*)>;
    using CreatePostCallback = std::function<void(CreatePostResult)>;
    using ResultCallback = std::function<void(bool)>;
    using MutationCallback = std::function<void(bool, const QString&)>;
    void remindPost(const QString& postId, qint64 targetSeconds, MutationCallback callback);
    bool scheduledPostsAvailable() const { return scheduledAvailable_; }
    bool isSchedulingDraft(const QString& key) const { return activeSchedules_.contains(key); }
    void applyScheduledConfig(const QJsonObject& config);
    void schedulePost(BackendChannel& channel, const DraftEntry& draft,
                      const QList<PendingAttachment>& attachments, qint64 targetMillis,
                      const QJsonObject& metadata, MutationCallback callback);
    using ScheduledListCallback = std::function<void(const QJsonArray&, const QString&)>;
    void retrieveScheduledPosts(ScheduledListCallback callback);
    int scheduledCount(const QString& channelId, const QString& rootId = {}) const;
    void ensureScheduledSummary();
    void updateScheduledPost(QJsonObject post, const QString& message, qint64 targetMillis, MutationCallback callback);
    void deleteScheduledPost(const QString& id, MutationCallback callback);
    // success means the ordinary post was confirmed; error may warn that the schedule remains.
    void sendScheduledPostNow(const QJsonObject& post, const QString& message, MutationCallback callback);

    static PostCreateService& instance(Backend& backend);

    void createPost(BackendChannel& channel,
                    const QString& message,
                    const QList<QString>& attachments,
                    const QString& rootId = QString(),
                    const QJsonObject& props = QJsonObject(),
                    const QString& pendingPostId = QString(),
                    PostCallback callback = {});

    void createPostDetailed(BackendChannel& channel,
                            const QString& message,
                            const QList<QString>& attachments,
                            const QString& rootId,
                            const QJsonObject& props,
                            const QString& pendingPostId,
                            CreatePostCallback callback,
                            const QJsonObject& metadata = {});

    void editPost(const QString& postId,
                  const QString& message,
                  const QList<QString>& attachments,
                  PostCallback callback = {});

    // Freeze the edit body and original attachment IDs before asynchronous
    // uploads or retries. New editor attachments are appended after resolving
    // their local inline references; text-only edits keep the original IDs.
    struct EditRequest {
        QString postId;
        QString wireMessage;
        QList<QString> fileIds;
        bool appendFiles(const QList<QString>& added, QString& error);
    };
    static EditRequest captureEdit(const BackendPost& post, const QString& editorText);
    void editPost(const EditRequest& request, PostCallback callback = {});

    // Editor text excludes the interoperability fallback; preserve the
    // existing quoted prefix when saving an edit.
    void editPost(const BackendPost& post, const QString& message,
                  const QList<QString>& attachments, PostCallback callback = {});

    struct ForwardSource {
        QString channelId;
        QString postId;
        QString teamSlug;
        QString teamId;
        QString executionTeamId;
        QString message;
        QString authorId;
        bool hasAttachments = false;
        int channelType = 0;
    };
    using ForwardCallback = std::function<void(const QString& destinationId, const QString& error)>;

    // Capture immutable source and command context when opening a frontend.
    ForwardSource forwardSource(const BackendPost& post, const QString& teamContextId);
    // A nonempty newDirectUserId requests an existing/new DM instead of
    // targetChannelId. Privacy and source/target validity are checked here,
    // not only by the destination picker. Completion means REST acknowledged.
    void forwardPost(const ForwardSource& source, const QString& targetChannelId,
                     const QString& newDirectUserId, const QString& comment,
                     bool usePermalink, ForwardCallback callback);

    static BackendNewPollData parsePollCommand(const QString& command,
                                              const QString& rootId,
                                              const QString& teamId);
    // Completion is the correlated realtime bot post, or failure/timeout.
    void submitPoll(BackendChannel& channel,
                    const BackendNewPollData& pollData,
                    ResultCallback callback = {});

private:
    friend class Backend;
    explicit PostCreateService(Backend& backend);

    void deliverForward(const ForwardSource& source, const QString& targetChannelId,
                        const QString& newDirectUserId, const QString& comment,
                        bool usePermalink, const QString& permalink, ForwardCallback callback);
    void sendForward(const ForwardSource& source, const QString& targetChannelId,
                     const QString& comment, bool usePermalink, const QString& permalink,
                     ForwardCallback callback);

    BackendPost* ingestCreatedPost(const QJsonObject& postObject);
    BackendPost* ingestEditedPost(const QJsonObject& postObject);

    Backend& backend;
    HTTPConnector& httpConnector;
    QSet<QString> activePolls_;
    bool scheduledAvailable_ = false;
    QSet<QString> activeSchedules_;
    QSet<QString> scheduledImmediateAttempts_;
    quint64 scheduledAvailabilityGeneration_ = 0;
    QHash<QString, int> scheduledCounts_;
    quint64 scheduledSummaryGeneration_ = 0;
    bool scheduledSummaryWanted_ = false;
    bool scheduledSummaryLoaded_ = false;
    bool scheduledSummaryFetching_ = false;
};

} // namespace Mattermost
