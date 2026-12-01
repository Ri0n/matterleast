#pragma once

#include <QString>
#include <utility>

namespace Mattermost {

/**
 * Prevents a freshly manual-unread post from being immediately consumed merely
 * because its lower edge was already visible when the command was issued.
 */
class ManualUnreadVisibilityGate
{
public:
    enum class Phase {
        Idle,
        WaitForExit,
        WaitForEntry,
    };

    struct Position {
        QString postId;
        quint64 createAt = 0;
        bool isAfter(const Position& other) const
        {
            return createAt != other.createAt ? createAt > other.createAt : postId > other.postId;
        }
    };

    struct Observation {
        bool blocked = false;
        QString highWaterPostId;
    };

    void markUnread(QString postId, bool lowerEdgeVisible)
    {
        clear();
        postId_ = std::move(postId);
        phase_ = postId_.isEmpty()
            ? Phase::Idle
            : (lowerEdgeVisible ? Phase::WaitForExit : Phase::WaitForEntry);
    }

    /** Returns true while the current read-progress pass must be blocked. */
    bool update(bool lowerEdgeVisible)
    {
        return observe(lowerEdgeVisible, {}, {}).blocked;
    }

    // Only real lower-edge observations made after a visible marker exits
    // can advance the high-water while the marker is blocked. Return its ID
    // on release so the source can resolve the current row by identity.
    Observation observe(bool lowerEdgeVisible, const Position& marker,
                        const Position& candidate)
    {
        if (phase_ == Phase::Idle)
            return {};
        if (phase_ == Phase::WaitForEntry && lowerEdgeVisible) {
            Observation result{false, highWater_.postId};
            clear();
            return result;
        }
        if (phase_ == Phase::WaitForExit && !lowerEdgeVisible) {
            phase_ = Phase::WaitForEntry;
            exited_ = true;
        }
        if (exited_ && !marker.postId.isEmpty() && !candidate.postId.isEmpty()
            && candidate.isAfter(marker)
            && (highWater_.postId.isEmpty() || candidate.isAfter(highWater_))) {
            highWater_ = candidate;
        }
        return {true, highWater_.postId};
    }

    void clear()
    {
        postId_.clear();
        phase_ = Phase::Idle;
        highWater_ = {};
        exited_ = false;
    }

    bool active() const { return phase_ != Phase::Idle; }
    const QString& postId() const { return postId_; }
    Phase phase() const { return phase_; }

private:
    QString postId_;
    Phase phase_ = Phase::Idle;
    Position highWater_;
    bool exited_ = false;
};

} // namespace Mattermost
