// Shared conversation orchestration, extracted from ChatArea/ChatLogWidget.
#pragma once

#include <functional>
#include <QString>
#include <QtGlobal>

class QObject;

namespace Mattermost {
class Account;
class Backend;
class BackendChannel;
class BackendPost;
class AbstractPostSource;
class OutboxPostSource;
class PostRepository;
class PendingPostService;
class FollowingModel;
class ConversationsManager;

namespace ConversationTimeline {

struct Attachment {
    OutboxPostSource* source = nullptr;
    bool restored = false;
};

Attachment attach(Account& account, BackendChannel& channel,
                  const QString& rootId, QObject& owner);
OutboxPostSource* create(PostRepository& repository, PendingPostService& outbox,
                         BackendChannel& channel, const QString& rootId, QObject& owner);
void retain(Account& account, BackendChannel& channel, AbstractPostSource& source,
            QObject& owner, const QString& rootId);
void recover(AbstractPostSource& source);

// Caller has established lower-edge visibility, excluded local rows and
// applied its view-local manual-unread gate.
void observeReadThrough(FollowingModel& following, ConversationsManager& conversations,
                        BackendChannel& channel, const QString& rootId,
                        const BackendPost& post, bool sourceTailRead,
                        bool positionAuthoritative);

// False means no request issued and no completion callback.
bool checkpoint(Backend& backend, BackendChannel& channel, const QString& rootId,
                AbstractPostSource& source, int index, quint64 timestamp,
                const std::function<void(bool)>& completed);
void markUnread(Backend& backend, BackendChannel& channel, const QString& rootId,
                const QString& postId, const QString& teamContextId,
                const std::function<void(bool)>& completed);
}
} // namespace Mattermost
