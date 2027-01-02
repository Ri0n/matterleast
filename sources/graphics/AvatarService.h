/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "backend/RequestCooldown.h"

#include <cstdint>
#include <list>
#include <QHash>

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

namespace Mattermost {

class Account;
class Backend;
class BackendUser;
class Storage;

// Owned by Account in graphical builds, never by Backend.
class AvatarService final : public QObject
{
    Q_OBJECT
public:
    static AvatarService* forAccount(const Account& account);

    explicit AvatarService(Storage& storage);
    explicit AvatarService(Backend& backend); // Standalone transport fixtures.
    ~AvatarService() override;
    void setBackend(Backend* backend);
    void clear();
    void ensureAvatar(const BackendUser& user);
    // Per-account encoded payload budget, independent of Qt's decoded cache.
    static constexpr qint64 DefaultEncodedByteBudget = 16 * 1024 * 1024;
    // @test-support Force eviction and recovery with a small deterministic avatar fixture.
    void setEncodedByteBudget(qint64 bytes);
    // @test-support Check per-account eviction and measure retained bytes independently of RSS.
    qint64 residentEncodedBytes() const { return _residentEncodedBytes; }

private:
    void invalidatePendingWork();
    void pictureVersionChanged();
    void requestAvatar(BackendUser& user, uint64_t pictureVersion, int attempt);

    void touchResident(BackendUser& user);
    void forgetResident(const QString& id, bool discardBytes);
    void trimEncodedCache();
    struct ResidentAvatar {
        QPointer<BackendUser> user;
        QString digest;
        qint64 bytes;
        std::list<QString>::iterator position;
        QMetaObject::Connection destroyed;
    };
    std::list<QString> _residentOrder; // oldest first
    QHash<QString, ResidentAvatar> _residents;
    qint64 _encodedByteBudget = DefaultEncodedByteBudget;
    qint64 _residentEncodedBytes = 0;

    Storage& _storage;
    QPointer<Backend> _backend;
    QSet<QString> _pendingUsers;
    QSet<QString> _inFlight;
    RequestCooldown _failures;
    quint64 _generation = 0;
};

} // namespace Mattermost
