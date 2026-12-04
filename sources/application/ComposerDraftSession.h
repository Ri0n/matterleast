// SPDX-License-Identifier: MIT
#pragma once

#include <QPointer>
#include "backend/DraftService.h"

namespace Mattermost {

// One composer view's draft identity, not a second draft cache. DraftService
// remains the authoritative account-owned storage, including across reconnects.
class ComposerDraftSession final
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
    bool matches(const DraftEntry& entry) const;
    // A quote without content stays transient. A cleared recovered entry can
    // be recreated using the same identity, never overwriting the ordinary draft.
    bool update(const DraftEntry& entry);
    void flush();
    void discard();
private:
    QPointer<DraftService> _drafts;
    QString _channel, _root, _recovery, _emptyQuote;
    bool _updating = false;
};

} // namespace Mattermost
