// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QSet>
#include <memory>
#include <functional>
#include "backend/types/BackendUser.h"

namespace Mattermost {

// Observe only the currently projected users. Replacing the receiver also
// cancels queued notifications from the previous projection/session.
class ProjectedUserStatusWatch
{
public:
    void reset()
    {
        receiver_.reset();
        users_.clear();
    }
    void update(const QSet<const BackendUser*>& users, const std::function<void()>& changed,
                bool watchPresence = true)
    {
        if (users == users_ && watchPresence == watchPresence_) return;
        watchPresence_ = watchPresence;
        reset();
        users_ = users;
        if (users_.isEmpty()) return;
        receiver_ = std::make_unique<QObject>();
        for (const auto* user : users_) {
            if (watchPresence_)
                QObject::connect(user, &BackendUser::onStatusChanged, receiver_.get(), changed, Qt::QueuedConnection);
            QObject::connect(user, &BackendUser::onCustomStatusChanged, receiver_.get(), changed, Qt::QueuedConnection);
        }
    }
private:
    bool watchPresence_ = true;
    QSet<const BackendUser*> users_;
    std::unique_ptr<QObject> receiver_;
};

} // namespace Mattermost
