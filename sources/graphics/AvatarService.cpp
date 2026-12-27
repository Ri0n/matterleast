/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#include "AvatarService.h"

#include <iterator>
#include <utility>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>

#include "AvatarImage.h"
#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/NetworkRequest.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {

namespace {
QString avatarRequestKey(const BackendUser& user, uint64_t pictureVersion)
{
    return user.id + QLatin1Char(':')
        + QString::number(static_cast<qulonglong>(pictureVersion));
}
} // namespace

AvatarService* AvatarService::forAccount(const Account& account)
{
    if (!account._avatars) {
        auto service = std::make_unique<AvatarService>(*account.storage());
        connect(&account, &Account::sessionChanged, service.get(), &AvatarService::setBackend);
        connect(&account, &Account::retainedDataClearing, service.get(), &AvatarService::clear);
        service->setBackend(account.backend());
        account._avatars = std::move(service);
    }
    return static_cast<AvatarService*>(account._avatars.get());
}

AvatarService::AvatarService(Storage& storage)
    : _storage(storage)
{
}

AvatarService::AvatarService(Backend& backend)
    : AvatarService(backend.getStorage())
{
    setBackend(&backend);
}

AvatarService::~AvatarService()
{
    clear();
}

void AvatarService::setEncodedByteBudget(qint64 bytes)
{
    _encodedByteBudget = qMax<qint64>(0, bytes);
    trimEncodedCache();
}

void AvatarService::forgetResident(const QString& id, bool discardBytes)
{
    const auto it = _residents.find(id);
    if (it == _residents.end())
        return;
    const auto entry = it.value();
    _residents.erase(it);
    _residentOrder.erase(entry.position);
    _residentEncodedBytes -= entry.bytes;
    disconnect(entry.destroyed);
    if (discardBytes && entry.user && entry.user->avatar.contentDigest() == entry.digest)
        entry.user->avatar.discardEncodedBytes();
}

void AvatarService::trimEncodedCache()
{
    while (_residentEncodedBytes > _encodedByteBudget && !_residentOrder.empty()) {
        const QString oldest = _residentOrder.front();
        // Eviction is not a picture revision and must not emit onAvatarChanged
        // or trigger a fetch. Existing views keep their decoded pixmaps.
        forgetResident(oldest, true);
    }
}

void AvatarService::touchResident(BackendUser& user)
{
    if (!user.avatar.hasEncodedBytes())
        return;
    const qint64 bytes = user.avatar.bytes().size();
    const auto it = _residents.find(user.id);
    if (it != _residents.end() && it->user == &user
        && it->digest == user.avatar.contentDigest() && it->bytes == bytes) {
        _residentOrder.splice(_residentOrder.end(), _residentOrder, it->position);
        return;
    }
    forgetResident(user.id, false);
    if (bytes > _encodedByteBudget) {
        // An oversized payload must not flush every unrelated resident just
        // to evict itself. Keep any reusable decoded image and its digest.
        avatarPixmap(user.avatar);
        user.avatar.discardEncodedBytes();
        return;
    }
    _residentOrder.push_back(user.id);
    const auto destroyed = connect(&user, &QObject::destroyed, this, [this, id = user.id] {
        forgetResident(id, false);
        _pendingUsers.remove(id);
    });
    _residents.insert(user.id, ResidentAvatar{&user, user.avatar.contentDigest(), bytes,
                                            std::prev(_residentOrder.end()), destroyed});
    _residentEncodedBytes += bytes;
    trimEncodedCache();
}

void AvatarService::setBackend(Backend* backend)
{
    if (backend && &backend->getStorage() != &_storage)
        return;
    if (_backend == backend)
        return;
    invalidatePendingWork();
    _backend = backend;
    if (!backend)
        return;
    connect(backend, &Backend::sessionEnding, this,
            &AvatarService::invalidatePendingWork);
    // Resume only unfinished requests or explicit demand recorded offline,
    // not every avatar that has ever been shown.
    const auto pending = _pendingUsers;
    for (const QString& id : pending) {
        if (auto* user = _storage.getUserById(id))
            ensureAvatar(*user);
        else
            _pendingUsers.remove(id);
    }
}

void AvatarService::clear()
{
    invalidatePendingWork();
    _pendingUsers.clear();
    while (!_residentOrder.empty()) {
        const QString oldest = _residentOrder.front();
        forgetResident(oldest, true);
    }
}

void AvatarService::invalidatePendingWork()
{
    if (_backend)
        disconnect(_backend, nullptr, this, nullptr);
    _backend.clear();
    ++_generation;
    _inFlight.clear();
    _failures.clear();
}

void AvatarService::pictureVersionChanged()
{
    if (auto* user = qobject_cast<BackendUser*>(sender()))
        ensureAvatar(*user);
}

void AvatarService::ensureAvatar(const BackendUser& user)
{
    if (user.id.isEmpty())
        return;
    auto* storedUser = _storage.getUserById(user.id);
    if (storedUser != &user)
        return;

    // Only users requested by a graphical consumer are observed.
    connect(storedUser, &BackendUser::onPictureVersionChanged, this,
            &AvatarService::pictureVersionChanged, Qt::UniqueConnection);
    const auto version = storedUser->last_picture_update;
    if (storedUser->avatar_picture_update == version && !storedUser->avatar.isNull()) {
        if (storedUser->avatar.hasEncodedBytes()) {
            touchResident(*storedUser);
            _pendingUsers.remove(storedUser->id);
            return;
        }
        if (!avatarPixmap(storedUser->avatar).isNull()) {
            _pendingUsers.remove(storedUser->id);
            return;
        }
    }

    _pendingUsers.insert(storedUser->id);
    if (!_backend)
        return;
    const auto key = avatarRequestKey(*storedUser, version);
    if (_failures.active(key)) {
        _pendingUsers.remove(storedUser->id);
        return;
    }
    if (_inFlight.contains(key))
        return;
    _inFlight.insert(key);
    requestAvatar(*storedUser, version, 0);
}

void AvatarService::requestAvatar(BackendUser& user, uint64_t pictureVersion, int attempt)
{
    if (!_backend)
        return;
    const auto key = avatarRequestKey(user, pictureVersion);
    const auto generation = _generation;
    const QPointer<BackendUser> userGuard(&user);
    const QPointer<AvatarService> guard(this);

    NetworkRequest request(_backend->networkSession(),
        QStringLiteral("users/") + user.id + QStringLiteral("/image?_=")
            + QString::number(static_cast<qulonglong>(pictureVersion)), true);
    request.setPriority(QNetworkRequest::LowPriority);
    request.setAttribute(QNetworkRequest::BackgroundRequestAttribute, true);
    // Use the account's configured disk cache. A retry after a bad payload
    // must not simply decode the same cached response again.
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         attempt == 0 ? QNetworkRequest::PreferCache
                                      : QNetworkRequest::AlwaysNetwork);

    _backend->httpTransport().get(request, HttpResponseCallback(
        [guard, userGuard, key, pictureVersion, attempt, generation](
            QVariant status, QByteArray data) {
            if (!guard || !guard->_backend || guard->_generation != generation)
                return;
            auto* currentUser = userGuard.data();
            if (!currentUser || currentUser->last_picture_update != pictureVersion) {
                guard->_inFlight.remove(key);
                return;
            }

            AvatarData avatar(std::move(data));
            if (status.toInt() != QNetworkReply::NoError || avatarPixmap(avatar).isNull()) {
                if (attempt < 2) {
                    QTimer::singleShot(1000 * (attempt + 1), guard.data(),
                        [guard, userGuard, key, pictureVersion, attempt, generation] {
                            if (!guard || guard->_generation != generation
                                || !guard->_inFlight.contains(key))
                                return;
                            if (!userGuard || userGuard->last_picture_update != pictureVersion) {
                                guard->_inFlight.remove(key);
                                return;
                            }
                            guard->requestAvatar(*userGuard, pictureVersion, attempt + 1);
                        });
                } else {
                    guard->_inFlight.remove(key);
                    guard->_failures.record(key);
                    guard->_pendingUsers.remove(currentUser->id);
                }
                return;
            }

            guard->_inFlight.remove(key);
            guard->_pendingUsers.remove(currentUser->id);
            currentUser->avatar = std::move(avatar);
            currentUser->avatar_picture_update = pictureVersion;
            guard->touchResident(*currentUser);
            emit currentUser->onAvatarChanged();
        }));
}

} // namespace Mattermost
