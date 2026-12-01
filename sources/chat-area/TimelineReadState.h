/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 * Licensed under the GNU Lesser General Public License, version 3 or later.
 */
#pragma once

#include <optional>
#include "ManualUnreadVisibilityGate.h"

namespace Mattermost {

// One per timeline viewport, not per account or source. The model owns server
// acknowledgement; this value owns only observations and checkpoint admission.
// No timers, transport, QObject or geometry.
class TimelineReadState
{
public:
    using Position = ManualUnreadVisibilityGate::Position;
    struct Checkpoint {
        quint64 token = 0;
        Position position;
    };
    enum class Completion { Ignored, Settled, Retry };

    void reset()
    {
        invalidateCheckpoint();
        gate_.clear();
        observed_ = {};
        sentAt_ = 0;
        manualTail_ = false;
        headConsumed_ = false;
        ++markerRevision_;
    }

    quint64 markerRevision() const { return markerRevision_; }

    void markUnread(const QString& id, bool lowerEdgeVisible)
    {
        reset();
        manualTail_ = true;
        gate_.markUnread(id, lowerEdgeVisible);
    }

    void releaseMarker()
    {
        gate_.clear();
        manualTail_ = false;
    }

    ManualUnreadVisibilityGate& gate() { return gate_; }
    const ManualUnreadVisibilityGate& gate() const { return gate_; }
    const Position& observed() const { return observed_; }

    void observe(const Position& position)
    {
        if (!gate_.active() && !position.postId.isEmpty()
            && (observed_.postId.isEmpty() || position.isAfter(observed_)))
            observed_ = position;
    }

    void upwardScroll() { headConsumed_ = false; }
    void consumeUnreadHead(bool lowerEdgeVisible)
    {
        if (!manualTail_ && lowerEdgeVisible)
            headConsumed_ = true;
    }
    bool skipUnreadHead() const { return headConsumed_ && !manualTail_; }

    bool shouldQueue(quint64 timestamp, bool hasUnread, bool atAuthoritativeTail) const
    {
        return !atAuthoritativeTail && hasUnread && !gate_.active()
            && !inFlight_ && timestamp > sentAt_;
    }

    bool canCheckpoint() const
    {
        return !gate_.active() && !inFlight_ && !observed_.postId.isEmpty()
            && observed_.createAt > sentAt_;
    }

    std::optional<Checkpoint> beginCheckpoint()
    {
        if (!canCheckpoint())
            return std::nullopt;
        inFlight_ = true;
        return Checkpoint{++token_, observed_};
    }

    void reject(const Checkpoint& request)
    {
        if (inFlight_ && request.token == token_)
            inFlight_ = false;
    }

    Completion complete(const Checkpoint& request, bool success)
    {
        if (!inFlight_ || request.token != token_)
            return Completion::Ignored;
        inFlight_ = false;
        if (success && request.position.createAt > sentAt_)
            sentAt_ = request.position.createAt;
        return !success || observed_.createAt > request.position.createAt
            ? Completion::Retry : Completion::Settled;
    }

private:
    void invalidateCheckpoint()
    {
        ++token_;
        inFlight_ = false;
    }

    ManualUnreadVisibilityGate gate_;
    Position observed_;
    quint64 sentAt_ = 0;
    quint64 token_ = 0;
    quint64 markerRevision_ = 0;
    bool inFlight_ = false;
    bool manualTail_ = false;
    bool headConsumed_ = false;
};

} // namespace Mattermost
