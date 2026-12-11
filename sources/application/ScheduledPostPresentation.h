// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>

namespace Mattermost {

// Only for a read-only collection snapshot, never ingest this into the
// repository, post source, outbox or read tracking.
inline QJsonObject scheduledPostPresentation(QJsonObject scheduled)
{
    const auto time = scheduled.value(QStringLiteral("scheduled_at"));
    scheduled.insert(QStringLiteral("create_at"), time);
    scheduled.insert(QStringLiteral("update_at"), time);
    auto metadata = scheduled.value(QStringLiteral("metadata")).toObject();
    const auto priority = scheduled.value(QStringLiteral("priority")).toObject();
    if (!priority.isEmpty())
        metadata.insert(QStringLiteral("priority"), priority);
    auto files = metadata.value(QStringLiteral("files")).toArray();
    QSet<QString> known;
    for (const auto& file : files)
        known.insert(file.toObject().value(QStringLiteral("id")).toString());
    for (const auto& value : scheduled.value(QStringLiteral("file_ids")).toArray()) {
        const auto id = value.toString();
        if (id.isEmpty() || known.contains(id)) continue;
        known.insert(id);
        // A server may omit metadata for uploads not yet attached to a post.
        // Keep the real ID, not an invented filename or thumbnail.
        files.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), id}});
    }
    metadata.insert(QStringLiteral("files"), files);
    scheduled.insert(QStringLiteral("metadata"), metadata);
    return scheduled;
}

} // namespace Mattermost
