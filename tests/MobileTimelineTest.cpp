// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include <QtTest>
#include <QSignalSpy>
#include <QJsonArray>
#include <memory>
#include <vector>
#include <cmath>

#include "backend/Storage.h"
#include "backend/types/BackendPost.h"
#include "chat-area/TimelineModel.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "chat-area/QuotedReplyFormat.h"
#include "backend/PostProps.h"
#include "backend/LoginHintProbe.h"
#include "backend/PlainTextAttachment.h"
#include <QTemporaryDir>

using namespace Mattermost;

namespace {

class Source final : public AbstractPostSource
{
public:
    Source(Storage& storage, int count, bool respond = true)
        : storage_(storage), bodies_(count), respond_(respond) {}
    int itemCount() const override { return int(bodies_.size()); }
    bool isAvailable(int index) const override
    {
        return index >= 0 && index < itemCount() && bool(bodies_[index]);
    }
    mutable int bodyReads = 0;
    BackendPost* postAt(int index) const override
    {
        ++bodyReads;
        return isAvailable(index) ? bodies_[index].get() : nullptr;
    }
    QString postIdAt(int index) const override
    {
        return index >= 0 && index < itemCount() ? QString::number(index) : QString();
    }
    int indexOfPost(const QString& id) const override
    {
        bool ok = false;
        const int index = id.toInt(&ok);
        return ok && index >= 0 && index < itemCount() ? index : -1;
    }
    QString provisionalId;
    bool isPostPositionAuthoritative(const QString& id) const override
    {
        return id != provisionalId && AbstractPostSource::isPostPositionAuthoritative(id);
    }
    struct Request {
        int first, last;
        RequestReason reason;
        quint64 generation;
    };
    QVector<Request> held;
    bool holdRequests = false;
    void requestRange(int first, int last, RequestReason reason, quint64 generation) override
    {
        ++requests;
        requestedFirst = first;
        requestedLast = last;
        if (holdRequests) {
            held.append({first, last, reason, generation});
            return;
        }
        finish(first, last, respond_);
    }
    void finish(int first, int last, bool available)
    {
        if (available) {
            for (int index = first; index <= last; ++index) {
                if (!isAvailable(index))
                    bodies_[index] = std::make_shared<BackendPost>(QJsonObject{
                        {"id", postIdAt(index)}, {"channel_id", "channel"},
                        {"user_id", "other"}, {"message", postIdAt(index)},
                        {"create_at", 1000 + index}, {"metadata", metadata}}, storage_);
            }
            emit rangeAvailable(first, last);
        }
        emit rangeRequestFinished(first, last);
    }
    void append()
    {
        const int old = itemCount();
        bodies_.push_back(nullptr);
        emit itemsInserted(old, 1);
    }
    bool earlierAvailable = false;
    int earlierRequests = 0;
    bool canRequestBeforeFirst() const override { return earlierAvailable; }
    void requestBeforeFirst(RequestReason, quint64) override
    {
        ++earlierRequests;
        emit beforeFirstRequestFinished();
    }
    QJsonObject metadata;
    int requests = 0;
    int requestedFirst = -1;
    int requestedLast = -1;

private:
    Storage& storage_;
    std::vector<std::shared_ptr<BackendPost>> bodies_;
    bool respond_;
};

} // namespace

class MobileTimelineTest final : public QObject
{
    Q_OBJECT
private slots:
    void removingAttachmentPreservesInlineImageIdentity()
    {
        using namespace LocalAttachmentMarkdown;
        const QString first = image(QStringLiteral("first"), QStringLiteral("abc"), 0);
        const QString second = image(QStringLiteral("second"), QStringLiteral("def"), 1);
        const QString third = image(QStringLiteral("third"), QStringLiteral("123"), 2);
        const QString source = first + QStringLiteral(" text ") + second + third + second;
        const auto edited = removeAttachmentAt(source, 1);
        QCOMPARE(edited, first + QStringLiteral(" text ")
            + image(QStringLiteral("third"), QStringLiteral("123"), 1));
        QString delivered, error;
        QVERIFY(resolveForDelivery(edited, {QStringLiteral("one"), QStringLiteral("three")}, delivered, error));
        QVERIFY(delivered.contains(QStringLiteral("/api/v4/files/one")));
        QVERIFY(delivered.contains(QStringLiteral("/api/v4/files/three")));
        QVERIFY(!delivered.contains(QStringLiteral("second")));
    }

    void ktalkMeetingPayload()
    {
        Storage storage;
        const auto payload = [&](const QString& type, const QString& url, bool deleted = false, const QString& root = {}) {
            BackendPost post(QJsonObject{{"id", "meeting"}, {"channel_id", "channel"},
                {"user_id", "other"}, {"type", type}, {"root_id", root}, {"delete_at", deleted ? 123 : 0},
                {"props", QJsonObject{{"meeting_link", url}, {"meeting_topic", "Topic"},
                    {"meeting_id", "1234"}, {"meeting_personal", true}}}}, storage);
            return TimelineModel::postPayload(post).value("ktalk").toMap();
        };
        const auto meeting = payload(QStringLiteral("custom_ktalk_meeting"), QStringLiteral("https://example.invalid/meeting"));
        QCOMPARE(meeting.value("link").toString(), QStringLiteral("https://example.invalid/meeting"));
        QCOMPARE(meeting.value("topic").toString(), QStringLiteral("Topic"));
        QCOMPARE(meeting.value("id").toString(), QStringLiteral("1234"));
        QVERIFY(meeting.value("personal").toBool());
        QCOMPARE(payload(QStringLiteral("custom_ktalk_meeting"), QStringLiteral("https://example.invalid/meeting"),
                         false, QStringLiteral("thread")), meeting);
        QVERIFY(payload(QStringLiteral(""), QStringLiteral("https://example.invalid/meeting")).isEmpty());
        QVERIFY(payload(QStringLiteral("custom_ktalk_meeting"), QStringLiteral("file:///tmp/meeting")).isEmpty());
        QVERIFY(payload(QStringLiteral("custom_ktalk_meeting"), QStringLiteral("https://example.invalid/meeting"), true).isEmpty());
    }

    void reactionPayloadKeepsWireIdentity()
    {
        Storage storage;
        BackendPost post(QJsonObject{{"id", "reaction-post"}, {"channel_id", "channel"},
            {"user_id", "author"}, {"message", "hello"}}, storage);
        post.addReaction(QStringLiteral("me"), QStringLiteral("+1"));
        post.addReaction(QStringLiteral("other"), QStringLiteral("+1"));
        post.addReaction(QStringLiteral("other"), QStringLiteral("custom_name"));
        const auto reactions = TimelineModel::postPayload(post, QStringLiteral("me")).value("reactions").toList();
        QCOMPARE(reactions.size(), 2);
        QCOMPARE(reactions.at(0).toMap().value("name").toString(), QStringLiteral("+1"));
        QCOMPARE(reactions.at(0).toMap().value("count").toInt(), 2);
        QVERIFY(reactions.at(0).toMap().value("mine").toBool());
        QCOMPARE(reactions.at(1).toMap().value("name").toString(), QStringLiteral("custom_name"));
        QVERIFY(!reactions.at(1).toMap().value("mine").toBool());
    }

    void loginHintsFollowServerCapabilities()
    {
        QCOMPARE(LoginHintProbe::hint(QJsonObject{{"EnableSignInWithEmail", "true"}, {"EnableSignInWithUsername", false}}), QStringLiteral("Email"));
        QCOMPARE(LoginHintProbe::hint(QJsonObject{{"EnableSignInWithUsername", true}, {"EnableSignInWithEmail", false}}), QStringLiteral("Username"));
        QCOMPARE(LoginHintProbe::hint(QJsonObject{}), LoginHintProbe::genericHint());
    }

    void plaintextAttachmentRejectsBinary()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("sample.log"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("one\ntwo") > 0);
        file.close();
        const auto result = plainTextAttachment(path, QStringLiteral("application/octet-stream"));
        QVERIFY(result.has_value());
        QCOMPARE(*result, QStringLiteral("one\ntwo"));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(file.write("x\0y", 3), qint64(3));
        file.close();
        QVERIFY(!plainTextAttachment(path, QStringLiteral("text/plain")));
    }

    void hiddenThreadReplyRetainsReactions()
    {
        Storage storage;
        BackendPost reply(QJsonObject{{"id", "reply"}, {"channel_id", "channel"},
            {"user_id", "author"}, {"root_id", "root"}, {"message", "hello"}}, storage);
        reply.hidden = true;
        reply.addReaction(QStringLiteral("me"), QStringLiteral("+1"));
        const auto payload = TimelineModel::postPayload(reply, QStringLiteral("me"), &storage);
        QVERIFY(payload.value("reactionAvailable").toBool());
        QVERIFY(!payload.value("threadAvailable").toBool());
        const auto reactions = payload.value("reactions").toList();
        QCOMPARE(reactions.size(), 1);
        QVERIFY(reactions.first().toMap().value("mine").toBool());
        QCOMPARE(reactions.first().toMap().value("readers").toStringList().size(), 1);
    }

    void structuredPreviewsRespectAuthorizedMetadata()
    {
        Storage storage;
        const auto body = QuotedReplyFormat::buildFallback(QStringLiteral("quote"), QStringLiteral("Alice"),
            QStringLiteral("quoted"), false) + QStringLiteral("answer");
        const auto embeds = QJsonArray{
            QJsonObject{{"type", "permalink"}, {"data", QJsonObject{{"post_id", "withheld"}}}},
            QJsonObject{{"type", "permalink"}, {"data", QJsonObject{{"post_id", "allowed"},
                {"post", QJsonObject{{"id", "allowed"}, {"message", "preview"}}}}}}
        };
        BackendPost post(QJsonObject{{"id", "reply"}, {"channel_id", "channel"}, {"user_id", "author"},
            {"message", body}, {"props", QJsonObject{{QString::fromLatin1(PostProps::ReplyToPostId), "quote"}}},
            {"metadata", QJsonObject{{"embeds", embeds}}}}, storage);
        const auto payload = TimelineModel::postPayload(post);
        QCOMPARE(payload.value("message").toString(), QStringLiteral("answer"));
        QCOMPARE(payload.value("quote").toMap().value("text").toString(), QStringLiteral("quoted"));
        const auto previews = payload.value("previews").toList();
        QCOMPARE(previews.size(), 1);
        QCOMPARE(previews.first().toMap().value("id").toString(), QStringLiteral("allowed"));
    }

    void filePayloadPreservesAudioAndBinaryAttachments()
    {
        Storage storage;
        BackendPost post(QJsonObject{{"id", "files"}, {"channel_id", "channel"},
            {"user_id", "author"}, {"message", ""},
            {"metadata", QJsonObject{{"files", QJsonArray{
                QJsonObject{{"id", "audio"}, {"name", "voice.m4a"}, {"mime_type", "audio/mp4"}, {"size", 1234}},
                QJsonObject{{"id", "doc"}, {"name", "report.pdf"}, {"mime_type", "application/pdf"}, {"size", 4567}}
            }}}}}, storage);
        const auto payload = TimelineModel::postPayload(post);
        const auto files = payload.value("attachments").toList();
        QCOMPARE(files.size(), 2);
        QVERIFY(payload.value("message").toString().isEmpty());
        QVERIFY(files.at(0).toMap().value("audio").toBool());
        QCOMPARE(files.at(1).toMap().value("id").toString(), QStringLiteral("doc"));
        QCOMPARE(files.at(1).toMap().value("size").toULongLong(), qulonglong(4567));
    }

    void mixedMediaKeepsOrder()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1);
        source->metadata.insert("files", QJsonArray{
            QJsonObject{{"id", "first"}, {"name", "one.png"}, {"mime_type", "image/png"},
                        {"width", 640}, {"height", 480}},
            QJsonObject{{"id", "video"}, {"name", "two.mp4"}, {"mime_type", "video/mp4"}},
            QJsonObject{{"id", "third"}, {"name", "three.svg"}, {"mime_type", "image/svg+xml"}},
            QJsonObject{{"id", "other"}, {"name", "notes.txt"}, {"mime_type", "text/plain"}}
        });
        model.setSource(source);
        model.setViewport(0, 640, 360);
        QTRY_COMPARE(model.rowCount(), 1);
        const auto payload = model.data(model.index(0, 0), TimelineModel::PayloadRole).toMap();
        const auto media = payload.value("media").toList();
        QCOMPARE(media.size(), 3);
        QCOMPARE(media[0].toMap().value("id").toString(), QStringLiteral("first"));
        QCOMPARE(media[0].toMap().value("width").toInt(), 640);
        QVERIFY(media[0].toMap().value("allowOriginal").toBool());
        QCOMPARE(media[1].toMap().value("id").toString(), QStringLiteral("video"));
        QVERIFY(media[1].toMap().value("video").toBool());
        QVERIFY(!media[2].toMap().value("allowOriginal").toBool());
        QCOMPARE(payload.value("message").toString(), QStringLiteral("0"));
        const auto files = payload.value("attachments").toList();
        QCOMPARE(files.size(), 1);
        QCOMPARE(files.first().toMap().value("id").toString(), QStringLiteral("other"));
    }

    void authorCustomStatusUpdatesResidentPayload()
    {
        Storage storage;
        auto* author = storage.addUser({{"id", "other"}, {"username", "user-a"}});
        QVERIFY(author);
        author->props.customStatus.emoji = QStringLiteral(":coffee:");
        author->props.customStatus.text = QStringLiteral("Status A");
        author->props.customStatus.expiresAt = QStringLiteral("0001-01-01T00:00:00Z");
        TimelineModel model;
        model.setSource(new Source(storage, 2), nullptr, {}, &storage);
        model.setViewport(0, 640, 360);
        QTRY_COMPARE(model.rowCount(), 2);
        const auto payload = [&](int row) {
            return model.data(model.index(row), VirtualListModel::PayloadRole).toMap();
        };
        QCOMPARE(payload(0).value("authorStatusName").toString(), QStringLiteral("coffee"));
        QCOMPARE(payload(1).value("authorStatusText").toString(), QStringLiteral("Status A"));
        const auto key = model.data(model.index(0), VirtualListModel::KeyRole);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);

        author->props.customStatus.emoji = QStringLiteral("wave");
        author->props.customStatus.text = QStringLiteral("Status B");
        emit author->onCustomStatusChanged();
        QTRY_COMPARE(payload(0).value("authorStatusName").toString(), QStringLiteral("wave"));
        QTRY_COMPARE(payload(1).value("authorStatusText").toString(), QStringLiteral("Status B"));
        author->props.customStatus.expiresAt = QStringLiteral("2000-01-01T00:00:00Z");
        emit author->onCustomStatusChanged();
        QTRY_VERIFY(payload(0).value("authorStatusName").toString().isEmpty());
        QVERIFY(payload(1).value("authorStatusText").toString().isEmpty());
        QCOMPARE(model.data(model.index(0), VirtualListModel::KeyRole), key);
        QCOMPARE(reset.count(), 0);
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(removed.count(), 0);
    }

    void delayedRowGrowthFollowsLastMotion()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 100));
        model.setViewport(0, 400, 360);
        model.updateMotion(-500, 1500);
        model.setViewport(40 * 82, 400, 360);
        QTRY_VERIFY(model.rowCount() > 0);
        model.updateMotion(0, 1500);
        // Row 44 intersects the lower edge. Its bottom must stay put.
        model.measure(QStringLiteral("44"), 182, 360);
        QCOMPARE(model.viewportOffset(), qreal(40 * 82 + 100));
        model.updateMotion(500, 1500);
        model.setViewport(model.viewportOffset() + 20, 400, 360);
        model.measure(QStringLiteral("44"), 282, 360);
        QCOMPARE(model.viewportOffset(), qreal(40 * 82 + 120));
    }

    void selectionSweepUsesMeasuredResidentIdentity()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 10));
        model.setViewport(0, 640, 360);
        QTRY_VERIFY(model.rowCount() > 0);
        // Estimated slots are not selectable until a real delegate reports.
        QVERIFY(model.residentPostKeysBetween(0, model.extent()).isEmpty());
        for (int row = 0; row < model.rowCount(); ++row) {
            const auto key = model.data(model.index(row), VirtualListModel::KeyRole).toString();
            model.measure(key, 82, 360);
        }
        const auto first = model.data(model.index(0), VirtualListModel::TopRole).toReal();
        const auto key = model.data(model.index(0), VirtualListModel::KeyRole).toString();
        QCOMPARE(model.residentPostKeysBetween(first + 5, first + 5), QStringList{key});
        const auto next = model.data(model.index(1), VirtualListModel::KeyRole).toString();
        QCOMPARE(model.residentPostKeysBetween(first + 5, first + 90), (QStringList{key, next}));
        QCOMPARE(model.residentPostKeysBetween(first + 90, first + 5), (QStringList{key, next}));
    }

    void randomThumbSeekSupersedesOutstandingDemand()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 10000);
        source->holdRequests = true;
        model.setSource(source);
        model.setViewport(0, 400, 360);
        QTRY_COMPARE(source->held.size(), 1);
        const auto tail = source->held.takeFirst();
        QCOMPARE(tail.reason, AbstractPostSource::RequestReason::Scroll);

        model.beginThumbDrag();
        model.setViewport(2000 * 82, 400, 360);
        QCoreApplication::processEvents();
        QCOMPARE(source->held.size(), 0);
        model.endThumbDrag(2000 * 82);
        QTRY_COMPARE(source->held.size(), 1);
        const auto first = source->held.takeFirst();
        QCOMPARE(first.reason, AbstractPostSource::RequestReason::Seek);
        QVERIFY(first.generation > 0);

        model.beginThumbDrag();
        model.setViewport(7000 * 82, 400, 360);
        model.endThumbDrag(7000 * 82);
        QTRY_COMPARE(source->held.size(), 1);
        const auto second = source->held.takeFirst();
        QCOMPARE(second.reason, AbstractPostSource::RequestReason::Seek);
        QVERIFY(second.generation > first.generation);
        const auto currentOffset = model.viewportOffset();
        emit source->seekTargetResolved(100, first.generation);
        QCOMPARE(model.viewportOffset(), currentOffset);
        source->finish(tail.first, tail.last, true);
        source->finish(first.first, first.last, true);
        QCoreApplication::processEvents();
        QCOMPARE(model.viewportOffset(), currentOffset);

        // A current source resolution can move the estimated target; reflow
        // then keeps that target centered rather than the old pixel offset.
        const int resolved = (second.first + second.last) / 2;
        emit source->seekTargetResolved(resolved, second.generation);
        source->finish(second.first, second.last, true);
        const auto targetResident = [&model, resolved] {
            for (int i = 0; i < model.rowCount(); ++i)
                if (model.index(i, 0).data(TimelineModel::KeyRole).toString() == QString::number(resolved))
                    return true;
            return false;
        };
        QTRY_VERIFY(targetResident());
        QTRY_VERIFY(std::abs(model.viewportOffset() - (resolved * 82 + 41 - 200)) <= 1);
        model.measure(QString::number(resolved), 182, 360);
        QCOMPARE(model.viewportOffset(), qreal(resolved * 82 + 91 - 200));
        model.cancelSeek();
        const auto afterCancel = model.viewportOffset();
        emit source->seekTargetResolved(100, second.generation);
        QCOMPARE(model.viewportOffset(), afterCancel);
        QVERIFY(model.rowCount() <= 96);
    }

    void shortScrollReusesResidentPayloads()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 10000);
        source->finish(4900, 5100, true);
        model.setSource(source);
        model.setViewport(0, 410, 360);
        const auto scrollTo = [&](int row) { model.setViewport(row * 82, 410, 360); };
        scrollTo(5000);
        QTRY_VERIFY(model.rowCount() > 0);
        // Warm both sides, then reverse repeatedly within the retained window.
        scrollTo(4970);
        QCoreApplication::processEvents();
        scrollTo(4990);
        QCoreApplication::processEvents();
        const int resident = model.rowCount();
        QVERIFY(resident > 30);
        source->bodyReads = 0;
        for (int row : {4991, 4990, 4991, 4990}) {
            scrollTo(row);
            QCoreApplication::processEvents();
            QCOMPARE(model.rowCount(), resident);
            QCOMPARE(source->bodyReads, 0);
        }

        // A coalesced change must invalidate the retained map in either order.
        const auto key = QStringLiteral("4990");
        int row = 0;
        while (row < resident && model.index(row).data(TimelineModel::KeyRole).toString() != key)
            ++row;
        QVERIFY(row < resident);
        const auto message = [&] {
            return model.index(row).data(TimelineModel::PayloadRole).toMap().value("message").toString();
        };
        scrollTo(4991);
        source->postAt(4990)->message = QStringLiteral("Edit A");
        emit source->rangeAvailable(4990, 4990);
        QTRY_COMPARE(message(), QStringLiteral("Edit A"));
        source->postAt(4990)->message = QStringLiteral("Edit B");
        model.contentChanged();
        scrollTo(4990);
        QTRY_COMPARE(message(), QStringLiteral("Edit B"));
    }

    void boundedTailAndStickyMeasurement()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 10000);
        QSignalSpy offset(&model, &TimelineModel::offsetRequested);
        model.setSource(source);
        model.setViewport(0, 640, 360);
        QTRY_VERIFY(model.rowCount() > 0);
        QVERIFY(model.rowCount() <= 96);
        QVERIFY(source->requestedFirst > 9900);
        QCOMPARE(source->requestedLast, 9999);
        const auto last = model.index(model.rowCount() - 1, 0);
        QCOMPARE(model.data(last, TimelineModel::KeyRole).toString(), QStringLiteral("9999"));
        const auto payload = model.data(last, TimelineModel::PayloadRole).toMap();
        QVERIFY(payload.value(QStringLiteral("threadAvailable")).toBool());
        QCOMPARE(payload.value(QStringLiteral("replyCount")).toInt(), 0);
        model.measure(QStringLiteral("9999"), 180, 360);
        QCOMPARE(offset.last().at(0).toReal(), model.extent() - 640);
        source->append();
        QTRY_COMPARE(model.data(model.index(model.rowCount()-1, 0),
                                TimelineModel::KeyRole).toString(), QStringLiteral("10000"));
        QCOMPARE(offset.last().at(0).toReal(), model.extent() - 640);
        model.setSource(nullptr);
        QCOMPARE(model.rowCount(), 0);
        QCOMPARE(model.extent(), qreal(0));
    }

    void readRootDoesNotShiftEarlierUnreadRows()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1000);
        model.setSource(source);
        model.setViewport(0, 410, 360);
        model.setUnreadState(10, {}, {}, {{QStringLiteral("995"), 1995}});
        QCOMPARE(model.unreadCount(), quint64(9));
        model.jumpToUnreadOrEnd();
        QCOMPARE(model.viewportOffset(), qreal(990 * 82));
        // The source can finish before the queued refresh creates either
        // delegate. measure() ignores keys outside the resident projection.
        const auto residentAt = [&model](int post, qreal top) {
            for (int i = 0; i < model.rowCount(); ++i) {
                const auto row = model.index(i, 0);
                if (row.data(TimelineModel::KeyRole).toString() == QString::number(post))
                    return row.data(TimelineModel::TopRole).toReal() == top;
            }
            return false;
        };
        QTRY_VERIFY(residentAt(990, 990 * 82) && residentAt(991, 991 * 82));
        QCOMPARE(model.viewportOffset(), qreal(990 * 82));
        model.setThreadRootId(QStringLiteral("990"));
        QSignalSpy roots(&model, &TimelineModel::visibleRootObserved);
        QSignalSpy progress(&model, &TimelineModel::visiblePostObserved);
        model.measure(QStringLiteral("991"), 82, 360);
        model.observeVisibleEdges(true);
        QCOMPARE(roots.size(), 0);
        QCOMPARE(progress.size(), 1);
        QCOMPARE(progress.first().at(0).toString(), QStringLiteral("991"));
        model.measure(QStringLiteral("990"), 82, 360);
        model.observeVisibleEdges(false);
        QCOMPARE(roots.size(), 0);
        model.observeVisibleEdges(true);
        QCOMPARE(roots.size(), 1);
        QCOMPARE(roots.first().at(0).toString(), QStringLiteral("990"));
        QCOMPARE(progress.size(), 1);
        QCOMPARE(model.unreadCount(), quint64(7));
    }

    void unreadEdgeUsesServerCountAndMeasuredRows_data()
    {
        QTest::addColumn<bool>("scrollUp");
        QTest::newRow("second-click") << false;
        QTest::newRow("after-upward-scroll") << true;
    }

    void unreadEdgeUsesServerCountAndMeasuredRows()
    {
        QFETCH(bool, scrollUp);
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1000);
        model.setSource(source);
        model.setViewport(0, 410, 360);
        model.setUnreadState(20, QStringLiteral("980"));
        QCOMPARE(model.unreadCount(), quint64(20));
        QSignalSpy offset(&model, &TimelineModel::offsetRequested);
        model.jumpToUnreadOrEnd();
        QVERIFY(!model.atTail());
        QCOMPARE(offset.last().at(0).toReal(), qreal(980 * 82));
        QTRY_VERIFY(source->requestedFirst <= 980 && source->requestedLast >= 980);
        QTRY_VERIFY(model.rowCount() > 0);
        QCOMPARE(model.unreadCount(), quint64(20));
        // Repeated clicks before a real lower-edge observation cannot
        // consume the unread boundary merely because its estimated row fits.
        model.jumpToUnreadOrEnd();
        QVERIFY(!model.atTail());
        QCOMPARE(model.viewportOffset(), qreal(980 * 82));
        model.measure(QStringLiteral("980"), 82, 360);
        QSignalSpy observations(&model, &TimelineModel::visiblePostObserved);
        model.observeVisibleEdges(false);
        QCOMPARE(observations.size(), 0);
        QCOMPARE(model.unreadCount(), quint64(20));
        model.observeVisibleEdges(true);
        QCOMPARE(observations.size(), 1);
        QCOMPARE(observations.last().at(0).toString(), QStringLiteral("980"));
        QCOMPARE(observations.last().at(1).toBool(), false);
        QCOMPARE(model.unreadCount(), quint64(19));
        QCOMPARE(model.readCheckpoint().nextPostId, QStringLiteral("981"));
        QCOMPARE(model.readCheckpoint(false).timestamp, model.readCheckpoint().timestamp);
        QVERIFY(model.readCheckpoint(false).nextPostId.isEmpty());
        QVERIFY(model.readCheckpoint().timestamp > 0);
        QCOMPARE(model.observedAuthoritativeTailAt(), quint64(0));
        if (scrollUp) {
            model.setViewport(model.viewportOffset() - 82, 410, 360);
            model.jumpToUnreadOrEnd();
            QVERIFY(!model.atTail());
            QCOMPARE(model.viewportOffset(), qreal(981 * 82));
            model.measure(QStringLiteral("981"), 82, 360);
            model.observeVisibleEdges(true);
            QCOMPARE(model.unreadCount(), quint64(18));
        }
        model.jumpToUnreadOrEnd();
        QVERIFY(model.atTail());
        QVERIFY(model.unreadCount() > 0); // no synthetic read acknowledgement
        QTRY_VERIFY(source->isAvailable(999));
        QTRY_COMPARE(model.index(model.rowCount() - 1, 0)
                         .data(TimelineModel::KeyRole).toString(), QStringLiteral("999"));
        model.measure(QStringLiteral("999"), 82, 360);
        model.observeVisibleEdges(true);
        QCOMPARE(model.unreadCount(), quint64(0));
        QVERIFY(observations.last().at(1).toBool());
        model.resetReadObservation();
        QCOMPARE(model.unreadCount(), quint64(20));
    }

    void oversizedUnreadArrowSkipsOnlyOnRepeat_data()
    {
        QTest::addColumn<bool>("measuredBefore");
        QTest::addColumn<bool>("scrollUp");
        QTest::addColumn<bool>("manual");
        QTest::addColumn<bool>("provisional");
        QTest::newRow("already-measured") << true << false << false << false;
        QTest::newRow("late-measurement") << false << false << false << false;
        QTest::newRow("up-cancels") << false << true << false << false;
        QTest::newRow("manual-unread") << true << false << true << false;
        QTest::newRow("provisional-position") << true << false << false << true;
    }

    void oversizedUnreadArrowSkipsOnlyOnRepeat()
    {
        QFETCH(bool, measuredBefore);
        QFETCH(bool, scrollUp);
        QFETCH(bool, manual);
        QFETCH(bool, provisional);
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 100);
        model.setSource(source);
        model.setViewport(0, 410, 360);
        model.setViewport(78 * 82, 410, 360);
        const auto first = QStringLiteral("80");
        if (provisional)
            source->provisionalId = first;
        model.setUnreadState(20, first);
        QTRY_VERIFY([&] {
            for (int i = 0; i < model.rowCount(); ++i)
                if (model.index(i, 0).data(TimelineModel::KeyRole).toString() == first)
                    return true;
            return false;
        }());
        QSignalSpy progress(&model, &TimelineModel::visiblePostObserved);
        if (measuredBefore)
            model.measure(first, 900, 360);
        if (manual)
            model.resetReadObservation(first);
        model.updateMotion(-1000, 1000);
        model.updateMotion(0, 1000);
        model.jumpToUnreadOrEnd();
        if (!measuredBefore)
            model.measure(first, 900, 360);
        QCOMPARE(model.viewportOffset(), qreal(80 * 82));
        QVERIFY(!model.atTail());
        model.observeVisibleEdges(true);
        if (scrollUp) {
            model.setViewport(model.viewportOffset() - 1, 410, 360);
            model.jumpToUnreadOrEnd();
            QVERIFY(!model.atTail());
            QCOMPARE(model.viewportOffset(), qreal(80 * 82));
        }
        model.jumpToUnreadOrEnd();
        QCOMPARE(model.atTail(), !manual);
        QCOMPARE(model.viewportOffset(), manual ? qreal(80 * 82) : model.extent() - 410);
        QCOMPARE(model.unreadCount(), quint64(20));
        QVERIFY(progress.isEmpty());
        QCOMPARE(model.readCheckpoint(false).timestamp, quint64(0));
    }

    void scrollingDownAfterUnreadJumpAdvancesCountThroughTail()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 100));
        model.setViewport(0, 410, 360);
        model.setUnreadState(10, QStringLiteral("90"));
        model.jumpToUnreadOrEnd();
        QSignalSpy observations(&model, &TimelineModel::visiblePostObserved);
        for (int last = 94; last <= 99; ++last) {
            model.setViewport((last - 4) * 82, 410, 360);
            const auto id = QString::number(last);
            QTRY_VERIFY([&] {
                for (int row = 0; row < model.rowCount(); ++row)
                    if (model.index(row, 0).data(TimelineModel::KeyRole).toString() == id)
                        return true;
                return false;
            }());
            model.measure(id, 82, 360);
            model.observeVisibleEdges(true);
            QCOMPARE(model.unreadCount(), quint64(99 - last));
            QCOMPARE(observations.size(), last - 93);
            QCOMPARE(observations.last().at(1).toBool(), last == 99);
        }
    }

    void frameRequiresCompleteCurrentMeasurements()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 2));
        model.setViewport(0, 410, 360);
        QTRY_COMPARE(model.rowCount(), 2);
        QVERIFY(!model.visibleLayoutReady());
        model.measure(QStringLiteral("0"), 60, 360);
        QVERIFY(!model.visibleLayoutReady());
        model.measure(QStringLiteral("1"), 65, 360);
        QTRY_VERIFY(model.visibleLayoutReady());
        model.queueMeasurement(QStringLiteral("1"), model.index(1).data(TimelineModel::RevisionRole).toString(),
                               100, 360);
        QVERIFY(!model.visibleLayoutReady());
        QTRY_VERIFY(model.visibleLayoutReady());
        model.setViewport(0, 410, 300);
        QVERIFY(!model.visibleLayoutReady());
        model.setSource(nullptr);
        QVERIFY(!model.visibleLayoutReady());
    }

    void readTailRequiresResidentMeasuredLowerEdge()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 1000));
        model.setViewport(0, 410, 360);
        model.setUnreadState(5, QStringLiteral("995"));
        QSignalSpy observations(&model, &TimelineModel::visiblePostObserved);
        QTRY_VERIFY(model.rowCount() > 0);
        model.observeVisibleEdges(true);
        QCOMPARE(observations.size(), 0);
        model.measure(QStringLiteral("999"), 900, 360);
        QCoreApplication::processEvents();
        model.setViewport(model.extent() - 900, 410, 360);
        QCoreApplication::processEvents();
        model.observeVisibleEdges(true);
        QCOMPARE(observations.size(), 0);
        model.jumpToEnd();
        QCoreApplication::processEvents();
        model.observeVisibleEdges(false);
        QCOMPARE(observations.size(), 0);
        model.observeVisibleEdges(true);
        QCOMPARE(observations.size(), 1);
        QCOMPARE(observations.last().at(0).toString(), QStringLiteral("999"));
        QVERIFY(observations.last().at(1).toBool());
        model.resetReadObservation(QStringLiteral("999"));
        model.observeVisibleEdges(true);
        QCOMPARE(observations.size(), 1);
        // Leave the tail and actually exhaust the resident budget before
        // returning; an ordinary short scroll now retains the real delegate.
        const auto contains = [&model](const QString& id) {
            for (int i = 0; i < model.rowCount(); ++i)
                if (model.index(i, 0).data(TimelineModel::KeyRole).toString() == id)
                    return true;
            return false;
        };
        for (int i = 0; i <= 300; i += 30) {
            model.setViewport(i * 82, 410, 360);
            QTRY_VERIFY(contains(QString::number(i)));
        }
        QVERIFY(!contains(QStringLiteral("999")));
        model.observeVisibleEdges(true);
        model.jumpToEnd();
        QTRY_VERIFY(contains(QStringLiteral("999")));
        model.observeVisibleEdges(true);
        // A retained numeric height is not proof that the new delegate was laid out.
        QCOMPARE(observations.size(), 1);
        model.measure(QStringLiteral("999"), 900, 360);
        QCoreApplication::processEvents();
        model.observeVisibleEdges(true);
        QCOMPARE(observations.size(), 2);
    }

    void unresolvedBookmarkDoesNotMaterializeOrRequestTheTail()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1000);
        model.setSource(source);
        model.setViewport(0, 410, 360);
        // The target has no mapped source index yet. An unrelated cached
        // suffix arriving first must not turn into a burst of delegates or
        // viewport requests before the semantic lookup finishes.
        model.beginViewportRestore({QStringLiteral("1000"), false, 0});
        QVERIFY(!model.tryRestoreViewport());
        source->finish(990, 999, true);
        QTest::qWait(20);
        QCOMPARE(model.rowCount(), 0);
        QCOMPARE(source->requests, 0);
        QVERIFY(model.restoringViewport());

        // The target is now mapped: ordinary source availability and
        // placement resume demand, with no special second rendering path.
        source->append();
        QTRY_VERIFY(source->requests > 0);
        QTRY_VERIFY(model.rowCount() > 0);
        const auto containsTarget = [&] {
            for (int i = 0; i < model.rowCount(); ++i)
                if (model.index(i, 0).data(TimelineModel::KeyRole).toString() == QStringLiteral("1000"))
                    return true;
            return false;
        };
        QTRY_VERIFY(containsTarget());

        // A failed/abandoned lookup must not leave a blank list forever.
        source = new Source(storage, 1000);
        model.setSource(source);
        model.beginViewportRestore({QStringLiteral("unmapped-target"), false, 0});
        source->finish(990, 999, true);
        QTest::qWait(20);
        QCOMPARE(model.rowCount(), 0);
        QCOMPARE(source->requests, 0);
        model.cancelViewportRestore();
        QTRY_VERIFY(model.rowCount() > 0);
        QVERIFY(!model.restoringViewport());
    }

    void semanticViewportBookmarkSuppressesIncidentalReads()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 1000));
        model.setViewport(0, 410, 360);
        model.setViewport(500 * 82 + 20, 410, 360);
        QTRY_VERIFY(model.rowCount() > 0 && model.data(model.index(0), TimelineModel::KeyRole).toString().toInt() > 480);
        model.measure(QStringLiteral("500"), 100, 360);
        QCoreApplication::processEvents();
        const auto bookmark = model.viewportBookmark();
        QVERIFY(bookmark.has_value());
        QCOMPARE(bookmark->postId, QStringLiteral("500"));
        model.setSource(new Source(storage, 1000));
        QSignalSpy observed(&model, &TimelineModel::visiblePostObserved);
        model.beginViewportRestore(*bookmark);
        QVERIFY(model.tryRestoreViewport());
        QVERIFY(model.restoringViewport());
        QTRY_VERIFY(model.rowCount() > 0 && model.data(model.index(0), TimelineModel::KeyRole).toString().toInt() > 480);
        model.observeVisibleEdges(true);
        QCOMPARE(observed.size(), 0);
        model.measure(QStringLiteral("500"), 200, 360);
        QCoreApplication::processEvents();
        QVERIFY(!model.restoringViewport());
        const auto restored = model.viewportBookmark();
        QVERIFY(restored.has_value());
        QCOMPARE(restored->postId, bookmark->postId);
        QVERIFY(qAbs(restored->fraction - bookmark->fraction) < 0.01);
    }

    void flingPrefetchesBodiesWithoutGrowingDelegateWindow()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1000);
        model.setSource(source);
        model.setViewport(0, 600, 360);
        QTRY_VERIFY(model.rowCount() > 0);
        const int resident = model.rowCount();
        const int first = source->requestedFirst;
        source->holdRequests = true;

        QVERIFY(model.updateMotion(-10000, 1000) > 1);
        QTRY_COMPARE(source->held.size(), 1);
        const auto batch = source->held.first();
        QCOMPARE(batch.last, first - 1);
        QVERIFY(batch.last - batch.first + 1 > resident);
        QVERIFY(batch.last - batch.first + 1 <= 100);
        QCOMPARE(model.rowCount(), resident);

        // Reverse before the response arrives. It may populate the cache
        // but cannot move the viewport or create speculative delegates.
        const auto offset = model.viewportOffset();
        QCOMPARE(model.updateMotion(10000, 1000), 1);
        source->finish(batch.first, batch.last, true);
        QCoreApplication::processEvents();
        QCOMPARE(model.rowCount(), resident);
        QCOMPARE(model.viewportOffset(), offset);
        QCOMPARE(source->held.size(), 1);
    }

    void pendingMeasurementsAvoidObsoletePrefetch()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1000);
        source->holdRequests = true;
        connect(&model, &QAbstractItemModel::rowsInserted, &model,
            [&](const QModelIndex&, int first, int last) {
                for (int row = first; row <= last; ++row) {
                    const auto item = model.index(row, 0);
                    model.queueMeasurement(item.data(TimelineModel::KeyRole).toString(),
                        item.data(TimelineModel::RevisionRole).toString(), 600, 360);
                }
            });
        model.setSource(source);
        model.setViewport(0, 410, 360);
        QTRY_COMPARE(source->held.size(), 1);
        const auto initial = source->held.first();
        QVERIFY(initial.last - initial.first >= 2);
        // Only the last two bodies arrived. Their measured heights fill both
        // the viewport and its prefetch buffer; estimates would ask for more.
        source->finish(initial.last - 1, initial.last, true);
        source->finish(initial.first, initial.last, false);
        QTRY_COMPARE(model.rowCount(), 2);
        QTRY_COMPARE(model.viewportOffset(), model.extent() - 410);
        QCoreApplication::processEvents();
        QCOMPARE(source->held.size(), 1);
    }

    void fittingThreadFollowsNewRepliesAfterRootNavigation()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 4);
        source->finish(0, 3, true);
        const QString root = source->postIdAt(0);
        for (int i = 1; i < 4; ++i)
            source->postAt(i)->root_id = root;
        model.setSource(source);
        model.setThreadRootId(root);
        model.setViewport(0, 350, 360);
        model.beginViewportRestore({root, false, 0});
        QVERIFY(model.tryRestoreViewport());
        QTRY_COMPARE(model.rowCount(), 4);
        QSignalSpy roots(&model, &TimelineModel::visibleRootObserved);
        QSignalSpy progress(&model, &TimelineModel::visiblePostObserved);
        for (int i : {0, 1, 3})
            model.measure(source->postIdAt(i), 82, 360);
        QVERIFY(!model.restoringViewport());
        model.observeVisibleEdges(true);
        QCOMPARE(roots.size(), 1);
        QCOMPARE(roots.first().at(0).toString(), root);
        QCOMPARE(progress.size(), 1);
        QCOMPARE(progress.first().at(0).toString(), source->postIdAt(3));
        QVERIFY(progress.first().at(1).toBool());
        QVERIFY(!model.atTail()); // The middle row is still an estimate.

        model.measure(source->postIdAt(2), 82, 360);
        model.observeVisibleEdges(true);
        QCOMPARE(progress.size(), 1);
        QVERIFY(model.atTail());
        QVERIFY(!model.viewportBookmark());
        QCOMPARE(model.viewportOffset(), qreal(0));
        source->append();
        source->finish(4, 4, true);
        source->postAt(4)->root_id = root;
        QTRY_COMPARE(model.rowCount(), 5);
        QVERIFY(model.extent() > 350);
        QCOMPARE(model.viewportOffset(), model.extent() - 350);
        model.measure(source->postIdAt(4), 110, 360);
        QCOMPARE(model.viewportOffset(), model.extent() - 350);
    }

    void restoredMeasuredTailKeepsStickyIntent()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 1000));
        model.setViewport(0, 410, 360);
        model.beginViewportRestore({QStringLiteral("999"), false, 0});
        QVERIFY(model.tryRestoreViewport());
        QTRY_VERIFY(model.rowCount() > 0);
        model.measure(QStringLiteral("999"), 82, 360);
        QCoreApplication::processEvents();
        QVERIFY(!model.restoringViewport());
        model.observeVisibleEdges(true);
        QVERIFY(model.atTail());
        QVERIFY(!model.viewportBookmark());
    }

    void semanticViewportLockSurvivesLaterReflow()
    {
        Storage storage;
        TimelineModel model;
        model.setSource(new Source(storage, 1000));
        model.setViewport(0, 410, 360);
        model.beginViewportRestore({QStringLiteral("500"), false, 0});
        QVERIFY(model.tryRestoreViewport());
        const auto containsTarget = [&model] {
            for (int i = 0; i < model.rowCount(); ++i)
                if (model.index(i, 0).data(TimelineModel::KeyRole).toString() == QStringLiteral("500"))
                    return true;
            return false;
        };
        QTRY_VERIFY(containsTarget());
        model.measure(QStringLiteral("500"), 82, 360);
        QVERIFY(!model.restoringViewport());
        QCOMPARE(model.viewportOffset(), qreal(500 * 82 + 41 - 205));
        model.measure(QStringLiteral("500"), 200, 360);
        QCOMPARE(model.viewportOffset(), qreal(500 * 82 + 100 - 205));
        model.setViewport(model.viewportOffset(), 510, 360);
        QCOMPARE(model.viewportOffset(), qreal(500 * 82 + 100 - 255));
        model.cancelViewportRestore();
        const auto ordinaryOffset = model.viewportOffset();
        model.measure(QStringLiteral("500"), 300, 360);
        QCOMPARE(model.viewportOffset(), ordinaryOffset);
    }

    void compatibilityEarlierRequestsDoNotStickAfterCompletion()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 100);
        source->earlierAvailable = true;
        model.setSource(source);
        model.setViewport(0, 400, 360);
        model.loadEarlier();
        QCOMPARE(source->earlierRequests, 1);
        model.loadEarlier();
        QCOMPARE(source->earlierRequests, 2);
        source->earlierAvailable = false;
        emit source->beforeFirstRequestFinished();
        QVERIFY(!model.canLoadEarlier());
        model.loadEarlier();
        QCOMPARE(source->earlierRequests, 2);
    }

    void failedDemandDoesNotSpin()
    {
        Storage storage;
        TimelineModel model;
        auto* source = new Source(storage, 1000, false);
        model.setSource(source);
        model.setViewport(0, 600, 360);
        QTRY_COMPARE(source->requests, 1);
        QTest::qWait(100);
        QCOMPARE(source->requests, 1);
        model.retryDemand();
        QTRY_COMPARE(source->requests, 2);
        QTest::qWait(100);
        QCOMPARE(source->requests, 2);
    }
};

QTEST_GUILESS_MAIN(MobileTimelineTest)
#include "MobileTimelineTest.moc"
