/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <cstdint>

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

namespace Mattermost {

class Backend;
class BackendUser;
class Storage;

// Owned by Account in graphical builds, never by Backend.
class AvatarService final : public QObject
{
    Q_OBJECT
public:
    explicit AvatarService(Storage& storage);
    explicit AvatarService(Backend& backend); // Standalone transport fixtures.
    void setBackend(Backend* backend);
    void clear();
    void ensureAvatar(const BackendUser& user);

private:
    void invalidatePendingWork();
    void pictureVersionChanged();
    void requestAvatar(BackendUser& user, uint64_t pictureVersion, int attempt);

    Storage& _storage;
    QPointer<Backend> _backend;
    QSet<QString> _pendingUsers;
    QSet<QString> _inFlight;
    quint64 _generation = 0;
};

} // namespace Mattermost
