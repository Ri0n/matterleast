#pragma once

#include <QStringList>
#include <QVector>

#include "ReactionUsage.h"

namespace Mattermost {

class EmojiRegistry;

class ReactionUsageTracker
{
public:
    static ReactionUsageTracker& instance(const QString& server);

    void recordMessage(const QString& text, const EmojiRegistry& registry);
    void recordUse(const QString& emojiName);
    QVector<ReactionUsageEntry> ranking() const;
    QStringList topNames(int limit = -1) const;

private:
    ReactionUsageTracker(const QString& key, const QStringList& aliases);
    void save() const;

    QString settingsKey_;
    ReactionUsageModel model_ {16};
};

} // namespace Mattermost
