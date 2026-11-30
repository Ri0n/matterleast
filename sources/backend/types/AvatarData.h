/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <QByteArray>
#include <QCryptographicHash>
#include <QString>
#include <functional>
#include <utility>

namespace Mattermost {

// Encoded avatar content, independent of the graphical frontend. Compute
// identity once, when bytes arrive, not on every rendering request.
class AvatarData final
{
public:
    AvatarData() = default;
    explicit AvatarData(QByteArray bytes)
        : _bytes(std::move(bytes))
        , _digest(_bytes.isEmpty() ? QString() : QString::fromLatin1(
              QCryptographicHash::hash(_bytes, QCryptographicHash::Sha256).toHex()))
    {
    }

    bool isNull() const { return _bytes.isEmpty(); }
    const QByteArray& bytes() const { return _bytes; }
    const QString& contentDigest() const { return _digest; }

private:
    QByteArray _bytes;
    QString _digest;
};

// Optional synchronous frontend validation. Must not mutate the session.
using AvatarValidator = std::function<bool(const AvatarData&)>;

} // namespace Mattermost
