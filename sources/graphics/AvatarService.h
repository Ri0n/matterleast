/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <cstdint>

#include <QObject>
#include <QSet>
#include <QString>

namespace Mattermost {

class Backend;
class BackendUser;

// Lazily created by graphical consumers only. The session owns the service,
// but does not know about it or construct it.
class AvatarService final : public QObject
{
    Q_OBJECT
public:
    static AvatarService& instance(Backend& backend);

    void ensureAvatar(const BackendUser& user);

private:
    explicit AvatarService(Backend& backend);
    void invalidatePendingWork();
    void pictureVersionChanged();
    void requestAvatar(BackendUser& user, uint64_t pictureVersion, int attempt);

    Backend& _backend;
    QSet<QString> _inFlight;
    quint64 _generation = 0;
};

} // namespace Mattermost
