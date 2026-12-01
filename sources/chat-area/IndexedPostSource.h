#pragma once

#include <QElapsedTimer>
#include <QTimer>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVector>

#include "AbstractPostSource.h"
#include "backend/TypingActivityState.h"

namespace Mattermost {

class BackendChannel;

/**
 * Shared logical-index bookkeeping for post sources.
 *
 * This class deliberately knows nothing about Mattermost transport pagination,
 * channel counters, thread roots/cursors, viewport geometry or widget lifetime.
 * Concrete sources decide where a server result belongs; this base only applies
 * identity mappings and publishes the corresponding source-level signals.
 */
class IndexedPostSource : public AbstractPostSource
{
    Q_OBJECT
public:
    explicit IndexedPostSource(BackendChannel& channel, QObject* parent = nullptr);

    int itemCount() const override { return static_cast<int>(postIds.size()); }
    bool isAvailable(int index) const override;
    BackendPost* postAt(int index) const override;
    QString postIdAt(int index) const override;
    int indexOfPost(const QString& postId) const override;
    void setTypingRequested(bool requested) override;
    void clearTyping() override;
    QStringList typingUsers() const override;

protected:
    void bindTypingContext(const QString& rootId);

    struct ExactWindowMutation {
        int first = -1;
        int last = -1;
        bool mappingChanged = false;
        QSet<int> concreteChanged;

        bool isValid() const { return first >= 0 && last >= first; }
    };

    /**
     * Apply identities to an exact logical window and relocate duplicate
     * occurrences of those identities from other slots. No signals are emitted.
     */
    ExactWindowMutation assignExactWindow(int first, const QStringList& ids);

    /** Publish the signal set implied by assignExactWindow(). */
    void publishExactWindow(const ExactWindowMutation& mutation);

    /** Resize only the newest/tail side of the logical sequence. */
    bool resizeLogicalTail(int count);

    /** Insert unavailable logical slots without inventing post identity. */
    void insertEmptyLogicalSlots(int first, int count);

    /** Remove logical slots and shift later identities left. */
    void eraseLogicalSlots(int first, int count);

    void rebuildIndex();

    /**
     * BackendChannel is Storage-owned and can disappear on a realtime leave
     * while a presentation source is still unwinding a viewport transition.
     * Keep the legacy reference for derived sources, but gate view-facing
     * lookups through this QObject-aware lifetime token.
     */
    QPointer<BackendChannel> channelGuard;
    BackendChannel& channel;
    QVector<QString> postIds;
    QHash<QString, int> postIndexes;

private:
    void scheduleTypingExpiration();
    TypingActivityState typingActivity_;
    QElapsedTimer typingClock_;
    QTimer typingTimer_;
    QString typingRootId_;
    bool typingRequested_ = false;
};

} // namespace Mattermost
