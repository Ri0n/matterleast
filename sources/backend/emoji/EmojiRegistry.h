#pragma once

#include <optional>

#include <QCache>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "EmojiDefs.h"

namespace Mattermost {

/**
 * Account-scoped emoji presentation registry.
 *
 * Generated built-ins remain immutable in EmojiInfo. Runtime custom emoji are
 * stored by Mattermost name and retained across replacement network sessions
 * of the same account. Network sessions only bind their custom-emoji resolver.
 */
class EmojiRegistry final : public QObject
{
    Q_OBJECT
public:
    explicit EmojiRegistry(QObject* parent = nullptr);

    // Local lookup only. Unknown names never trigger a resolver request.
    std::optional<Emoji> lookupByName(const QString& emojiName) const;
    std::optional<Emoji> resolveByName(const QString& emojiName);
    // Return the local image path from a registry-produced presentation, or empty for Unicode.
    static QString presentationImagePath(const Emoji& emoji);
    QVector<Emoji> getAllEmojis(uint32_t category, uint32_t skinTone) const;
    QStringList matchingNames(const QString& prefix, int limit) const;

    void addCustomEmoji(const QString& emojiName, const QString& emojiPath);
    void clearCustomEmojis();
    void dropMissingCustomEmojiFiles();
    bool isCustomEmojiPath(const QString& emojiPath) const;

signals:
    void customEmojiRequested(const QString& name);
    void customEmojiAdded(const QString& name);

private:
    static bool isValidCustomEmojiName(const QString& name);
    static QString normalizedCustomEmojiPath(QString path);
    static Emoji customEmojiPresentation(const QString& name,
                                         const QString& path);

    QCache<QString, QString> _customEmojiPathsByName;
    QSet<QString> _customEmojiDirectories;
    static const QSet<QString>& builtInCustomEmojiPaths();
};

} // namespace Mattermost
