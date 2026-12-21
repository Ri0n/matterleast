/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include "DraftStore.h"
#include "LocalContentKeyStore.h"
#include "HTTPConnector.h"

namespace Mattermost {

class Backend;
class Storage;

class DraftService final : public QObject
{
    Q_OBJECT
public:
    using KeyRequest = std::function<void(QObject*, LocalContentKeyStore::Callback)>;
    explicit DraftService(Storage& storage, QObject* parent = nullptr,
                          KeyRequest requestKey = LocalContentKeyStore::request);
    ~DraftService() override;
    void setBackend(Backend* backend);
    void detachBackend(Backend& backend);
    void clear();
    bool initialized() const { return keyRequested; }
    enum class LocalState { WaitingForKey, Ready, Saved, MemoryOnly, WriteFailed };
    LocalState localState() const { return _localState; }
    quint64 localRevision() const { return _localRevision; }
    bool localStoreLoaded() const { return _loadedLocalDrafts; }
    bool ownsStorage(const Storage& value) const { return &storage == &value; }

    QVector<DraftEntry> drafts();
    int draftCount();
    bool findDraft(const QString& channelId, const QString& rootId,
                   DraftEntry& draft);
    bool findDraftByKey(const QString& key, DraftEntry& draft);

    // Debounced composer autosave is local-only.
    void updateDraft(const QString& channelId, const QString& rootId,
                     const QString& message, const QString& replyToPostId,
                     const QStringList& attachmentPaths = {});
    // Explicitly publish the latest ordinary draft state.
    void flushDraft(const QString& channelId, const QString& rootId);
    // Explicit discard/send: delete remotely only when a server copy exists or
    // a previous remote flush is still outstanding.
    void removeDraft(const QString& channelId, const QString& rootId);

    // Recovered unsent messages are intentionally local-only. Multiple entries
    // may coexist for one conversation, keyed by their former pending_post_id.
    QString addRecoveredDraft(const QString& channelId,
                              const QString& rootId,
                              const QString& message,
                              const QString& replyToPostId,
                              const QStringList& attachmentPaths,
                              const QString& recoveryId);
    void updateRecoveredDraft(const QString& key,
                              const QString& message,
                              const QString& replyToPostId,
                              const QStringList& attachmentPaths);
    void removeDraftByKey(const QString& key);

    void syncAllTeams();

    // Mattermost emits draft_created/draft_updated/draft_deleted over the
    // authenticated WebSocket. Merge those notifications with the same
    // timestamp/conflict semantics as HTTP draft synchronization.
    void applyRemoteDraftEvent(const QJsonObject& data, bool deleted);

signals:
    void localStoreReady();
    void localStateChanged();
    void draftsChanged();
    void draftChanged(const QString& channelId, const QString& rootId);

private:
    void ensureIdentity();
    void setLocalState(LocalState state);
    LocalState _localState = LocalState::WaitingForKey;
    quint64 _localRevision = 0;
    bool persist();
    void syncEntry(const DraftEntry& draft);
    void finishTeamSync(quint64 generation);
    void disableRemoteSync();

    Storage& storage;
    KeyRequest requestKey_;
    QPointer<Backend> backend;
    QPointer<HTTPConnector> connector;
    QPointer<QObject> sessionConnections;
    bool keyRequested = false;
    QHash<QString, DraftEntry> entries;
    QString identity;
    QString storePath;
    QByteArray _encryptionKey;
    bool _loadedLocalDrafts = false;
    bool _persistencePending = false;
    bool remoteSyncDisabled = false;
    quint64 syncGeneration = 0;
    int pendingTeamSyncs = 0;
    bool teamSyncHadError = false;
    QSet<QString> remoteKeysSeen;
};

} // namespace Mattermost
