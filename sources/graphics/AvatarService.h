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

// Owned by Account in graphical builds, never by Backend.
class AvatarService final : public QObject
{
    Q_OBJECT
public:
    explicit AvatarService(Backend& backend);

    void ensureAvatar(const BackendUser& user);

private:
    void invalidatePendingWork();
    void pictureVersionChanged();
    void requestAvatar(BackendUser& user, uint64_t pictureVersion, int attempt);

    QPointer<Backend> _backend;
    bool _active = true;
    QSet<QString> _inFlight;
    quint64 _generation = 0;
};

} // namespace Mattermost
