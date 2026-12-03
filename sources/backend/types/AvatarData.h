/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <QByteArray>
#include <QCryptographicHash>
#include <QString>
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

    // Content identity can survive eviction of the encoded payload so a
    // decoded pixmap can still be reused without another disk/network read.
    bool isNull() const { return _digest.isEmpty(); }
    bool hasEncodedBytes() const { return !_bytes.isEmpty(); }
    void discardEncodedBytes() { _bytes = QByteArray(); }
    const QByteArray& bytes() const { return _bytes; }
    const QString& contentDigest() const { return _digest; }

private:
    QByteArray _bytes;
    QString _digest;
};

} // namespace Mattermost
