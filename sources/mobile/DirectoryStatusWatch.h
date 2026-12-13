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
class DirectoryStatusWatch
{
public:
    void reset()
    {
        receiver_.reset();
        users_.clear();
    }
    void update(const QSet<const BackendUser*>& users, const std::function<void()>& changed)
    {
        if (users == users_) return;
        reset();
        users_ = users;
        if (users_.isEmpty()) return;
        receiver_ = std::make_unique<QObject>();
        for (const auto* user : users_) {
            QObject::connect(user, &BackendUser::onStatusChanged, receiver_.get(), changed, Qt::QueuedConnection);
            QObject::connect(user, &BackendUser::onCustomStatusChanged, receiver_.get(), changed, Qt::QueuedConnection);
        }
    }
private:
    QSet<const BackendUser*> users_;
    std::unique_ptr<QObject> receiver_;
};

} // namespace Mattermost
