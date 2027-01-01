#include <memory>
#include <vector>

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QtTest>

#include "backend/Backend.h"
#include "backend/PendingPostService.h"
#include "backend/PostPriority.h"
#include "backend/PostCreateService.h"
#include "backend/types/BackendFile.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "backend/DraftService.h"
#include "backend/LocalMessageCrypto.h"
#include "application/ComposerDraftSession.h"
#include "backend/PostProps.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "chat-area/OutboxPostSource.h"

using namespace Mattermost;

namespace {

QJsonObject postJson(const QString& id, qint64 createAt)
{
    return QJsonObject {
        {QStringLiteral("id"), id},
        {QStringLiteral("channel_id"), QStringLiteral("channel")},
        {QStringLiteral("user_id"), QStringLiteral("other")},
        {QStringLiteral("message"), id},
        {QStringLiteral("create_at"), QJsonValue::fromVariant(createAt)},
        {QStringLiteral("update_at"), QJsonValue::fromVariant(createAt)},
    };
}

class FakePostSource final : public AbstractPostSource
{
public:
    explicit FakePostSource(Storage& storage)
        : storage_(storage)
    {
    }

    int itemCount() const override
    {
        return static_cast<int>(posts_.size());
    }

    bool isAvailable(int index) const override
    {
        return index >= 0 && index < itemCount() && posts_[index] != nullptr;
    }

    BackendPost* postAt(int index) const override
    {
        return isAvailable(index) ? posts_[index].get() : nullptr;
    }

    QString postIdAt(int index) const override
    {
        BackendPost* post = postAt(index);
        return post ? post->id : QString();
    }

    int indexOfPost(const QString& id) const override
    {
        for (int i = 0; i < itemCount(); ++i) {
            if (posts_[i] && posts_[i]->id == id) {
                return i;
            }
        }
        return -1;
    }

    void requestRange(int first,
                      int last,
                      RequestReason,
                      quint64) override
    {
        if (first <= last) {
            emit rangeAvailable(first, last);
        }
        emit rangeRequestFinished(first, last);
    }

    void appendCoarse(const QString& id,
                      qint64 createAt,
                      const QString& pendingPostId = {})
    {
        QJsonObject raw = postJson(id, createAt);
        if (!pendingPostId.isEmpty()) {
            raw.insert(QStringLiteral("pending_post_id"), pendingPostId);
            raw.insert(QStringLiteral("user_id"), storage_.loginUser->id);
        }
        posts_.push_back(
            std::make_unique<BackendPost>(raw, storage_));
        emit itemCountChanged(itemCount());
        emit rangeAvailable(itemCount() - 1, itemCount() - 1);
    }

    void appendGap()
    {
        posts_.push_back(nullptr);
        emit itemCountChanged(itemCount());
    }

    void removeFirstByRemap()
    {
        const int previousCount = itemCount();
        posts_.erase(posts_.begin());
        emit layoutChanged(0, previousCount - 1);
    }

private:
    Storage& storage_;
    std::vector<std::unique_ptr<BackendPost>> posts_;
};

QJsonObject channelJson()
{
    return QJsonObject {
        {QStringLiteral("id"), QStringLiteral("channel")},
        {QStringLiteral("type"), QStringLiteral("O")},
        {QStringLiteral("display_name"), QStringLiteral("Channel")},
    };
}

} // namespace

class OutboxPostSourceTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
             + QStringLiteral("/outbox")).removeRecursively();
    }

    void independentSendersAtTheSameMillisecond()
    {
        Backend desktop, terminal;
        auto& a = desktop.getStorage();
        auto& b = terminal.getStorage();
        const QJsonObject user{{"id", "same-user"}, {"username", "same-user"}};
        a.addUser(user, true);
        b.addUser(user, true);
        DraftService left(a), right(b);
        PendingPostService first(a, left), second(b, right);
        first.setBackend(&desktop);
        second.setBackend(&terminal);
        const auto id = first.newPendingPostId(1700000000000LL);
        const auto other = second.newPendingPostId(1700000000000LL);
        QVERIFY(id.startsWith(QStringLiteral("same-user:1700000000000:")));
        QCOMPARE(id.section(':', 0, 1), other.section(':', 0, 1));
        QVERIFY(id != other);
    }

    void noLocalKeyKeepsEditsInMemory()
    {
        Backend backend;
        auto& storage = backend.getStorage();
        storage.addUser(QJsonObject{{"id", "memory-only"}, {"username", "memory-only"}}, true);
        DraftService drafts(storage, nullptr,
            [](QObject*, LocalContentKeyStore::Callback callback) { callback(QByteArray()); });
        drafts.setBackend(&backend);
        QCoreApplication::sendPostedEvents(&drafts, QEvent::MetaCall);
        QSignalSpy stateChanges(&drafts, &DraftService::localStateChanged);
        drafts.updateDraft(QStringLiteral("room"), {}, QStringLiteral("first edit"), {});
        drafts.updateDraft(QStringLiteral("room"), {}, QStringLiteral("keep me"), {});
        // Consecutive local edits publish only the latest state after the transaction.
        QCOMPARE(stateChanges.count(), 0);
        QCoreApplication::sendPostedEvents(&drafts, QEvent::MetaCall);
        QCOMPARE(stateChanges.count(), 1);
        DraftEntry entry;
        QVERIFY(drafts.findDraft(QStringLiteral("room"), {}, entry));
        QCOMPARE(entry.message, QStringLiteral("keep me"));
        QCOMPARE(drafts.localState(), DraftService::LocalState::MemoryOnly);
        QCOMPARE(drafts.draftCount(), 1);
    }

    void uploadStateTextIncludesMeasuredProgress()
    {
        QCOMPARE(
            PendingPostService::stateText(
                PendingPostState::Uploading, 0, 0, QString(), 42),
            QStringLiteral("Uploading attachment… 42%"));
        QCOMPARE(
            PendingPostService::stateText(
                PendingPostState::Uploading, 0, 0, QString()),
            QStringLiteral("Uploading attachment…"));
        QCOMPARE(PendingPostService::stateText(
            PendingPostState::Uploading, 0, 0, QString(), 100),
            QStringLiteral("Waiting for server…"));
    }

    void startupRecoveryWaitsForDraftKeyWithoutLosingNewPendingPosts()
    {
        if (!LocalMessageCrypto::isAvailable())
            QSKIP("Local content encryption is unavailable");
        const QString accountId = QStringLiteral("outbox-owner");
        const QString server = QStringLiteral("https://chat.example.test/team");
        const QString userId = QStringLiteral("delayed-draft-key-recovery");
        Backend backend(nullptr, std::make_shared<Storage>(nullptr, accountId), {});
        backend.networkSession().setHost(server);
        auto& storage = backend.getStorage();
        storage.attachSession(&backend.networkSession());
        storage.addUser(QJsonObject{{"id", userId}, {"username", userId}}, true);
        BackendChannel channel(storage, channelJson());

        QVERIFY(DraftStore::removeAccountFiles(accountId, server, userId));
        const QDir data(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        const auto legacyName = QString::fromLatin1(QCryptographicHash::hash(
            storage.serverEndpoint().toUtf8() + '\0' + userId.toUtf8(),
            QCryptographicHash::Sha256).toHex()) + QStringLiteral(".json");
        const auto name = DraftStore::accountFileName(storage);
        QVERIFY(!name.isEmpty() && name != legacyName);
        const auto oldOutbox = data.filePath(QStringLiteral("outbox/") + legacyName);
        const auto oldDrafts = data.filePath(QStringLiteral("drafts/") + legacyName);
        const auto outboxPath = data.filePath(QStringLiteral("outbox/") + name);
        const auto draftPath = data.filePath(QStringLiteral("drafts/") + name);
        QVERIFY(QDir().mkpath(QFileInfo(outboxPath).absolutePath()));
        QFile file(oldOutbox);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const QByteArray record = QJsonDocument(QJsonObject{
            {"version", 2}, {"posts", QJsonArray{QJsonObject{
                {"pending_post_id", "old-pending"}, {"channel_id", channel.id},
                {"message", "unsent before restart"}}}}}).toJson(QJsonDocument::Compact);
        QCOMPARE(file.write(record.left(8)), qint64(8));
        file.close();

        const QByteArray key(LocalMessageCrypto::KeyBytes, 'k');
        DraftEntry saved;
        saved.channelId = QStringLiteral("saved-room");
        saved.message = QStringLiteral("local draft");
        saved.updateAt = 1;
        QVERIFY(DraftStore::save(oldDrafts, {saved}, key));
        QVERIFY(DraftStore::prepareAccountFiles(accountId, server, userId, true));
        QVERIFY(!QFile::exists(oldDrafts) && QFile::exists(draftPath));
        // Retry after only the drafts were moved, then with both files moved.
        QVERIFY(QFile::rename(outboxPath, oldOutbox));
        QVERIFY(DraftStore::prepareAccountFiles(accountId, server, userId, true));
        QVERIFY(DraftStore::prepareAccountFiles(accountId, server, userId, true));
        QVERIFY(!QFile::exists(oldOutbox));
        file.setFileName(outboxPath);

        LocalContentKeyStore::Callback deliverKey;
        DraftService drafts(storage, nullptr,
            [&deliverKey](QObject*, LocalContentKeyStore::Callback callback) {
                deliverKey = std::move(callback);
            });
        drafts.setBackend(&backend);
        QVERIFY(bool(deliverKey));
        PendingPostService outbox(storage, drafts);
        outbox.setBackend(&backend);
        // An incomplete migrated record must survive a new send attempt.
        QVERIFY(outbox.enqueue(channel, QStringLiteral("keep in composer"), {},
                               {}, {}, QStringLiteral("rejected")).isEmpty());
        QCOMPARE(file.size(), qint64(8));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(file.write(record), qint64(record.size()));
        file.close();
        outbox.setBackend(&backend);
        QVERIFY(!drafts.localStoreLoaded());
        QCOMPARE(drafts.localState(), DraftService::LocalState::WaitingForKey);
        QVERIFY(drafts.drafts().isEmpty());
        QVERIFY(QFile::exists(outboxPath));

        QCOMPARE(outbox.enqueue(channel, QStringLiteral("new live post"), {},
                                {}, {}, QStringLiteral("new-pending")),
                 QStringLiteral("new-pending"));
        QVERIFY(outbox.pendingPost(QStringLiteral("new-pending")));

        deliverKey(key);
        QVERIFY(drafts.localStoreLoaded());
        QCOMPARE(drafts.localState(), DraftService::LocalState::Saved);
#ifdef Q_OS_UNIX
        const auto others = QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther;
        QVERIFY(!(QFileInfo(outboxPath).permissions() & others));
        QVERIFY(!(QFileInfo(QFileInfo(outboxPath).absolutePath()).permissions() & others));
#endif
        // Deliver the queued recovery without running the new post's send timer.
        QCoreApplication::sendPostedEvents(&outbox, QEvent::MetaCall);
        QCOMPARE(drafts.draftCount(), 2);
        const auto recovered = drafts.drafts().first();
        QCOMPARE(recovered.recoveryId, QStringLiteral("old-pending"));
        QCOMPARE(recovered.message, QStringLiteral("unsent before restart"));
        DraftEntry restored;
        QVERIFY(drafts.findDraft(saved.channelId, {}, restored));
        QCOMPARE(restored.message, saved.message);
        QVERIFY(outbox.pendingPost(QStringLiteral("new-pending")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto remaining = QJsonDocument::fromJson(file.readAll())
            .object().value(QStringLiteral("posts")).toArray();
        file.close();
        QCOMPARE(remaining.size(), 1);
        QCOMPARE(remaining.first().toObject().value(QStringLiteral("pending_post_id")).toString(),
                 QStringLiteral("new-pending"));
        bool loaded = false;
        const auto durable = DraftStore::load(draftPath, key, &loaded);
        QVERIFY(loaded);
        QCOMPARE(durable.size(), 2);
        QVERIFY(durable.first().key() == recovered.key() || durable.last().key() == recovered.key());
        QVERIFY(outbox.cancel(QStringLiteral("new-pending")));
        QVERIFY(DraftStore::removeAccountFiles(accountId, server, userId));
        QVERIFY(!QFile::exists(draftPath));
    }

    void staleOutboxCannotBeAdoptedOrReplaceLivePosts()
    {
        const QString account = QStringLiteral("local-a");
        const QString server = QStringLiteral("https://chat.example.test");
        const QString user = QStringLiteral("remote");
        const QDir data(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        const auto path = [&](const QString& id, const QString& url, const QString& uid) {
            NetworkSessionContext session;
            session.setHost(url);
            Storage storage(&session, id);
            storage.addUser(QJsonObject{{"id", uid}, {"username", uid}}, true);
            return data.filePath(QStringLiteral("outbox/") + DraftStore::accountFileName(storage));
        };
        const auto legacy = path({}, server, user);
        const auto current = path(account, server, user);
        const auto oldServer = path(account, server + QStringLiteral("/other"), user);
        const auto oldUser = path(account, server, QStringLiteral("other"));
        const auto sibling = path(QStringLiteral("local-b"), server, user);
        QVERIFY(QDir().mkpath(QFileInfo(current).absolutePath()));
        QVERIFY(DraftStore::removeAccountFiles(account, server, user));
        for (const auto& name : {legacy, oldServer, oldUser, sibling}) {
            QFile file(name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("stale"), qint64(5));
        }
        QVERIFY(DraftStore::prepareAccountFiles(account, server, user, false));
        QVERIFY(DraftStore::prepareAccountFiles(account, server, user, true));
        QVERIFY(!QFile::exists(current) && !QFile::exists(legacy));
        QVERIFY(DraftStore::removeAccountFiles(account, server, user));
        QVERIFY(!QFile::exists(oldServer) && !QFile::exists(oldUser));
        QVERIFY(QFile::exists(sibling));

        QVERIFY(QFile::copy(sibling, legacy));
        QFile live(current);
        QVERIFY(live.open(QIODevice::WriteOnly));
        QCOMPARE(live.write("live"), qint64(4));
        live.close();
        QVERIFY(DraftStore::prepareAccountFiles(account, server, user, true));
        QVERIFY(live.open(QIODevice::ReadOnly));
        QCOMPARE(live.readAll(), QByteArray("live"));
        live.close();
        QVERIFY(live.remove());
        QVERIFY(DraftStore::prepareAccountFiles(account, server, user, true));
        QVERIFY(!live.exists());
        QVERIFY(DraftStore::removeAccountFiles(account, server, user));
        QVERIFY(QFile::remove(sibling));
    }

    void sharedComposerDraftIdentityAndTransientQuote()
    {
        Backend backend;
        backend.getStorage().addUser(QJsonObject{{"id", "composer-draft-scope-test-user"},
            {"username", "draft-test"}}, true);
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        ComposerDraftSession session;
        session.bind(drafts, QStringLiteral("composer-scope-channel"), {});
        auto entry = session.snapshot();
        QVERIFY(session.matches(entry));
        entry.replyToPostId = QStringLiteral("quote");
        QVERIFY(session.update(entry));
        QCOMPARE(session.snapshot().replyToPostId, entry.replyToPostId);
        DraftEntry stored;
        QVERIFY(!drafts.findDraft(entry.channelId, entry.rootId, stored));
        entry.message = QStringLiteral("ordinary");
        QVERIFY(session.update(entry));
        QVERIFY(drafts.findDraft(entry.channelId, entry.rootId, stored));
        QCOMPARE(stored.replyToPostId, entry.replyToPostId);
        QCOMPARE(stored.message, entry.message);
        // A regular draft key is not a recovered-draft selection.
        QVERIFY(!session.selectDraft(stored.key(), true));
        QVERIFY(session.selectDraft(stored.key()));
        QVERIFY(!session.recovered());
        session.setConversation(entry.channelId, QStringLiteral("thread"));
        QVERIFY(!session.matches(entry));
        QVERIFY(!session.update(entry));
        QVERIFY(!session.selectDraft(stored.key()));
        QVERIFY(session.snapshot().message.isEmpty());
        QVERIFY(session.snapshot().replyToPostId.isEmpty());
        auto thread = session.snapshot();
        thread.attachmentPaths = QStringList{QStringLiteral("/tmp/attachment.png")};
        QVERIFY(session.update(thread));
        QCOMPARE(session.snapshot().attachmentPaths, thread.attachmentPaths);
        session.discard();
        QVERIFY(session.snapshot().attachmentPaths.isEmpty());
        session.setConversation(entry.channelId, {});
        QCOMPARE(session.snapshot().message, entry.message);
        session.discard();
        QVERIFY(session.snapshot().replyToPostId.isEmpty());
        QVERIFY(!drafts.findDraft(entry.channelId, {}, stored));
        session.clear();
        QVERIFY(!session.active());
        QVERIFY(!session.update(entry));
    }

    void sharedComposerSubmissionConsumesOnlyAcceptedDraft()
    {
        Backend backend;
        backend.getStorage().addUser(QJsonObject{{"id", "composer-submit-test-user"},
            {"username", "draft-test"}}, true);
        BackendChannel channel(backend.getStorage(), channelJson());
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService outbox(backend.getStorage(), drafts);
        ComposerDraftSession session;
        session.bind(drafts, channel.id, {});
        auto entry = session.snapshot();
        entry.message = QStringLiteral("ordinary");
        QVERIFY(session.update(entry));
        drafts.updateDraft(channel.id, QStringLiteral("thread"), QStringLiteral("thread draft"), {});
        // Offline or failed admission must preserve the draft.
        QVERIFY(!session.submit(outbox, channel, entry, {}, QStringLiteral("offline")).accepted());
        QCOMPARE(session.snapshot().message, entry.message);
        outbox.setBackend(&backend);
        const auto id = outbox.newPendingPostId();
        QVERIFY(!id.isEmpty());
        auto other = entry;
        other.rootId = QStringLiteral("thread");
        QVERIFY(!session.submit(outbox, channel, other, {}, id).accepted());
        DraftService unrelated(backend.getStorage());
        PendingPostService wrongOutbox(backend.getStorage(), unrelated);
        QVERIFY(!session.submit(wrongOutbox, channel, entry, {}, id).accepted());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(!session.submit(outbox, channel, entry,
            {{QString(), directory.filePath(QStringLiteral("missing")), QString()}}, id).accepted());
        QCOMPARE(session.snapshot().message, entry.message);
        QVERIFY(!outbox.pendingPost(id));
        entry = session.snapshot();
        auto newer = entry;
        newer.message = QStringLiteral("newer draft");
        QVERIFY(session.update(newer));
        QVERIFY(!session.submit(outbox, channel, entry, {}, id).accepted());
        QCOMPARE(session.snapshot().message, newer.message);
        QVERIFY(!outbox.pendingPost(id));
        entry = session.snapshot();
        const auto metadata = PostPriority{QStringLiteral("urgent"), true, false}.metadata();
        const auto result = session.submit(outbox, channel, entry, {}, id, metadata);
        QCOMPARE(result.pendingId, id);
        QVERIFY(result.error.isEmpty());
        QVERIFY(session.snapshot().message.isEmpty());
        const auto* pending = outbox.pendingPost(id);
        QVERIFY(pending);
        QCOMPARE(pending->wireMessage, entry.message);
        QCOMPARE(pending->metadata, metadata);
        DraftEntry thread;
        QVERIFY(drafts.findDraft(channel.id, QStringLiteral("thread"), thread));
        QCOMPARE(thread.message, QStringLiteral("thread draft"));
        QVERIFY(outbox.cancel(id));

        entry.message = QStringLiteral("inline reply");
        QVERIFY(session.update(entry));
        const auto inlineId = outbox.newPendingPostId();
        const auto root = QStringLiteral("thread");
        QVERIFY(session.submit(outbox, channel, session.snapshot(), {}, inlineId, metadata, root).accepted());
        QVERIFY(outbox.pendingIds(channel.id, {}).isEmpty());
        QVERIFY(outbox.pendingIds(channel.id, {}, ChannelHistoryMode::Inline).contains(inlineId));
        QVERIFY(outbox.pendingIds(channel.id, root).contains(inlineId));
        QVERIFY(outbox.pendingPost(inlineId)->metadata.isEmpty());
        QVERIFY(session.snapshot().message.isEmpty());
        QVERIFY(drafts.findDraft(channel.id, root, thread));
        QCOMPARE(thread.message, QStringLiteral("thread draft"));
        QVERIFY(outbox.cancel(inlineId));

        entry.message = QStringLiteral("send this");
        QVERIFY(session.update(entry));
        entry = session.snapshot();
        const auto laterId = outbox.newPendingPostId();
        const auto observer = connect(&outbox, &PendingPostService::postAdded, &drafts,
            [&](const QString&, const QString&, const QString& added) {
                if (added == laterId)
                    drafts.updateDraft(channel.id, {}, QStringLiteral("arrived during handoff"), {});
            });
        QVERIFY(session.submit(outbox, channel, entry, {}, laterId).accepted());
        disconnect(observer);
        QCOMPARE(session.snapshot().message, QStringLiteral("arrived during handoff"));
        QVERIFY(outbox.cancel(laterId));

        // A direct observer can close the composer while the accepted post
        // is being published. Its rollback guard must not touch freed memory.
        auto closing = std::make_unique<ComposerDraftSession>();
        closing->bind(drafts, channel.id, {});
        const auto closingId = outbox.newPendingPostId();
        const auto closeObserver = connect(&outbox, &PendingPostService::postAdded, &drafts,
            [&](const QString&, const QString&, const QString& added) {
                if (added == closingId)
                    closing.reset();
            });
        QVERIFY(closing->submit(outbox, channel, closing->snapshot(), {}, closingId).accepted());
        disconnect(closeObserver);
        QVERIFY(!closing);
        QVERIFY(outbox.pendingPost(closingId));
        QCOMPARE(session.snapshot().message, QStringLiteral("arrived during handoff"));
        QVERIFY(outbox.cancel(closingId));
        session.discard();
        drafts.removeDraft(channel.id, QStringLiteral("thread"));
    }

    void sharedEditSnapshotRetainsQuoteAndOriginalFiles()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(), channelJson());
        auto json = postJson(QStringLiteral("edit-target"), 1000);
        const auto prefix = QuotedReplyFormat::buildFallback(QStringLiteral("quoted"),
            QStringLiteral("Alice"), QStringLiteral("Original"), false);
        json.insert("message", prefix + QStringLiteral("old text"));
        auto* post = channel.addPost(json);
        QVERIFY(post);
        post->files.emplace_back(QJsonObject{{"id", "first-file"}});
        post->files.emplace_back(QJsonObject{{"id", "second-file"}});
        auto request = PostCreateService::captureEdit(*post, QStringLiteral("new text"));
        QCOMPARE(request.postId, post->id);
        QCOMPARE(request.wireMessage, prefix + QStringLiteral("new text"));
        QCOMPARE(request.fileIds, (QList<QString>{QStringLiteral("first-file"), QStringLiteral("second-file")}));
        // A later authoritative update must not alter an in-flight edit.
        post->message = QStringLiteral("changed by server");
        post->files.clear();
        QCOMPARE(request.wireMessage, prefix + QStringLiteral("new text"));
        QCOMPARE(request.fileIds.size(), 2);
        auto withImage = request;
        withImage.wireMessage += LocalAttachmentMarkdown::image("new", "abcd-1234", 0);
        QString error;
        QVERIFY(!withImage.appendFiles({}, error));
        QCOMPARE(withImage.fileIds, request.fileIds);
        QVERIFY(withImage.appendFiles({"new-file"}, error));
        QCOMPARE(withImage.fileIds, (QList<QString>{"first-file", "second-file", "new-file"}));
        QVERIFY(withImage.wireMessage.endsWith("![new](/api/v4/files/new-file)"));
        QCOMPARE(request.fileIds.size(), 2);
    }

    void priorityMetadataIsCanonical()
    {
        QVERIFY(PostPriority{}.metadata().isEmpty());
        QVERIFY((PostPriority{QStringLiteral("invalid"), true, true}.metadata().isEmpty()));
        const auto important = PostPriority{QStringLiteral("important"), true, true}
            .metadata().value(QStringLiteral("priority")).toObject();
        QCOMPARE(important.value(QStringLiteral("priority")).toString(), QStringLiteral("important"));
        QVERIFY(important.value(QStringLiteral("requested_ack")).toBool());
        QVERIFY(!important.contains(QStringLiteral("persistent_notifications")));
        const auto urgent = PostPriority{QStringLiteral("urgent"), false, true}
            .metadata().value(QStringLiteral("priority")).toObject();
        QCOMPARE(urgent.value(QStringLiteral("priority")).toString(), QStringLiteral("urgent"));
        QVERIFY(!urgent.value(QStringLiteral("requested_ack")).toBool());
        QVERIFY(urgent.value(QStringLiteral("persistent_notifications")).toBool());
    }

    void messageSubmissionSnapshotsQuoteAndMetadata()
    {
        Backend backend;
        backend.getStorage().addUser(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("quote-test-user")},
            {QStringLiteral("username"), QStringLiteral("quote-test-user")}}, true);
        BackendChannel channel(backend.getStorage(), channelJson());
        auto* quoted = channel.addPost(postJson(QStringLiteral("quoted"), 1000));
        QVERIFY(quoted);
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService outbox(backend.getStorage(), drafts);
        outbox.setBackend(&backend);
        auto metadata = PostPriority{QStringLiteral("important"), true, false}.metadata();
        const QString id = QStringLiteral("pending-quoted-metadata");
        QCOMPARE(outbox.enqueueMessage(channel, QStringLiteral("reply"), {}, {},
                                      quoted->id, id, metadata), id);
        const auto* pending = outbox.pendingPost(id);
        QVERIFY(pending);
        QCOMPARE(pending->metadata, metadata);
        QCOMPARE(pending->props.value(QString::fromLatin1(PostProps::ReplyToPostId)).toString(), quoted->id);
        QVERIFY(pending->wireMessage.startsWith(QLatin1Char('>')));
        QVERIFY(pending->wireMessage.endsWith(QStringLiteral("reply")));
        metadata = QJsonObject{};
        QCOMPARE(outbox.enqueueMessage(channel, QStringLiteral("changed"), {}, {}, {}, id, metadata), id);
        QVERIFY(!pending->metadata.isEmpty());
        QVERIFY(pending->wireMessage.endsWith(QStringLiteral("reply")));
        QVERIFY(outbox.cancel(id));
    }

    void generatedFilesSurviveHandoffAndAreRemovedOnDurableCancellation()
    {
        Backend backend;
        backend.getStorage().addUser(QJsonObject{
            {"id", "managed-file-user"}, {"username", "managed-file-user"}}, true);
        BackendChannel channel(backend.getStorage(), channelJson());
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService outbox(backend.getStorage(), drafts);
        outbox.setBackend(&backend);

        const QString managed = AttachmentUploadService::newClipboardFilePath();
        QVERIFY(AttachmentUploadService::isManagedLocalFile(managed));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString external = directory.filePath(QFileInfo(managed).fileName());
        QVERIFY(!AttachmentUploadService::isManagedLocalFile(external));
        for (const auto& path : {managed, external}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("image"), qint64(5));
        }

        QString importError;
        const QString imported = AttachmentUploadService::importLocalFile(external, importError);
        QVERIFY2(!imported.isEmpty(), qPrintable(importError));
        QVERIFY(AttachmentUploadService::isManagedLocalFile(imported));
        QCOMPARE(QFileInfo(imported).fileName(), QFileInfo(external).fileName());
        {
            QFile copy(imported);
            QVERIFY(copy.open(QIODevice::ReadOnly));
            QCOMPARE(copy.readAll(), QByteArray("image"));
        }
        QVERIFY(AttachmentUploadService::importLocalFile(external, importError, [] { return false; }).isEmpty());
        QVERIFY(!importError.isEmpty());
        const QString id = outbox.newPendingPostId();
        QVERIFY(!id.isEmpty());
        QVERIFY(id != outbox.newPendingPostId());
        QCOMPARE(id.section(':', -1).size(), 32);
        QCOMPARE(outbox.enqueueMessage(channel, QStringLiteral("image"),
            {{QString(), managed, QStringLiteral("file-1")},
             {QString(), external, QStringLiteral("file-2")},
             {QString(), imported, QStringLiteral("file-3")}}, {}, {}, id), id);
        QVERIFY(QFile::exists(managed));
        QVERIFY(QFile::exists(imported));
        QVERIFY(outbox.cancel(id));
        QVERIFY(!QFile::exists(managed));
        QVERIFY(!QFile::exists(imported));
        QVERIFY(QFile::exists(external));
    }

    void startupPruningPreservesEveryDurableReferenceAndUnknownFiles()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QDir root(temporary.path());
        QVERIFY(root.mkpath(QStringLiteral("drafts")));
        QVERIFY(root.mkpath(QStringLiteral("outbox")));
        QVERIFY(root.mkpath(QStringLiteral("clipboard-attachments")));
        QVERIFY(root.mkpath(QStringLiteral("voice-recordings")));
        const QString draftFile = root.filePath(QStringLiteral("clipboard-attachments/clipboard-image-11111111-1111-1111-1111-111111111111.png"));
        const QString pendingFile = root.filePath(QStringLiteral("voice-recordings/voice-22222222-2222-2222-2222-222222222222.ogg"));
        const QString orphan = root.filePath(QStringLiteral("clipboard-attachments/clipboard-image-33333333-3333-3333-3333-333333333333.png"));
        const QString recent = root.filePath(QStringLiteral("clipboard-attachments/clipboard-image-44444444-4444-4444-4444-444444444444.png"));
        const QString external = root.filePath(QStringLiteral("clipboard-attachments/user-document.png"));
        const QString importDir = QStringLiteral("imported-attachments/55555555-5555-5555-5555-555555555555");
        const QString importKeepDir = QStringLiteral("imported-attachments/66666666-6666-6666-6666-666666666666");
        QVERIFY(root.mkpath(importDir));
        QVERIFY(root.mkpath(importKeepDir));
        const QString importOrphan = root.filePath(importDir + QStringLiteral("/report.pdf"));
        const QString importReferenced = root.filePath(importKeepDir + QStringLiteral("/report.pdf"));
        const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-7);
        for (const auto& path : {draftFile, pendingFile, orphan, recent, external, importOrphan, importReferenced}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("x"), qint64(1));
            QVERIFY(file.flush());
            if (path != recent)
                QVERIFY(file.setFileTime(cutoff.addDays(-1), QFileDevice::FileModificationTime));
        }

        auto writeStore = [&](const QString& path, const QString& collection, const QString& reference) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QJsonObject record{{"attachment_paths", QJsonArray{reference}}};
            QVERIFY(file.write(QJsonDocument(QJsonObject{{"version", 2},
                {collection, QJsonArray{record}}}).toJson()) > 0);
        };
        writeStore(root.filePath(QStringLiteral("drafts/account-one.json")), QStringLiteral("drafts"), draftFile);
        writeStore(root.filePath(QStringLiteral("outbox/account-two.json")), QStringLiteral("posts"), pendingFile);
        writeStore(root.filePath(QStringLiteral("drafts/account-three.json")), QStringLiteral("drafts"), importReferenced);
        const QString broken = root.filePath(QStringLiteral("drafts/other-account.json"));
        {
            QFile file(broken);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("{broken") > 0);
        }
        QCOMPARE(AttachmentUploadService::pruneOrphanedLocalFiles(root.path(), root.path(), cutoff), 0);
        QVERIFY(QFile::exists(orphan));
        QVERIFY(QFile::remove(broken));
        QCOMPARE(AttachmentUploadService::pruneOrphanedLocalFiles(root.path(), root.path(), cutoff), 2);
        QVERIFY(!QFile::exists(orphan));
        QVERIFY(!QFile::exists(importOrphan));
        QVERIFY(QFile::exists(importReferenced));
        QVERIFY(QFile::exists(draftFile));
        QVERIFY(QFile::exists(pendingFile));
        QVERIFY(QFile::exists(recent));
        QVERIFY(QFile::exists(external));
    }

    void authoritativeRowsInsertBeforePendingTail()
    {
        Backend backend;
        backend.getStorage().addUser(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("me")},
                {QStringLiteral("username"), QStringLiteral("me")},
            },
            true);
        BackendChannel channel(backend.getStorage(), channelJson());

        FakePostSource raw(backend.getStorage());
        raw.appendCoarse(QStringLiteral("server-a"), 1000);

        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        OutboxPostSource source(
            raw, service, channel.id, QString(), &backend);

        QSignalSpy inserted(&source, &AbstractPostSource::itemsInserted);
        const QString pendingId = service.enqueue(
            channel,
            QStringLiteral("optimistic"),
            {},
            {},
            {},
            QStringLiteral("pending-1"));

        QCOMPARE(pendingId, QStringLiteral("pending-1"));
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.authoritativeItemCount(), 1);
        QVERIFY(source.isAuthoritativeRow(0));
        QVERIFY(!source.isAuthoritativeRow(1));
        QVERIFY(source.isPostPositionAuthoritative(QStringLiteral("server-a")));
        QCOMPARE(source.postIdAt(0), QStringLiteral("server-a"));
        QCOMPARE(source.postIdAt(1), pendingId);
        QVERIFY(source.isPendingIndex(1));
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(inserted.at(0).at(0).toInt(), 1);
        QCOMPARE(inserted.at(0).at(1).toInt(), 1);

        inserted.clear();
        raw.appendCoarse(QStringLiteral("server-b"), 2000);

        QCOMPARE(source.itemCount(), 3);
        QCOMPARE(source.postIdAt(0), QStringLiteral("server-a"));
        QCOMPARE(source.postIdAt(1), QStringLiteral("server-b"));
        QCOMPARE(source.postIdAt(2), pendingId);
        QVERIFY(source.isPendingIndex(2));

        // A coarse authoritative tail resize must become an exact insertion
        // immediately before the additive outbox tail.
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(inserted.at(0).at(0).toInt(), 1);
        QCOMPARE(inserted.at(0).at(1).toInt(), 1);

        QVERIFY(service.cancel(pendingId));
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.indexOfPost(pendingId), -1);
    }

    void sharedTimelineQueriesExcludeOptimisticRowsAndSparseBodies()
    {
        Backend backend;
        backend.getStorage().addUser(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("me-timeline-query")},
            {QStringLiteral("username"), QStringLiteral("me-timeline-query")}}, true);
        BackendChannel channel(backend.getStorage(), channelJson());
        FakePostSource raw(backend.getStorage());
        raw.appendCoarse(QStringLiteral("server-a"), 1000);
        raw.appendGap();
        raw.appendCoarse(QStringLiteral("server-z"), 2000);
        raw.appendCoarse(QStringLiteral("server-b"), 2000);
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        const QString pending = service.enqueue(channel, QStringLiteral("pending"), {}, {}, {},
                                                QStringLiteral("pending-timeline-query"));
        QVERIFY(!pending.isEmpty());
        OutboxPostSource source(raw, service, channel.id, QString());

        QCOMPARE(source.authoritativeItemCount(), 4);
        QCOMPARE(source.unreadCountAfter(10, QStringLiteral("server-a")), quint64(3));
        QCOMPARE(source.unreadCountAfter(10, pending), quint64(10));
        QCOMPARE(source.unreadCountAfter(10, QStringLiteral("server-b")), quint64(0));
        QCOMPARE(source.firstUnreadIndex(3, QStringLiteral("server-a"), {}), 1);
        QCOMPARE(source.firstUnreadIndex(3, {}, QStringLiteral("server-z")), 2);
        QCOMPARE(source.firstUnreadIndex(2, {}, pending), 2);
        QCOMPARE(source.firstUnreadIndex(0, {}, {}), -1);
        const QHash<QString, quint64> roots{{QStringLiteral("server-z"), 2000}};
        QCOMPARE(source.firstUnreadIndex(4, {}, {}, roots), 0);
        QCOMPARE(source.firstUnreadIndex(2, {}, {}, roots), 3);
        QCOMPARE(source.unreadCountAfter(4, {}, roots), quint64(3));
        QCOMPARE(source.unreadCountAfter(4, QStringLiteral("server-z"), roots), quint64(1));
        QVERIFY(!source.previousAvailablePost(2));
        QVERIFY(source.previousAvailablePost(3));
        QCOMPARE(source.previousAvailablePost(3)->id, QStringLiteral("server-z"));

        int index = -1;
        auto* newest = source.newestAuthoritativePost({0, 1, 2, 3, 4},
            [](int) { return true; }, index);
        QVERIFY(newest);
        QCOMPARE(newest->id, QStringLiteral("server-z"));
        QCOMPARE(index, 2);
        newest = source.newestAuthoritativePost({0, 1, 2, 3, 4},
            [](int row) { return row != 2; }, index);
        QVERIFY(newest);
        QCOMPARE(newest->id, QStringLiteral("server-b"));
        QCOMPARE(index, 3);
        QVERIFY(!source.newestAuthoritativePost({1, 4}, [](int) { return true; }, index));
        QCOMPARE(index, -1);

        const auto first = source.nextAvailableRun(0, 4);
        QCOMPARE(first.first, 0);
        QCOMPARE(first.second, 0);
        const auto rest = source.nextAvailableRun(1, 4, [](int row) { return row < 4; });
        QCOMPARE(rest.first, 2);
        QCOMPARE(rest.second, 3);
        const auto none = source.nextAvailableRun(0, 4, [](int) { return false; });
        QCOMPARE(none.first, -1);
        QVERIFY(service.cancel(pending));
    }

    void remapMovesPendingTailWithTheAuthoritativeCount()
    {
        Backend backend;
        backend.getStorage().addUser(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("me")},
            {QStringLiteral("username"), QStringLiteral("me")}
        }, true);
        BackendChannel channel(backend.getStorage(), channelJson());
        FakePostSource raw(backend.getStorage());
        raw.appendCoarse(QStringLiteral("server-a"), 1000);
        raw.appendCoarse(QStringLiteral("server-b"), 2000);
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        const QString pending = service.enqueue(channel, QStringLiteral("pending"), {}, {}, {},
                                                QStringLiteral("pending-remap"));
        OutboxPostSource source(raw, service, channel.id, QString());
        QSignalSpy inserted(&source, &AbstractPostSource::itemsInserted);
        QSignalSpy removed(&source, &AbstractPostSource::itemsRemoved);
        QSignalSpy layouts(&source, &AbstractPostSource::layoutChanged);
        raw.removeFirstByRemap();
        QCOMPARE(layouts.size(), 1);
        QCOMPARE(inserted.size(), 0);
        QCOMPARE(removed.size(), 0);
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.authoritativeItemCount(), 1);
        QCOMPARE(source.postIdAt(0), QStringLiteral("server-b"));
        QCOMPARE(source.postIdAt(1), pending);
        QCOMPARE(source.indexOfPost(pending), 1);
        QVERIFY(source.isPendingIndex(1));
        QVERIFY(service.cancel(pending));
    }

    void confirmationIsOneReplacementNotInsertRemoveOrLayout()
    {
        Backend backend;
        backend.getStorage().addUser(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("me-promote")},
                {QStringLiteral("username"), QStringLiteral("me-promote")},
            },
            true);
        BackendChannel channel(backend.getStorage(), channelJson());

        FakePostSource raw(backend.getStorage());
        raw.appendCoarse(QStringLiteral("server-a"), 1000);

        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        OutboxPostSource source(
            raw, service, channel.id, QString(), &backend);

        const QString pendingId = service.enqueue(
            channel, QStringLiteral("optimistic"), {}, {}, {},
            QStringLiteral("pending-promote"));
        QVERIFY(!pendingId.isEmpty());

        QSignalSpy inserted(&source, &AbstractPostSource::itemsInserted);
        QSignalSpy removed(&source, &AbstractPostSource::itemsRemoved);
        QSignalSpy layouts(&source, &AbstractPostSource::layoutChanged);
        QSignalSpy promoted(&source, &OutboxPostSource::pendingPromoted);
        QSignalSpy confirmed(&source, &OutboxPostSource::outgoingPostConfirmed);
        emit service.postConfirmed(QStringLiteral("other-pending"), QStringLiteral("other-post"));
        emit service.postConfirmed(pendingId, QString());
        QCOMPARE(confirmed.count(), 0);

        raw.appendCoarse(
            QStringLiteral("server-promote"), 2000, pendingId);
        QCOMPARE(inserted.count(), 0);

        BackendPost* authoritative = raw.postAt(raw.itemCount() - 1);
        QVERIFY(authoritative);
        emit backend.onNewPost(channel, *authoritative);

        QCOMPARE(confirmed.count(), 1);
        QCOMPARE(promoted.count(), 1);
        QCOMPARE(promoted.at(0).at(0).toInt(), 1);
        QCOMPARE(promoted.at(0).at(1).toString(), pendingId);
        QCOMPARE(promoted.at(0).at(2).toString(),
                 QStringLiteral("server-promote"));
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(removed.count(), 0);
        QCOMPARE(layouts.count(), 0);
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.postIdAt(1), QStringLiteral("server-promote"));

        QCoreApplication::processEvents();
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(removed.count(), 0);
        QCOMPARE(layouts.count(), 0);
    }

    void stopsAutomaticDeliveryAfterThreeAuthoritativeMessages()
    {
        Backend backend;
        backend.getStorage().addUser(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("me3")},
                {QStringLiteral("username"), QStringLiteral("me3")},
            },
            true);
        BackendChannel channel(backend.getStorage(), channelJson());

        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        service.setVisibilityPredicate(
            channel.id,
            QString(),
            [](const BackendPost& post) {
                return post.type != QStringLiteral("system_join_leave");
            });
        const QString pendingId = service.enqueue(
            channel, QStringLiteral("pending"), {}, {}, {},
            QStringLiteral("pending-cutoff"));
        QVERIFY(!pendingId.isEmpty());

        // Hidden join/part churn is outside the user's presented conversation
        // and must not consume the "three messages passed us" retry budget.
        QJsonObject hiddenJson = postJson(QStringLiteral("membership"), 999);
        hiddenJson.insert(QStringLiteral("type"), QStringLiteral("system_join_leave"));
        hiddenJson.insert(
            QStringLiteral("props"),
            QJsonObject {{QStringLiteral("username"), QStringLiteral("someone-else")}});
        BackendPost hidden(hiddenJson, backend.getStorage());
        emit backend.onNewPost(channel, hidden);
        const PendingPost* afterHidden = service.pendingPost(pendingId);
        QVERIFY(afterHidden);
        QCOMPARE(afterHidden->interveningPostCount, 0);

        for (int i = 0; i < PendingPostService::MaxInterveningPosts; ++i) {
            BackendPost remote(
                postJson(QStringLiteral("remote-%1").arg(i), 1000 + i),
                backend.getStorage());
            emit backend.onNewPost(channel, remote);
        }

        const PendingPost* pending = service.pendingPost(pendingId);
        QVERIFY(pending);
        QCOMPARE(pending->interveningPostCount,
                 PendingPostService::MaxInterveningPosts);
        QVERIFY(pending->state == PendingPostState::Failed);
        QVERIFY(pending->failureText.contains(QStringLiteral("Three")));

        QVERIFY(service.cancel(pendingId));
    }

    void confirmedOwnPostEchoDoesNotAdvanceNextPending()
    {
        Backend backend;
        backend.getStorage().addUser(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("me4")},
                {QStringLiteral("username"), QStringLiteral("me4")},
            },
            true);
        BackendChannel channel(backend.getStorage(), channelJson());

        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        const QString first = service.enqueue(
            channel, QStringLiteral("first"), {}, {}, {},
            QStringLiteral("pending-first"));
        const QString second = service.enqueue(
            channel, QStringLiteral("second"), {}, {}, {},
            QStringLiteral("pending-second"));
        QVERIFY(!first.isEmpty());
        QVERIFY(!second.isEmpty());

        QJsonObject confirmedJson =
            postJson(QStringLiteral("server-first"), 2000);
        confirmedJson.insert(
            QStringLiteral("pending_post_id"), first);
        confirmedJson.insert(
            QStringLiteral("user_id"), QStringLiteral("me4"));
        for (const auto& field : {QStringLiteral("user_id"), QStringLiteral("channel_id"),
                                  QStringLiteral("root_id"), QStringLiteral("pending_post_id")}) {
            auto foreign = confirmedJson;
            foreign.insert(field, QStringLiteral("foreign"));
            BackendPost mismatch(foreign, backend.getStorage());
            QVERIFY(!service.matchesConfirmation(first, mismatch));
            if (field == QStringLiteral("root_id")) emit backend.onNewPost(channel, mismatch);
            QVERIFY(service.pendingPost(first));
        }
        BackendPost confirmed(confirmedJson, backend.getStorage());

        // First delivery confirms/removes the FIFO head.
        emit backend.onNewPost(channel, confirmed);
        QVERIFY(!service.pendingPost(first));
        const PendingPost* next = service.pendingPost(second);
        QVERIFY(next);
        QCOMPARE(next->interveningPostCount, 0);

        // The same server post can be delivered again when HTTP ingestion wins
        // the race with the websocket echo. It must remain acknowledgement of
        // the previous local item, not consume the next item's retry budget.
        emit backend.onNewPost(channel, confirmed);
        next = service.pendingPost(second);
        QVERIFY(next);
        QCOMPARE(next->interveningPostCount, 0);

        QVERIFY(service.cancel(second));
    }

    void acceptsPreuploadedAttachmentOptimisticEntries()
    {
        Backend backend;
        backend.getStorage().addUser(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("me5")},
                {QStringLiteral("username"), QStringLiteral("me5")},
            },
            true);
        BackendChannel channel(backend.getStorage(), channelJson());

        PendingAttachment attachment;
        attachment.path = QStringLiteral("/tmp/example.png");
        attachment.fileId = QStringLiteral("file-id");

        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        const QString pendingId = service.enqueue(
            channel,
            QStringLiteral("text with upload"),
            {attachment},
            {},
            {},
            QStringLiteral("pending-attachment"));

        QCOMPARE(pendingId, QStringLiteral("pending-attachment"));
        const PendingPost* pending = service.pendingPost(pendingId);
        QVERIFY(pending);
        QCOMPARE(pending->attachments.size(), 1);
        QCOMPARE(pending->attachments.first().path,
                 QStringLiteral("/tmp/example.png"));
        QCOMPARE(pending->attachments.first().fileId,
                 QStringLiteral("file-id"));
        QVERIFY(pending->snapshot);
        QCOMPARE(pending->snapshot->files.size(), size_t(1));
        QCOMPARE(pending->snapshot->files.front().name, QStringLiteral("example.png"));
        QCOMPARE(pending->snapshot->files.front().mimeType, QStringLiteral("image/png"));
        QCOMPARE(pending->snapshot->files.front().id,
                 PendingPostService::attachmentPresentationId(*pending, 0));
        QVERIFY(pending->snapshot->files.front().id != attachment.fileId);

        QVERIFY(service.cancel(pendingId));
    }

    void multiplePendingRowsKeepFifoPresentationOrder()
    {
        Backend backend;
        backend.getStorage().addUser(
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("me2")},
                {QStringLiteral("username"), QStringLiteral("me2")},
            },
            true);
        BackendChannel channel(backend.getStorage(), channelJson());

        FakePostSource raw(backend.getStorage());
        DraftService drafts(backend.getStorage());
        drafts.setBackend(&backend);
        PendingPostService service(backend.getStorage(), drafts);
        service.setBackend(&backend);
        OutboxPostSource source(
            raw, service, channel.id, QString(), &backend);

        const QString first = service.enqueue(
            channel, QStringLiteral("one"), {}, {}, {},
            QStringLiteral("pending-a"));
        const QString second = service.enqueue(
            channel, QStringLiteral("two"), {}, {}, {},
            QStringLiteral("pending-b"));
        const QString third = service.enqueue(
            channel, QStringLiteral("three"), {}, {}, {},
            QStringLiteral("pending-c"));

        QCOMPARE(source.itemCount(), 3);
        QCOMPARE(source.postIdAt(0), first);
        QCOMPARE(source.postIdAt(1), second);
        QCOMPARE(source.postIdAt(2), third);

        raw.appendCoarse(QStringLiteral("remote"), 5000);
        QCOMPARE(source.postIdAt(0), QStringLiteral("remote"));
        QCOMPARE(source.postIdAt(1), first);
        QCOMPARE(source.postIdAt(2), second);
        QCOMPARE(source.postIdAt(3), third);

        service.cancel(first);
        QCOMPARE(source.postIdAt(1), second);
        QCOMPARE(source.postIdAt(2), third);

        QVERIFY(service.cancel(second));
        QVERIFY(service.cancel(third));
        QCOMPARE(source.itemCount(), 1);
    }
};

QTEST_GUILESS_MAIN(OutboxPostSourceTest)
#include "OutboxPostSourceTest.moc"
