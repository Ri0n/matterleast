#pragma once

#include <functional>
#include <QObject>
#include <QHash>
#include <QVector>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

namespace Mattermost {

class BackendPost;

/**
 * Logical post sequence consumed by ChatLogWidget.
 *
 * A source owns post identity/range retrieval only. It never manipulates the
 * view, scrollbar, widget geometry or materialization.
 */
class AbstractPostSource : public QObject
{
    Q_OBJECT
public:
    enum class RequestReason {
        Initial,
        Scroll,
        Seek,
        EnsureVisible,
    };
    Q_ENUM(RequestReason)

    explicit AbstractPostSource(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    ~AbstractPostSource() override = default;

    // The authoritative source decides how to place a pinned post and its context.
    virtual bool adoptNavigationContext(const QString&, const QStringList&, bool, bool) { return false; }

    // Only the authoritative channel/thread source implements recovery.
    virtual void resyncAfterReconnect() {}
    // Keep recovery demand and dirty state with the logical source, not a view.
    void setRecoveryDemand(bool requested);
    bool recoveryRequested() const { return recoveryDemand_; }
    void requestRecovery();

    // Only channel/thread sources own transient conversation activity.
    virtual void setTypingRequested(bool) {}
    virtual void clearTyping() {}
    virtual QStringList typingUsers() const { return {}; }

    virtual int itemCount() const = 0;
    // Sorted snapshot for initial attachment across unloaded gaps.
    virtual QVector<int> availableIndices() const
    {
        QVector<int> result;
        for (int i = 0, count = itemCount(); i < count; ++i)
            if (isAvailable(i)) result.append(i);
        return result;
    }
    virtual bool isAvailable(int index) const = 0;
    virtual BackendPost* postAt(int index) const = 0;

    /**
     * Stable semantic identity for a logical row, even when its body is not
     * currently resident. Empty means the slot has not been resolved yet.
     */
    virtual QString postIdAt(int index) const = 0;

    virtual int indexOfPost(const QString& postId) const = 0;

    /**
     * Presentation decorators override this to expose the source they wrap.
     * Authoritative server sources leave it null.
     *
     * Semantic operations that must reach transport/topology ownership (for
     * example permalink context adoption) must traverse this chain instead of
     * guessing concrete decorator types.
     */
    virtual AbstractPostSource* wrappedSource() const { return nullptr; }

    /**
     * Return the innermost source in the decorator chain. The method is cycle
     * safe so a malformed decorator cannot hang navigation.
     */
    AbstractPostSource* authoritativeSource()
    {
        AbstractPostSource* current = this;
        QSet<AbstractPostSource*> visited;
        while (current && !visited.contains(current)) {
            visited.insert(current);
            AbstractPostSource* wrapped = current->wrappedSource();
            if (!wrapped || visited.contains(wrapped)) {
                break;
            }
            current = wrapped;
        }
        return current;
    }

    const AbstractPostSource* authoritativeSource() const
    {
        return const_cast<AbstractPostSource*>(this)->authoritativeSource();
    }

    /**
     * Return a logical index for an already cached semantic target. Sources may
     * temporarily place a target into an estimated empty slot when the server
     * has not yet supplied an authoritative page boundary. Later page loads are
     * allowed to replace that estimate by identity. An estimated identity should
     * remain unavailable until the source is willing to let the view materialize
     * a concrete widget at that logical position.
     */
    virtual int ensurePostIndex(const QString& postId)
    {
        return indexOfPost(postId);
    }

    /**
     * Whether this view-facing row belongs to authoritative server history.
     * Presentation augmentations override this for local-only rows.
     */
    virtual bool isAuthoritativeRow(int index) const
    {
        return index >= 0 && index < itemCount();
    }

    /** Number of authoritative rows in the view-facing sequence. */
    virtual int authoritativeItemCount() const { return itemCount(); }

    // Stay within the loaded server run when a projection hides the target.
    QString visibleNeighbourOfHiddenPost(const QString& postId) const;

    // Shared semantic queries for frontends. No requests, view state or pixels.
    quint64 unreadCountAfter(quint64 serverCount, const QString& observedPostId,
                             const QHash<QString, quint64>& readRoots = {},
                             quint64 channelViewedAt = 0) const;
    int firstUnreadIndex(quint64 unreadCount, const QString& observedPostId,
                         const QString& firstUnreadPostId,
                         const QHash<QString, quint64>& readRoots = {}) const;
    BackendPost* newestAuthoritativePost(const QVector<int>& indices,
        const std::function<bool(int)>& eligible, int& index) const;
    const BackendPost* previousAvailablePost(int index) const;
    static bool isPostChronologicallyAfter(const BackendPost& lhs, const BackendPost& rhs);
    // A source may already have a body when a range request is completed.
    // Iterate contiguous available runs, optionally excluding rows the view
    // already knows. No new request or secondary availability store.
    QPair<int, int> nextAvailableRun(int first, int last,
        const std::function<bool(int)>& eligible = {}) const;

    /**
     * Whether the semantic post already has a server-confirmed logical
     * position. Decorators delegate this to the wrapped source.
     */
    virtual bool isPostPositionAuthoritative(const QString& postId) const
    {
        return indexOfPost(postId) >= 0;
    }

    virtual void requestRange(int first,
                              int last,
                              RequestReason reason,
                              quint64 generation) = 0;

    /**
     * Compatibility path for a sequence whose oldest boundary is not yet known.
     * Exact-count sources leave this disabled and use requestRange() normally.
     */
    virtual void requestEarlier(int /*rows*/) { requestBeforeFirst(RequestReason::Scroll, 0); }
    virtual bool canRequestBeforeFirst() const { return false; }
    virtual void requestBeforeFirst(RequestReason reason, quint64 generation)
    {
        Q_UNUSED(reason)
        Q_UNUSED(generation)
    }

protected:
    /**
     * Explicitly publish a genuine semantic identity-to-index remap.
     * Do not use this for body/reaction/deletion/presentation updates.
     */
    void mappingChanged(int first, int last) { emit layoutChanged(first, last); }

signals:
    void recoveryDemandChanged(bool active);
    void itemCountChanged(int count);
    void typingChanged();

    /** Existing logical items shifted right because real items were prepended. */
    void itemsInserted(int first, int count);

    /** Existing logical items were removed and later identities shifted left. */
    void itemsRemoved(int first, int count);

    void rangeAvailable(int first, int last);

    /** Initial approximate seek resolved to a concrete row in this generation. */
    void seekTargetResolved(int index, quint64 generation);

    /** Body residency changed and therefore may change effective row availability. */
    void bodyAvailabilityChanged(int first, int last, bool available);

    /**
     * Identity-to-index mapping changed in this logical span. Existing widgets
     * representing surviving identities must be moved, never recreated. A
     * projection may also change itemCount() as part of this atomic remap;
     * consumers must reconcile the new count together with identities, rather
     * than resizing/removing rows before retaining their widgets.
     */
    void layoutChanged(int first, int last);

    /** Every requestRange() call must eventually emit this exact requested range. */
    void rangeRequestFinished(int first, int last);

    // Compatibility pagination has no logical range until the prepend is
    // resolved. Notify independently of ordinary range completions.
    void beforeFirstRequestFinished();

protected:
    // A queued or deferred recovery must not be overtaken by a live cursor.
    bool recoveryPending() const { return recoveryPending_; }

private:
    void scheduleRecovery();
    bool recoveryDemand_ = true;
    bool recoveryPending_ = false;
    bool recoveryScheduled_ = false;
};

} // namespace Mattermost
