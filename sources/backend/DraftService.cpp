/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#include "DraftService.h"
#include <utility>
#include "LocalContentKeyStore.h"
#include "LocalMessageCrypto.h"

#include <algorithm>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QPointer>
#include <QStandardPaths>
#include <QStringList>

#include "Backend.h"
#include "NetworkRequest.h"
#include "PostProps.h"
#include "QByteArrayCreator.h"
#include "Storage.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "types/BackendTeam.h"
#include "types/BackendUser.h"

namespace Mattermost {
namespace {

Q_LOGGING_CATEGORY(lcDraftTrace, "mattermost.draft", QtInfoMsg)

QString entryKey(const QString& channelId, const QString& rootId)
{
    return channelId + QChar(0x1f) + rootId;
}

qint64 nextUpdateTime(const DraftEntry* previous)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    return previous ? std::max(now, previous->updateAt + 1) : now;
}

bool localAttachmentIntent(const DraftEntry& entry)
{
    return !entry.attachmentPaths.isEmpty()
        || entry.message.contains(QString::fromLatin1(LocalAttachmentMarkdown::SchemePrefix));
}

int httpStatus(const QNetworkReply& reply)
{
    return reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

bool httpSucceeded(const QNetworkReply& reply)
{
    const int status = httpStatus(reply);
    return reply.error() == QNetworkReply::NoError
        && status >= 200 && status < 300;
}

bool draftApiUnsupported(const QNetworkReply& reply)
{
    const int status = httpStatus(reply);
    return status == 404 || status == 405 || status == 501;
}

QJsonObject remoteDraftObject(const QJsonObject& data)
{
    const QJsonValue value = data.value(QStringLiteral("draft"));
    if (value.isObject()) {
        return value.toObject();
    }
    if (!value.isString()) {
        return {};
    }

    QJsonParseError error;
    const QJsonDocument document =
        QJsonDocument::fromJson(value.toString().toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return {};
    }
    return document.object();
}

DraftEntry remoteDraft(const QJsonObject& object)
{
    DraftEntry entry;
    entry.channelId = object.value(QStringLiteral("channel_id")).toString();
    entry.rootId = object.value(QStringLiteral("root_id")).toString();
    entry.message = object.value(QStringLiteral("message")).toString();
    entry.updateAt =
        object.value(QStringLiteral("update_at")).toVariant().toLongLong();

    const QJsonObject props = object.value(QStringLiteral("props")).toObject();
    entry.replyToPostId =
        props.value(QString::fromLatin1(PostProps::ReplyToPostId)).toString();
    return entry;
}

} // namespace

DraftService::DraftService(Storage& accountStorage, QObject* parent, KeyRequest requestKey)
    : QObject(parent), storage(accountStorage), requestKey_(std::move(requestKey))
{
}

DraftService::~DraftService()
{
    if (backend)
        detachBackend(*backend);
}

void DraftService::setBackend(Backend* session)
{
    if (backend == session || (session && &session->getStorage() != &storage))
        return;
    if (backend)
        detachBackend(*backend);
    if (!session)
        return;
    // Re-probe on a replacement session: an earlier unsupported response
    // may have been received while server configuration was changing.
    remoteSyncDisabled = false;
    backend = session;
    sessionConnections = new QObject(this);
    connector = new HTTPConnector(&session->networkSession());
    connector->setParent(session);
    ensureIdentity();
    if (!keyRequested) {
        keyRequested = true;
        requestKey_(this, [this](const QByteArray& key) {
            if (key.size() != LocalMessageCrypto::KeyBytes) {
                setLocalState(LocalState::MemoryOnly);
                qWarning() << "Drafts will stay in memory: local encryption key unavailable";
                return;
            }
            _encryptionKey = key;
            ensureIdentity();
            if (_loadedLocalDrafts) {
                persist();
                emit draftsChanged();
            }
        });
    }

    connect(session, &Backend::sessionEnding, sessionConnections.data(),
            [this, session] { detachBackend(*session); });
    connect(session, &Backend::serverDraftChanged, sessionConnections.data(),
            [this](const QJsonObject& data, bool deleted) {
        applyRemoteDraftEvent(data, deleted);
    });
    connect(session, &Backend::onAllTeamChannelsPopulated, sessionConnections.data(),
            [this] { syncAllTeams(); });
    connect(session, &Backend::onRealtimeRecovered, sessionConnections.data(),
            [this] { syncAllTeams(); });
    connect(session, &Backend::onWebSocketConnect, sessionConnections.data(),
            [this] {
        if (!storage.teams.empty())
            syncAllTeams();
    });
}

void DraftService::detachBackend(Backend& session)
{
    if (backend != &session)
        return;
    backend.clear();
    delete sessionConnections.data();
    if (connector) {
        connector->reset();
        connector->deleteLater();
        connector.clear();
    }
    ++syncGeneration;
    pendingTeamSyncs = 0;
    remoteKeysSeen.clear();
    teamSyncHadError = false;
}

void DraftService::clear()
{
    if (backend)
        detachBackend(*backend);
    entries.clear();
    identity.clear();
    if (_localState != LocalState::MemoryOnly) setLocalState(LocalState::WaitingForKey);
    storePath.clear();
    _loadedLocalDrafts = false;
    _persistencePending = false;
    remoteSyncDisabled = false;
    emit draftsChanged();
}

void DraftService::ensureIdentity()
{
    if (!storage.loginUser || (identity.isEmpty() && !backend))
        return;
    const QString userId = storage.loginUser->id;
    if (userId.isEmpty()) {
        return;
    }

    QByteArray identityMaterial = storage.serverEndpoint().toUtf8();
    identityMaterial.append('\0');
    identityMaterial.append(userId.toUtf8());
    const QString nextIdentity = QString::fromLatin1(
        QCryptographicHash::hash(identityMaterial, QCryptographicHash::Sha256)
            .toHex());

    if (identity == nextIdentity) {
        if (_loadedLocalDrafts || _encryptionKey.isEmpty()) return;
    } else {
        ++syncGeneration;
        identity = nextIdentity;
        if (_localState != LocalState::MemoryOnly) setLocalState(LocalState::WaitingForKey);
        _loadedLocalDrafts = false;
        _persistencePending = false;
        storePath.clear();
        remoteSyncDisabled = false;
        pendingTeamSyncs = 0;
        teamSyncHadError = false;
        remoteKeysSeen.clear();
        entries.clear();
    }

    if (_encryptionKey.isEmpty()) return;

    const QString base = QStandardPaths::writableLocation(
        QStandardPaths::AppDataLocation);
    storePath = QDir(base).filePath(
        QStringLiteral("drafts/") + identity + QStringLiteral(".json"));

    bool loaded = false;
    const QVector<DraftEntry> stored = DraftStore::load(
        storePath, _encryptionKey, &loaded);
    if (!loaded) {
        setLocalState(LocalState::WriteFailed);
        qWarning() << "Failed to load draft store" << storePath;
        return;
    }
    for (const DraftEntry& entry : stored) {
        if (!entries.contains(entry.key())) {
            entries.insert(entry.key(), entry);
        }
    }
    _loadedLocalDrafts = true;
    setLocalState(LocalState::Ready);
    emit localStoreReady();
}

int DraftService::draftCount()
{
    ensureIdentity();
    int count = 0;
    for (const auto& entry : std::as_const(entries))
        if (!entry.deleted)
            ++count;
    return count;
}

QVector<DraftEntry> DraftService::drafts()
{
    ensureIdentity();

    QVector<DraftEntry> result;
    result.reserve(entries.size());
    for (const DraftEntry& entry : entries) {
        if (!entry.deleted) {
            result.push_back(entry);
        }
    }
    std::sort(result.begin(), result.end(),
              [](const DraftEntry& left, const DraftEntry& right) {
        if (left.updateAt != right.updateAt) {
            return left.updateAt > right.updateAt;
        }
        return left.key() < right.key();
    });
    return result;
}

bool DraftService::findDraft(const QString& channelId, const QString& rootId,
                             DraftEntry& draft)
{
    ensureIdentity();

    const auto it = entries.constFind(entryKey(channelId, rootId));
    if (it == entries.cend() || it->deleted) {
        return false;
    }
    draft = *it;
    return true;
}

bool DraftService::findDraftByKey(const QString& key, DraftEntry& draft)
{
    ensureIdentity();

    const auto it = entries.constFind(key);
    if (it == entries.cend() || it->deleted) {
        return false;
    }
    draft = *it;
    return true;
}

void DraftService::setLocalState(LocalState state)
{
    _localState = state;
    const auto revision = ++_localRevision;
    // Notify after the store transaction, coalescing superseded revisions.
    QMetaObject::invokeMethod(this, [this, revision] {
        if (_localRevision == revision) emit localStateChanged();
    }, Qt::QueuedConnection);
}

bool DraftService::persist()
{
    // Keychain completion is asynchronous. Do not report a failed write
    // before we have even loaded the encrypted store. The key callback
    // flushes in-memory edits; load/key errors have their own warnings.
    if (!_loadedLocalDrafts || storePath.isEmpty()) {
        _persistencePending = true;
        setLocalState(_localState);
        return false;
    }
    QVector<DraftEntry> stored;
    stored.reserve(entries.size());
    for (const DraftEntry& entry : entries) {
        stored.push_back(entry);
    }
    _persistencePending = !DraftStore::save(storePath, stored, _encryptionKey);
    if (_persistencePending)
        qWarning() << "Failed to save draft store" << storePath;
    setLocalState(_persistencePending ? LocalState::WriteFailed : LocalState::Saved);
    return !_persistencePending;
}

void DraftService::updateDraft(const QString& channelId, const QString& rootId,
                               const QString& message,
                               const QString& replyToPostId,
                               const QStringList& attachmentPaths)
{
    ensureIdentity();
    if (channelId.isEmpty()) {
        return;
    }

    const QString key = entryKey(channelId, rootId);
    const auto existing = entries.constFind(key);

    if (message.isEmpty() && attachmentPaths.isEmpty()) {
        if (existing == entries.cend()) {
            if (_persistencePending)
                persist();
            return;
        }
        if (!existing->remotePresent && !existing->syncRequested) {
            entries.remove(key);
            persist();
            emit draftChanged(channelId, rootId);
            emit draftsChanged();
            return;
        }

        DraftEntry tombstone = existing.value();
        if (tombstone.deleted && tombstone.message.isEmpty()
            && tombstone.replyToPostId.isEmpty()
            && tombstone.attachmentPaths.isEmpty()
            && !tombstone.syncRequested) {
            if (_persistencePending)
                persist();
            return;
        }
        tombstone.message.clear();
        tombstone.replyToPostId.clear();
        tombstone.attachmentPaths.clear();
        tombstone.updateAt = nextUpdateTime(&existing.value());
        tombstone.dirty = true;
        tombstone.deleted = true;
        tombstone.syncRequested = false;
        entries.insert(key, tombstone);
        persist();
        emit draftChanged(channelId, rootId);
        emit draftsChanged();
        return;
    }

    if (existing != entries.cend() && !existing->deleted
        && existing->message == message
        && existing->replyToPostId == replyToPostId
        && existing->attachmentPaths == attachmentPaths) {
        if (_persistencePending)
            persist();
        return;
    }

    DraftEntry entry;
    entry.channelId = channelId;
    entry.rootId = rootId;
    entry.message = message;
    entry.replyToPostId = replyToPostId;
    entry.attachmentPaths = attachmentPaths;
    entry.updateAt = nextUpdateTime(
        existing == entries.cend() ? nullptr : &existing.value());
    entry.dirty = true;
    entry.deleted = false;
    entry.remotePresent =
        existing != entries.cend() && existing->remotePresent;
    entry.syncRequested = false;
    entries.insert(key, entry);
    persist();

    qCInfo(lcDraftTrace).nospace()
        << "LOCAL_SAVE channel=" << channelId
        << " root=" << rootId
        << " chars=" << message.size()
        << " remotePresent=" << entry.remotePresent;

    emit draftChanged(channelId, rootId);
    emit draftsChanged();
}

void DraftService::flushDraft(const QString& channelId, const QString& rootId)
{
    ensureIdentity();
    if (channelId.isEmpty()) {
        return;
    }

    const QString key = entryKey(channelId, rootId);
    auto current = entries.find(key);
    if (current == entries.end() || current->isRecovered()) {
        if (_persistencePending)
            persist();
        return;
    }

    if (current->deleted && !current->remotePresent
        && !current->syncRequested) {
        entries.erase(current);
        persist();
        emit draftChanged(channelId, rootId);
        emit draftsChanged();
        return;
    }

    // Neither local paths nor text containing unresolved inline attachment
    // markers can be synchronized safely. Retain the last remote-copy flag
    // for eventual removal or resumption of text-only synchronization.
    if (localAttachmentIntent(current.value()) || !current->dirty || remoteSyncDisabled) {
        if (_persistencePending)
            persist();
        return;
    }

    current->syncRequested = true;
    const DraftEntry snapshot = current.value();
    persist();

    qCInfo(lcDraftTrace).nospace()
        << "REMOTE_FLUSH channel=" << channelId
        << " root=" << rootId
        << " chars=" << snapshot.message.size()
        << " deleted=" << snapshot.deleted
        << " remotePresent=" << snapshot.remotePresent;

    syncEntry(snapshot);
}

void DraftService::removeDraft(const QString& channelId, const QString& rootId)
{
    ensureIdentity();
    if (channelId.isEmpty()) {
        return;
    }

    const QString key = entryKey(channelId, rootId);
    const auto existing = entries.constFind(key);
    if (existing == entries.cend()) {
        return;
    }

    if (remoteSyncDisabled
        || (!existing->remotePresent && !existing->syncRequested)) {
        entries.remove(key);
        persist();
        qCInfo(lcDraftTrace).nospace()
            << "LOCAL_DISCARD channel=" << channelId
            << " root=" << rootId
            << " reason=no-remote-copy";
        emit draftChanged(channelId, rootId);
        emit draftsChanged();
        return;
    }

    DraftEntry tombstone = existing.value();
    tombstone.message.clear();
    tombstone.replyToPostId.clear();
    tombstone.attachmentPaths.clear();
    tombstone.updateAt = nextUpdateTime(&existing.value());
    tombstone.dirty = true;
    tombstone.deleted = true;
    tombstone.syncRequested = true;
    entries.insert(key, tombstone);
    persist();

    qCInfo(lcDraftTrace).nospace()
        << "REMOTE_DELETE channel=" << channelId
        << " root=" << rootId;
    emit draftChanged(channelId, rootId);
    emit draftsChanged();
    syncEntry(tombstone);
}

QString DraftService::addRecoveredDraft(
    const QString& channelId,
    const QString& rootId,
    const QString& message,
    const QString& replyToPostId,
    const QStringList& attachmentPaths,
    const QString& recoveryId)
{
    ensureIdentity();
    if (channelId.isEmpty() || recoveryId.isEmpty()
        || (message.isEmpty() && attachmentPaths.isEmpty())) {
        return {};
    }

    DraftEntry entry;
    entry.channelId = channelId;
    entry.rootId = rootId;
    entry.message = message;
    entry.replyToPostId = replyToPostId;
    entry.attachmentPaths = attachmentPaths;
    entry.recoveryId = recoveryId;

    const QString key = entry.key();
    const auto existing = entries.constFind(key);
    if (existing != entries.cend() && !existing->deleted
        && existing->message == message
        && existing->replyToPostId == replyToPostId
        && existing->attachmentPaths == attachmentPaths) {
        // An earlier in-memory edit may not have reached disk. Recovery
        // callers may consume their durable outbox record only after saving.
        return (!_persistencePending || persist()) ? key : QString();
    }

    entry.updateAt = nextUpdateTime(
        existing == entries.cend() ? nullptr : &existing.value());
    // Recovered entries never participate in Mattermost's one-draft-per-
    // conversation API. They are durable local recovery records only.
    entry.dirty = false;
    entry.remotePresent = false;
    entry.syncRequested = false;

    const bool hadExisting = existing != entries.cend();
    DraftEntry previous;
    if (hadExisting) {
        previous = existing.value();
    }

    entries.insert(key, entry);
    if (!persist()) {
        // The caller uses an empty result as "do not consume the durable outbox
        // record". Restore the in-memory map as well so a failed disk write is
        // not mistaken for successful recovery during this process lifetime.
        if (hadExisting) {
            entries.insert(key, previous);
        } else {
            entries.remove(key);
        }
        return {};
    }

    emit draftChanged(channelId, rootId);
    emit draftsChanged();
    return key;
}

void DraftService::updateRecoveredDraft(const QString& key,
                                        const QString& message,
                                        const QString& replyToPostId,
                                        const QStringList& attachmentPaths)
{
    ensureIdentity();
    auto existing = entries.find(key);
    if (existing == entries.end() || existing->deleted
        || !existing->isRecovered()) {
        return;
    }

    if (message.isEmpty() && attachmentPaths.isEmpty()) {
        removeDraftByKey(key);
        return;
    }
    if (existing->message == message
        && existing->replyToPostId == replyToPostId
        && existing->attachmentPaths == attachmentPaths) {
        if (_persistencePending)
            persist();
        return;
    }

    existing->message = message;
    existing->replyToPostId = replyToPostId;
    existing->attachmentPaths = attachmentPaths;
    existing->updateAt = nextUpdateTime(&existing.value());
    existing->dirty = false;
    existing->remotePresent = false;
    existing->syncRequested = false;
    const QString channelId = existing->channelId;
    const QString rootId = existing->rootId;
    persist();
    emit draftChanged(channelId, rootId);
    emit draftsChanged();
}

void DraftService::removeDraftByKey(const QString& key)
{
    ensureIdentity();
    auto existing = entries.find(key);
    if (existing == entries.end() || existing->deleted) {
        return;
    }

    if (!existing->isRecovered()) {
        const QString channelId = existing->channelId;
        const QString rootId = existing->rootId;
        removeDraft(channelId, rootId);
        return;
    }

    const QString channelId = existing->channelId;
    const QString rootId = existing->rootId;
    entries.erase(existing);
    persist();
    emit draftChanged(channelId, rootId);
    emit draftsChanged();
}

void DraftService::syncEntry(const DraftEntry& draft)
{
    ensureIdentity();
    if (!backend || !connector || draft.isRecovered() || remoteSyncDisabled || draft.channelId.isEmpty()
        || localAttachmentIntent(draft) || !draft.syncRequested) {
        return;
    }

    QJsonObject props;
    if (!draft.deleted && !draft.replyToPostId.isEmpty()) {
        props.insert(QString::fromLatin1(PostProps::ReplyToPostId),
                     draft.replyToPostId);
    }

    QJsonObject payload {
        {QStringLiteral("channel_id"), draft.channelId},
        {QStringLiteral("root_id"), draft.rootId},
        {QStringLiteral("message"),
         draft.deleted ? QString() : draft.message},
        {QStringLiteral("props"), props},
    };

    NetworkRequest request(backend->networkSession(), QStringLiteral("drafts"));
    const QString key = draft.key();
    connector->post(
        request, QByteArrayCreator(payload),
        HttpResponseCallback(
            [this, sessionGuard = QPointer<QObject>(sessionConnections), key, draft](const QJsonDocument& document,
                               const QNetworkReply& reply) {
        if (!sessionGuard)
            return;
        if (draftApiUnsupported(reply)) {
            qCInfo(lcDraftTrace).nospace()
                << "REMOTE_ACK key=" << key
                << " result=unsupported";
            disableRemoteSync();
            return;
        }
        if (!httpSucceeded(reply)) {
            qCInfo(lcDraftTrace).nospace()
                << "REMOTE_ACK key=" << key
                << " result=error"
                << " http=" << httpStatus(reply)
                << " network=" << reply.error();
            return;
        }

        qCInfo(lcDraftTrace).nospace()
            << "REMOTE_ACK key=" << key
            << " result=ok"
            << " deleted=" << draft.deleted;

        auto current = entries.find(key);
        if (current == entries.end()) {
            return;
        }
        if (current->updateAt != draft.updateAt
            || current->message != draft.message
            || current->replyToPostId != draft.replyToPostId
            || current->attachmentPaths != draft.attachmentPaths
            || current->deleted != draft.deleted) {
            if (!draft.deleted && localAttachmentIntent(current.value())) {
                // A text-only request completed after adding a local file.
                current->remotePresent = true;
                persist();
            }
            if (!draft.deleted && current->deleted
                && current->syncRequested) {
                current->remotePresent = true;
                persist();
                syncEntry(current.value());
            }
            return;
        }

        if (draft.deleted) {
            entries.erase(current);
            persist();
            return;
        }

        current->dirty = false;
        current->remotePresent = true;
        current->syncRequested = false;
        const qint64 serverUpdateAt =
            document.object().value(QStringLiteral("update_at"))
                .toVariant().toLongLong();
        if (serverUpdateAt > 0) {
            current->updateAt = serverUpdateAt;
        }
        const QString channelId = current->channelId;
        const QString rootId = current->rootId;
        persist();
        emit draftChanged(channelId, rootId);
        emit draftsChanged();
    }));
}

void DraftService::applyRemoteDraftEvent(const QJsonObject& data, bool deleted)
{
    ensureIdentity();
    if (remoteSyncDisabled) {
        return;
    }

    const QJsonObject object = remoteDraftObject(data);
    if (object.isEmpty()) {
        return;
    }

    const QString userId =
        object.value(QStringLiteral("user_id")).toString();
    const QString loginUserId = storage.loginUser ? storage.loginUser->id : QString();
    if (!userId.isEmpty() && !loginUserId.isEmpty()
        && userId != loginUserId) {
        return;
    }

    DraftEntry remote = remoteDraft(object);
    if (remote.channelId.isEmpty()) {
        return;
    }

    qCInfo(lcDraftTrace).nospace()
        << "REMOTE_EVENT channel=" << remote.channelId
        << " root=" << remote.rootId
        << " deleted=" << deleted
        << " chars=" << remote.message.size()
        << " updateAt=" << remote.updateAt;

    const qint64 deleteAt =
        object.value(QStringLiteral("delete_at")).toVariant().toLongLong();
    deleted = deleted || deleteAt > 0;
    const QString key = remote.key();
    auto local = entries.find(key);

    if (deleted) {
        if (local == entries.end() || local->isRecovered()) {
            return;
        }

        if ((local->dirty || localAttachmentIntent(local.value())) && !local->deleted) {
            local->remotePresent = false;
            persist();
            return;
        }

        const QString channelId = local->channelId;
        const QString rootId = local->rootId;
        entries.erase(local);
        persist();
        emit draftChanged(channelId, rootId);
        emit draftsChanged();
        return;
    }

    if (remote.updateAt <= 0
        || (remote.message.isEmpty() && remote.replyToPostId.isEmpty())) {
        return;
    }

    remote.dirty = false;
    remote.deleted = false;
    remote.remotePresent = true;
    remote.syncRequested = false;

    if (local != entries.end()) {
        if (local->isRecovered()) {
            return;
        }

        if (localAttachmentIntent(local.value())) {
            local->remotePresent = true;
            persist();
            return;
        }
        if (local->dirty) {
            local->remotePresent = true;
            if (local->syncRequested && !local->deleted
                && local->message == remote.message
                && local->replyToPostId == remote.replyToPostId) {
                local->dirty = false;
                local->syncRequested = false;
                local->updateAt = std::max(local->updateAt, remote.updateAt);
                persist();
                emit draftChanged(local->channelId, local->rootId);
                emit draftsChanged();
            } else {
                persist();
            }
            return;
        }

        if (local->updateAt > remote.updateAt) {
            return;
        }
        if (local->updateAt == remote.updateAt
            && local->message == remote.message
            && local->replyToPostId == remote.replyToPostId
            && !local->deleted && local->remotePresent) {
            return;
        }
    }

    entries.insert(key, remote);
    persist();
    emit draftChanged(remote.channelId, remote.rootId);
    emit draftsChanged();
}

void DraftService::syncAllTeams()
{
    ensureIdentity();
    if (!backend || !connector || remoteSyncDisabled || !storage.loginUser
        || storage.loginUser->id.isEmpty()) {
        return;
    }

    QStringList teamIds;
    for (const auto& pair : storage.teams) {
        if (!pair.second.delete_at)
            teamIds.push_back(pair.first);
    }
    if (teamIds.isEmpty()) {
        return;
    }

    const QPointer<QObject> sessionGuard(sessionConnections);
    const quint64 generation = ++syncGeneration;
    pendingTeamSyncs = static_cast<int>(teamIds.size());
    teamSyncHadError = false;
    remoteKeysSeen.clear();

    for (const QString& teamId : teamIds) {
        if (!sessionGuard || !backend || !connector)
            return;
        NetworkRequest request(backend->networkSession(), 
            QStringLiteral("users/me/teams/") + teamId
            + QStringLiteral("/drafts"));
        connector->get(
            request,
            HttpResponseCallback(
                [this, sessionGuard, generation](const QJsonDocument& document,
                                   const QNetworkReply& reply) {
            if (!sessionGuard || generation != syncGeneration) {
                return;
            }

            // A missing/inaccessible team is not proof that the draft API
            // is unsupported for the whole account. Do not reconcile an
            // incomplete snapshot, or permanently disable subsequent writes.
            bool changed = false;
            if (!httpSucceeded(reply) || !document.isArray()) {
                teamSyncHadError = true;
                qCInfo(lcDraftTrace).nospace()
                    << "REMOTE_LIST result=error http=" << httpStatus(reply)
                    << " network=" << reply.error();
            } else {
                for (const QJsonValue& value : document.array()) {
                    DraftEntry remote = remoteDraft(value.toObject());
                    if (remote.channelId.isEmpty() || remote.updateAt <= 0
                        || (remote.message.isEmpty()
                            && remote.replyToPostId.isEmpty())) {
                        continue;
                    }

                    const QString key = remote.key();
                    remoteKeysSeen.insert(key);

                    remote.remotePresent = true;
                    remote.syncRequested = false;

                    auto local = entries.find(key);
                    if (local != entries.end() && (local->dirty || localAttachmentIntent(local.value()))) {
                        if (!local->remotePresent) {
                            local->remotePresent = true;
                            changed = true;
                        }
                        continue;
                    }

                    if (local == entries.end()
                        || remote.updateAt > local->updateAt) {
                        entries.insert(key, remote);
                        changed = true;
                    }
                }
            }

            if (changed) {
                persist();
                emit draftsChanged();
            }

            --pendingTeamSyncs;
            if (pendingTeamSyncs == 0) {
                finishTeamSync(generation);
            }
        }));
    }
}

void DraftService::finishTeamSync(quint64 generation)
{
    if (generation != syncGeneration || remoteSyncDisabled
        || teamSyncHadError) {
        return;
    }

    QVector<DraftEntry> toSync;
    QVector<QString> toRemove;
    bool stateChanged = false;

    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->isRecovered()) {
            continue;
        }

        const bool existsRemotely = remoteKeysSeen.contains(it.key());
        if (existsRemotely) {
            if (!it->remotePresent) {
                it->remotePresent = true;
                stateChanged = true;
            }
            if (it->dirty && it->syncRequested) {
                toSync.push_back(it.value());
            }
            continue;
        }

        if (it->remotePresent) {
            it->remotePresent = false;
            stateChanged = true;
        }

        if (localAttachmentIntent(it.value())) {
            continue;
        }
        if (it->dirty) {
            if (it->deleted) {
                toRemove.push_back(it.key());
            } else {
                // Recover a locally autosaved text draft whose explicit
                // flush was missed. A dirty local edit is deliberately
                // retained even if its former remote copy was deleted;
                // only publish it when there is no current server copy.
                if (!it->syncRequested) {
                    it->syncRequested = true;
                    stateChanged = true;
                }
                toSync.push_back(it.value());
            }
        } else {
            toRemove.push_back(it.key());
        }
    }

    bool removed = false;
    for (const QString& key : toRemove) {
        if (entries.remove(key)) {
            removed = true;
        }
    }
    if (removed || stateChanged) {
        persist();
        emit draftsChanged();
    }

    for (const DraftEntry& entry : toSync) {
        syncEntry(entry);
    }
}

void DraftService::disableRemoteSync()
{
    if (remoteSyncDisabled) {
        return;
    }

    remoteSyncDisabled = true;
    ++syncGeneration;
    pendingTeamSyncs = 0;
    remoteKeysSeen.clear();

    bool changed = false;
    for (auto it = entries.begin(); it != entries.end();) {
        if (it->deleted) {
            it = entries.erase(it);
            changed = true;
        } else {
            if (it->syncRequested || it->remotePresent) {
                it->syncRequested = false;
                it->remotePresent = false;
                changed = true;
            }
            ++it;
        }
    }
    if (changed) {
        persist();
        emit draftsChanged();
    }
}

} // namespace Mattermost
