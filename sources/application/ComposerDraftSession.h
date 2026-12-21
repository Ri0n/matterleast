// SPDX-License-Identifier: MIT
#pragma once

#include <QPointer>
#include "backend/DraftService.h"
#include "backend/AttachmentUploadService.h"

namespace Mattermost {
class PendingPostService;
class PostCreateService;

// One composer view's draft identity, not a second draft cache. DraftService
// remains the authoritative account-owned storage, including across reconnects.
class ComposerDraftSession final : public QObject
{
public:
    void bind(DraftService& drafts, const QString& channel, const QString& root);
    void setConversation(const QString& channel, const QString& root);
    void clear();
    bool active() const { return _drafts && !_channel.isEmpty(); }
    bool updating() const { return _updating; }
    bool recovered() const { return !_recovery.isEmpty(); }
    bool selectDraft(const QString& key, bool recoveredOnly = false);
    void selectOrdinary();
    DraftEntry snapshot() const;
    QString key() const;
    bool matches(const DraftEntry& entry) const;
    // A quote without content stays transient. A cleared recovered entry can
    // be recreated using the same identity, never overwriting the ordinary draft.
    bool update(const DraftEntry& entry);
    void flush();
    void discard();

    static QString deliveryError(BackendChannel& channel, const QString& message,
                                 const QString& replyTo, int maxSize);
    struct Submission {
        QString pendingId;
        QString error;
        bool accepted() const { return !pendingId.isEmpty(); }
    };
    // Hand the immutable editor payload to the account outbox. Only an
    // accepted durable enqueue may consume the selected draft.
    // Schedule on the server, consuming only the exact persisted draft on success.
    bool schedule(PostCreateService& service, BackendChannel& channel, DraftEntry entry,
                  QList<PendingAttachment> attachments, qint64 targetMillis,
                  QJsonObject metadata, std::function<void(bool, const QString&)> callback);
    Submission submit(PendingPostService& outbox, BackendChannel& channel,
                      DraftEntry entry, const QList<PendingAttachment>& attachments,
                      const QString& pendingId, const QJsonObject& metadata = {});
private:
    auto beginUpdate();
    QPointer<DraftService> _drafts;
    QString _channel, _root, _recovery, _emptyQuote;
    bool _updating = false;
};

} // namespace Mattermost
