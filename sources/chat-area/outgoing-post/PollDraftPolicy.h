// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QSet>
#include <QStringList>
#include "backend/types/BackendNewPollData.h"

namespace Mattermost {

inline QVector<QString> normalizedPollOptions(const QStringList& lines)
{
    QVector<QString> options;
    for (const auto& line : lines) {
        const auto option = line.trimmed();
        if (!option.isEmpty())
            options.append(option);
    }
    return options;
}

// Shared composer and submission input contract. Zero votes means unlimited.
// Team/channel authorization and in-flight command correlation are separate.
inline QString pollDraftError(const BackendNewPollData& poll)
{
    if (poll.question.trimmed().isEmpty())
        return QObject::tr("Enter a poll question.");
    if (poll.options.size() < 2)
        return QObject::tr("At least two options are required.");
    QSet<QString> unique;
    for (const auto& raw : poll.options) {
        const auto option = raw.trimmed();
        if (option.isEmpty())
            return QObject::tr("Poll options cannot be empty.");
        if (unique.contains(option))
            return QObject::tr("Duplicate options are not allowed.");
        unique.insert(option);
    }
    if (poll.maxVotes < 0 || poll.maxVotes > poll.options.size())
        return QObject::tr("Votes per user must be between zero (unlimited) and the number of options.");
    return {};
}

} // namespace Mattermost
