/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace Mattermost {

class Storage;

struct DraftEntry {
    QString channelId;
    QString rootId;
    QString message;
    QString replyToPostId;
    // Ordered local paths for both ordinary and recovered drafts. Mattermost
    // cannot synchronize local attachment intent; such drafts stay local.
    QStringList attachmentPaths;
    // Local-only identity for recovered unsent messages. Ordinary Mattermost
    // drafts keep this empty and retain the server-compatible (channel, root)
    // uniqueness rule.
    QString recoveryId;
    qint64 updateAt = 0;
    bool dirty = false;
    bool deleted = false;
    bool remotePresent = false;
    bool syncRequested = false;

    QString key() const;
    bool isRecovered() const { return !recoveryId.isEmpty(); }
};

class DraftStore final
{
public:
    // Drafts and the outbox share an owner, including during restart recovery.
    static QString accountFileName(const Storage& storage);
    static bool prepareAccountFiles(const QString& localAccountId, const QString& server,
                                    const QString& userId, bool hadVerifiedRecord);
    static bool removeAccountFiles(const QString& localAccountId, const QString& server,
                                   const QString& userId);

    static QVector<DraftEntry> load(const QString& path, const QByteArray& key,
                                    bool* ok = nullptr);
    static bool save(const QString& path, const QVector<DraftEntry>& drafts,
                     const QByteArray& key);
};

} // namespace Mattermost
