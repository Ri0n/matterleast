/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#include "AvatarService.h"

#include <utility>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>

#include "AvatarImage.h"
#include "backend/Backend.h"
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

AvatarService& AvatarService::instance(Backend& backend)
{
    auto* service = backend.findChild<AvatarService*>(QString(), Qt::FindDirectChildrenOnly);
    if (!service)
        service = new AvatarService(backend);
    // Backend::reset disconnects its outgoing signals. Re-establish the
    // lifecycle fence if this Backend is reused for another session.
    connect(&backend, &Backend::sessionEnding, service,
            &AvatarService::invalidatePendingWork, Qt::UniqueConnection);
    return *service;
}

AvatarService::AvatarService(Backend& backend)
    : QObject(&backend), _backend(backend)
{
}

void AvatarService::invalidatePendingWork()
{
    ++_generation;
    _inFlight.clear();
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
    auto* storedUser = _backend.getStorage().getUserById(user.id);
    if (!storedUser)
        return;

    // Only users requested by a graphical consumer are observed.
    connect(storedUser, &BackendUser::onPictureVersionChanged, this,
            &AvatarService::pictureVersionChanged, Qt::UniqueConnection);
    const auto version = storedUser->last_picture_update;
    if (!storedUser->avatar.isNull() && storedUser->avatar_picture_update == version)
        return;

    const auto key = avatarRequestKey(*storedUser, version);
    if (_inFlight.contains(key))
        return;
    _inFlight.insert(key);
    requestAvatar(*storedUser, version, 0);
}

void AvatarService::requestAvatar(BackendUser& user, uint64_t pictureVersion, int attempt)
{
    const auto key = avatarRequestKey(user, pictureVersion);
    const auto generation = _generation;
    const QPointer<BackendUser> userGuard(&user);
    const QPointer<AvatarService> guard(this);

    NetworkRequest request(_backend.networkSession(),
        QStringLiteral("users/") + user.id + QStringLiteral("/image?_=" )
            + QString::number(static_cast<qulonglong>(pictureVersion)), true);
    request.setPriority(QNetworkRequest::LowPriority);
    request.setAttribute(QNetworkRequest::BackgroundRequestAttribute, true);
    // Use the account's configured disk cache. A retry after a bad payload
    // must not simply decode the same cached response again.
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         attempt == 0 ? QNetworkRequest::PreferCache
                                      : QNetworkRequest::AlwaysNetwork);

    _backend.httpTransport().get(request, HttpResponseCallback(
        [guard, userGuard, key, pictureVersion, attempt, generation](
            QVariant status, QByteArray data) {
            if (!guard || guard->_generation != generation)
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
                }
                return;
            }

            guard->_inFlight.remove(key);
            currentUser->avatar = std::move(avatar);
            currentUser->avatar_picture_update = pictureVersion;
            emit currentUser->onAvatarChanged();
        }));
}

} // namespace Mattermost
