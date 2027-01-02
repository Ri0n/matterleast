#include <QtTest>

#include <QJsonObject>

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/ChatLogWidget.h"
#include "channel-tree/FollowingNavigation.h"

using namespace Mattermost;

namespace {

QJsonObject postJson(const QString& id,
                     quint64 createAt,
                     const QString& rootId = QString())
{
    return QJsonObject {
        {QStringLiteral("id"), id},
        {QStringLiteral("channel_id"), QStringLiteral("channel")},
        {QStringLiteral("root_id"), rootId},
        {QStringLiteral("user_id"), QStringLiteral("user")},
        {QStringLiteral("message"), id},
        {QStringLiteral("create_at"), static_cast<double>(createAt)},
        {QStringLiteral("update_at"), static_cast<double>(createAt)},
    };
}

BackendChannel* makeChannel(Backend& backend)
{
    Storage& storage = backend.getStorage();
    storage.addUser(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("me")},
        {QStringLiteral("username"), QStringLiteral("me")},
    }, true);
    storage.addUser(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("user")},
        {QStringLiteral("username"), QStringLiteral("user")},
    });

    BackendTeam* team = storage.addTeam(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("team")},
        {QStringLiteral("name"), QStringLiteral("team")},
        {QStringLiteral("display_name"), QStringLiteral("Team")},
    });
    if (!team) {
        return nullptr;
    }

    return storage.addTeamChannel(*team, QJsonObject {
        {QStringLiteral("id"), QStringLiteral("channel")},
        {QStringLiteral("team_id"), QStringLiteral("team")},
        {QStringLiteral("type"), QStringLiteral("O")},
        {QStringLiteral("name"), QStringLiteral("channel")},
        {QStringLiteral("display_name"), QStringLiteral("Channel")},
        {QStringLiteral("last_post_at"), 400.0},
    });
}

BackendChannel* makeConversationChannel(Backend& backend, const QString& type)
{
    Storage& storage = backend.getStorage();
    storage.addUser(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("me")},
        {QStringLiteral("username"), QStringLiteral("me")},
    }, true);
    storage.addUser(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("user")},
        {QStringLiteral("username"), QStringLiteral("user")},
    });

    QJsonObject json {
        {QStringLiteral("id"), QStringLiteral("channel")},
        {QStringLiteral("type"), type},
        {QStringLiteral("name"), type == QStringLiteral("D")
            ? QStringLiteral("me__user") : QStringLiteral("group")},
        {QStringLiteral("display_name"), QStringLiteral("me, user")},
        {QStringLiteral("last_post_at"), 200.0},
        {QStringLiteral("last_root_post_at"), 100.0},
        {QStringLiteral("total_msg_count"), 2},
        {QStringLiteral("total_msg_count_root"), 1},
    };

    return type == QStringLiteral("D")
        ? storage.addDirectChannel(json)
        : storage.addGroupChannel(json);
}

// Exercise the actual ChatLog source binding without constructing a server
// session or unrelated post widgets. Availability is deliberately sparse.
class SparseFixtureSource : public AbstractPostSource
{
public:
    explicit SparseFixtureSource(int availableIndex) : availableIndex_(availableIndex) {}
    int itemCount() const override { return 4; }
    bool isAvailable(int index) const override { return index == availableIndex_; }
    BackendPost* postAt(int) const override { return nullptr; }
    QString postIdAt(int index) const override {
        return isAvailable(index) ? QString::number(index) : QString();
    }
    int indexOfPost(const QString& id) const override {
        return id == QString::number(availableIndex_) ? availableIndex_ : -1;
    }
    void requestRange(int first, int last, RequestReason, quint64) override {
        emit rangeRequestFinished(first, last);
    }
    void publishAvailability() { emit rangeAvailable(availableIndex_, availableIndex_); }
private:
    int availableIndex_;
};

class FixtureChatLog : public ChatLogWidget
{
protected:
    QWidget* createItemWidget(int) override
    {
        auto* widget = new QWidget;
        widget->setMinimumHeight(40);
        return widget;
    }
};

} // namespace

class ManualUnreadReadStateTest : public QObject
{
    Q_OBJECT

private slots:
    void estimatedPositionDoesNotCapUnreadSpan()
    {
        class Window : public SparseFixtureSource
        {
        public:
            Window() : SparseFixtureSource(3) {}
            int itemCount() const override { return count; }
            bool isPostPositionAuthoritative(const QString&) const override { return exact; }
            int count = 20;
            bool exact = false;
        } source;

        const auto id = QStringLiteral("3");
        for (int count : {20, 4, 20}) {
            source.count = count;
            QCOMPARE(source.unreadCountAfter(55, id), quint64(55));
            QCOMPARE(source.unreadCountAfter(55, id, {{QStringLiteral("read"), 100}}), quint64(54));
        }
        QCOMPARE(source.unreadCountAfter(39, id), quint64(39));
        source.exact = true;
        QCOMPARE(source.unreadCountAfter(39, id), quint64(16));
        source.count = 4;
        QCOMPARE(source.unreadCountAfter(39, id), quint64(0));
    }

    void provisionalWindowDeductsOnlyUnacknowledgedProgress()
    {
        SingleAccountTestSession fixture(QStringLiteral("partial-progress"));
        auto* channel = makeChannel(fixture.backend);
        QVERIFY(channel);
        class Window : public SparseFixtureSource
        {
        public:
            Window() : SparseFixtureSource(2) {}
            bool isPostPositionAuthoritative(const QString&) const override { return false; }
            bool isAvailable(int row) const override { return posts.value(row) != nullptr; }
            BackendPost* postAt(int row) const override { return posts.value(row); }
            QString postIdAt(int row) const override { return postAt(row) ? postAt(row)->id : QString(); }
            int indexOfPost(const QString& id) const override {
                for (int i = 0; i < posts.size(); ++i)
                    if (posts.at(i) && posts.at(i)->id == id) return i;
                return -1;
            }
            QVector<BackendPost*> posts;
        } source;
        for (int i = 1; i <= 3; ++i) {
            auto* post = channel->addPost(postJson(QString::number(i), 100 * i));
            QVERIFY(post);
            source.posts.append(post);
        }
        const auto cursor = QStringLiteral("3");
        QCOMPARE(source.unreadCountAfter(55, cursor, {}, 100), quint64(53));
        QCOMPARE(source.unreadCountAfter(54, cursor, {}, 200), quint64(53));
        QCOMPARE(source.unreadCountAfter(55, cursor, {{QStringLiteral("2"), 200}}, 100), quint64(53));
        source.posts[1] = nullptr;
        QCOMPARE(source.unreadCountAfter(55, cursor, {}, 50), quint64(54));
    }

    void activityChannelRejectsStaleUnreadResponseWithoutFollowingEntry()
    {
        const auto id = QStringLiteral("target");
        QVERIFY(isStaleChannelUnreadTarget(3000, 100, nullptr, id));
        QVERIFY(isStaleChannelUnreadTarget(3000, 3000, nullptr, id));
        QVERIFY(!isStaleChannelUnreadTarget(3000, 3001, nullptr, id));
        QVERIFY(!isStaleChannelUnreadTarget(99, 100, nullptr, id));
    }

    void chatRetainsRecentRowsAndEvictsDistantOnes()
    {
        struct FullSource : SparseFixtureSource {
            FullSource() : SparseFixtureSource(0) {}
            int itemCount() const override { return 240; }
            bool isAvailable(int i) const override { return i >= 0 && i < itemCount(); }
            int indexOfPost(const QString& id) const override {
                bool ok = false;
                const int i = id.toInt(&ok);
                return ok && isAvailable(i) ? i : -1;
            }
        } source;
        FixtureChatLog log;
        log.resize(420, 300);
        log.setSource(&source);
        log.show();
        QCOMPARE(log.materializationLimit(), 128);
        log.scrollToIndex(0, LongListWidget::Alignment::Top);
        QTRY_VERIFY(log.itemWidget(0));
        QPointer<QWidget> first(log.itemWidget(0));
        for (int i = 5; i < source.itemCount(); i += 5) {
            log.scrollToIndex(i, LongListWidget::Alignment::Top);
            QCoreApplication::processEvents();
            QTRY_VERIFY(log.itemWidget(i));
            QVERIFY(log.materializedCount() <= log.materializationLimit());
        }
        QTRY_VERIFY(first.isNull());
        QVERIFY(log.isItemAvailable(0));
        QPointer<QWidget> recent(log.itemWidget(150));
        QVERIFY(recent);
        log.scrollToIndex(150, LongListWidget::Alignment::Top);
        QCoreApplication::processEvents();
        QVERIFY(recent && recent.data() == log.itemWidget(150));
        log.scrollToIndex(0, LongListWidget::Alignment::Top);
        QTRY_VERIFY(log.itemWidget(0));
    }

    void equalCardinalitySourceReplacementDiscardsOldAvailabilityAndWidgets()
    {
        SparseFixtureSource first(0);
        SparseFixtureSource second(2);
        FixtureChatLog log;
        log.resize(500, 600);
        log.setSource(&first);
        log.show();
        QTRY_VERIFY(log.itemWidget(0));
        QVERIFY(log.isItemAvailable(0));
        QCOMPARE(log.materializedCount(), 1);

        log.setSource(&second);
        QCOMPARE(log.itemCount(), 4);
        QVERIFY(!log.isItemAvailable(0));
        QVERIFY(!log.itemWidget(0));
        QTRY_VERIFY(log.itemWidget(2));
        QCOMPARE(log.materializedCount(), 1);
        first.publishAvailability();
        QVERIFY(!log.isItemAvailable(0));
        auto* retained = log.itemWidget(2);
        QVERIFY(retained);
        log.setSource(&second); // Reattachment of the same source is a no-op.
        QCOMPARE(log.itemWidget(2), retained);
        log.setSource(nullptr);
        QCOMPARE(log.itemCount(), 0);
        QCOMPARE(log.materializedCount(), 0);
    }

    void channelManualUnreadIsConsumedByReadThroughAtEnd()
    {
        SingleAccountTestSession fixture(QStringLiteral("manual-read"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);

        BackendPost* first = channel->addPost(postJson(QStringLiteral("post-1"), 100));
        BackendPost* second = channel->addPost(postJson(QStringLiteral("post-2"), 200));
        BackendPost* last = channel->addPost(postJson(QStringLiteral("post-3"), 300));
        QVERIFY(first);
        QVERIFY(second);
        QVERIFY(last);

        auto& model = account.following();
        model.markPostUnread(channel->id, QString(), first->id, first->create_at);

        const FollowingModel::Entry* marked = model.findEntry(channel->id);
        QVERIFY(marked);
        QCOMPARE(marked->resumeState, FollowingModel::ResumeState::FirstUnread);
        QCOMPARE(marked->firstUnreadPostId, first->id);
        QVERIFY(marked->requiresAttention());

        // ChatLogWidget releases its manual-unread visibility gate with the
        // newest lower edge actually observed while the marker was away. Once
        // that high-water reaches the channel end, the local manual projection
        // must disappear rather than pinning Attention on the marked post.
        model.observeVisiblePost(account.conversations(),
            *channel, {}, *last, true, true);
        QVERIFY(!model.findEntry(channel->id));
    }

    void threadManualUnreadAdvancesPastTheMarker()
    {
        SingleAccountTestSession fixture(QStringLiteral("manual-read"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);

        BackendPost* root = channel->addPost(postJson(QStringLiteral("root"), 100));
        BackendPost* firstReply = channel->addPost(
            postJson(QStringLiteral("reply-1"), 200, root->id));
        BackendPost* secondReply = channel->addPost(
            postJson(QStringLiteral("reply-2"), 300, root->id));
        QVERIFY(root);
        QVERIFY(firstReply);
        QVERIFY(secondReply);

        auto& model = account.following();
        model.markPostUnread(channel->id, root->id,
                             firstReply->id, firstReply->create_at);

        model.observeVisiblePost(account.conversations(),
            *channel, root->id, *firstReply, false, true);
        const FollowingModel::Entry* afterMarker = model.findEntry(channel->id, root->id);
        QVERIFY(afterMarker);
        QCOMPARE(afterMarker->readThroughPostId, firstReply->id);
        QCOMPARE(afterMarker->resumeState, FollowingModel::ResumeState::FirstUnread);
        QCOMPARE(afterMarker->firstUnreadPostId, secondReply->id);

        // A provisional tail must not acknowledge a thread at end.
        model.observeVisiblePost(account.conversations(),
            *channel, root->id, *secondReply, true, false);
        const auto* provisional = model.findEntry(channel->id, root->id);
        QVERIFY(provisional);
        QCOMPARE(provisional->resumeState, FollowingModel::ResumeState::Unknown);
        model.observeVisiblePost(account.conversations(),
            *channel, root->id, *secondReply, true, true);
        const FollowingModel::Entry* atEnd = model.findEntry(channel->id, root->id);
        QVERIFY(atEnd);
        QCOMPARE(atEnd->readThroughPostId, secondReply->id);
        QCOMPARE(atEnd->resumeState, FollowingModel::ResumeState::AtEnd);
        QVERIFY(atEnd->firstUnreadPostId.isEmpty());
    }
    void dmGmRootReadLeavesHiddenThreadUnread_data()
    {
        QTest::addColumn<QString>("channelType");
        QTest::newRow("direct") << QStringLiteral("D");
        QTest::newRow("group") << QStringLiteral("G");
    }

    void dmGmRootReadLeavesHiddenThreadUnread()
    {
        QFETCH(QString, channelType);

        SingleAccountTestSession fixture(QStringLiteral("manual-read"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel* channel = makeConversationChannel(backend, channelType);
        QVERIFY(channel);
        QCOMPARE(channel->last_root_post_at, uint64_t(100));
        QCOMPARE(channel->last_post_at, uint64_t(200));

        BackendPost* root = channel->addPost(postJson(QStringLiteral("root"), 100));
        BackendPost* reply = channel->addPost(
            postJson(QStringLiteral("reply"), 200, root->id));
        QVERIFY(root);
        QVERIFY(reply);

        auto& model = account.following();
        model.markPostUnread(channel->id, QString(), root->id, root->create_at);
        model.markPostUnread(channel->id, root->id, reply->id, reply->create_at);

        const FollowingModel::Entry* parentBefore = model.findEntry(channel->id);
        const FollowingModel::Entry* threadBefore = model.findEntry(channel->id, root->id);
        QVERIFY(parentBefore);
        QVERIFY(parentBefore->requiresAttention());
        QVERIFY(threadBefore);
        QVERIFY(threadBefore->requiresAttention());

        // This is the DM/GM regression: the root source is fully consumed
        // at last_root_post_at, while a newer reply exists only in the
        // collapsed thread. Parent Attention must disappear, but the
        // thread's unread state must remain intact.
        model.observeReadThrough(channel->id, QString(), *root, true, true);

        QVERIFY(!model.findEntry(channel->id));
        const FollowingModel::Entry* threadAfter =
            model.findEntry(channel->id, root->id);
        QVERIFY(threadAfter);
        QVERIFY(threadAfter->requiresAttention());
        QCOMPARE(threadAfter->resumeState, FollowingModel::ResumeState::FirstUnread);
        QCOMPARE(threadAfter->firstUnreadPostId, reply->id);
    }

};

QTEST_MAIN(ManualUnreadReadStateTest)
#include "ManualUnreadReadStateTest.moc"
