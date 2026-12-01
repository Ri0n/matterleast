/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 * Licensed under the GNU Lesser General Public License, version 3 or later.
 */
#pragma once

#include <algorithm>
#include <optional>
#include <QString>
#include "long-list/LongListCore.h"

namespace Mattermost {

// Semantic target and reconciliation state of one timeline viewport. Actual
// pixel anchors, seek generations and lock timing belong to LongListCore.
class TimelineNavigationState
{
public:
    using Alignment = LongListCore::Alignment;
    using AnchorPoint = LongListCore::SemanticAnchorPoint;
    struct Anchor {
        AnchorPoint point = AnchorPoint::ItemCenter;
        qreal fraction = 0;
    };
    enum class Action { None, Scroll, Lock, Remap, Finalize };

    void begin(const QString& id, int index, Alignment alignment, int quietMs,
               std::optional<Anchor> anchor = std::nullopt)
    {
        postId_ = id;
        index_ = index;
        alignment_ = alignment;
        quietMs_ = std::max(0, quietMs);
        anchor_ = anchor;
        phase_ = Phase::Awaiting;
    }

    void clear()
    {
        postId_.clear();
        index_ = -1;
        phase_ = Phase::Idle;
        anchor_.reset();
    }

    const QString& postId() const { return postId_; }
    int index() const { return index_; }
    Alignment alignment() const { return alignment_; }
    int quietMs() const { return quietMs_; }
    const std::optional<Anchor>& anchor() const { return anchor_; }
    bool awaiting() const { return phase_ == Phase::Awaiting; }
    bool needsFinalize() const { return awaiting() || phase_ == Phase::Recenter; }

    Action restore(int index, bool physicalLock)
    {
        if (postId_.isEmpty() || index < 0)
            return Action::None;
        if (awaiting() || !physicalLock) {
            phase_ = Phase::Awaiting;
            const bool moved = index != index_;
            index_ = index;
            return moved ? Action::Scroll : Action::Finalize;
        }
        return index != index_ ? Action::Remap : Action::None;
    }

    Action finalize(int index, bool materialized, bool physicalLock)
    {
        if (postId_.isEmpty() || index < 0)
            return Action::None;
        index_ = index;
        if (!materialized) {
            if (!physicalLock)
                phase_ = Phase::Awaiting;
            return awaiting() ? Action::Scroll : Action::None;
        }
        return needsFinalize() || !physicalLock ? Action::Lock : Action::None;
    }

    void locked(int index)
    {
        index_ = index;
        phase_ = Phase::Locked;
    }

    // An identity remap does not consume a pending reflow.
    void remapped(int index) { index_ = index; }

    void targetReflow()
    {
        if (phase_ == Phase::Locked)
            phase_ = Phase::Recenter;
    }

    // Deferred unread navigation is initially allowed to reference a sparse
    // index. As soon as its ID is known, all remaps resolve that identity.
    void beginUnread(int index, const QString& id)
    {
        unreadIndex_ = index;
        unreadId_ = id;
    }
    void clearUnread()
    {
        unreadIndex_ = -1;
        unreadId_.clear();
    }
    int unreadIndex() const { return unreadIndex_; }
    const QString& unreadId() const { return unreadId_; }

    void rowsInserted(int first, int count)
    {
        if (unreadIndex_ >= first)
            unreadIndex_ += count;
    }
    void rowsRemoved(int first, int count)
    {
        if (unreadIndex_ < first)
            return;
        if (unreadIndex_ - first < count)
            clearUnread();
        else
            unreadIndex_ -= count;
    }
    void reconcileUnread(int count, int resolvedIndex, const QString& resolvedId)
    {
        if (unreadIndex_ < 0)
            return;
        if (resolvedIndex < 0 || resolvedIndex >= count) {
            clearUnread();
            return;
        }
        unreadIndex_ = resolvedIndex;
        if (unreadId_.isEmpty())
            unreadId_ = resolvedId;
    }

private:
    enum class Phase { Idle, Awaiting, Locked, Recenter };
    QString postId_;
    int index_ = -1;
    Alignment alignment_ = Alignment::Center;
    int quietMs_ = 2000;
    std::optional<Anchor> anchor_;
    Phase phase_ = Phase::Idle;
    int unreadIndex_ = -1;
    QString unreadId_;
};

} // namespace Mattermost
