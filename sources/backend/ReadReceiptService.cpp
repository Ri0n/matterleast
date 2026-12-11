// SPDX-License-Identifier: MIT
#include "ReadReceiptService.h"
#include "Backend.h"
#include "NetworkRequest.h"
#include "Storage.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"
#include "types/BackendUser.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUrl>

namespace Mattermost {
namespace {
const auto dmPath = QStringLiteral("plugins/io.github.686f6c61.read-receipts/seen/");
const auto mentionPath = QStringLiteral("plugins/mention-read-receipts/api/v1/read-receipts");
constexpr int batchLimit = 80;
constexpr int cacheLimit = 4096;
bool validId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9]{26}$"));
    return pattern.match(id).hasMatch();
}
int httpStatus(const QNetworkReply& reply)
{
    return reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}
bool ok(const QNetworkReply& reply)
{
    return reply.error() == QNetworkReply::NoError && httpStatus(reply) >= 200 && httpStatus(reply) < 300;
}
bool mentionsSomeone(const BackendPost& post)
{
    return post.currentUserMentioned || post.message.contains(QLatin1Char('@'))
        || post.props.toObject().contains(QStringLiteral("mentions"));
}
QStringList takeBatch(QSet<QString>& pending)
{
    QStringList batch;
    while (!pending.isEmpty() && batch.size() < batchLimit) {
        auto it = pending.begin();
        batch.append(*it);
        pending.erase(it);
    }
    return batch;
}
}
ReadReceiptService::ReadReceiptService(Backend& backend)
    : QObject(&backend), backend_(backend)
{
    clock_.start();
    batchTimer_.setSingleShot(true);
    batchTimer_.setInterval(150);
    connect(&batchTimer_, &QTimer::timeout, this, &ReadReceiptService::flushMentions);
    connect(&backend, &Backend::sessionEnding, this, &ReadReceiptService::clear);
    connect(&backend, &Backend::serverCustomEvent, this, &ReadReceiptService::event);
    connect(&backend, &Backend::onRealtimeRecovered, this, [this] {
        // A server may have enabled or disabled a plugin during the gap.
        dm_ = Availability::Unknown;
        mentions_ = Availability::Unknown;
        fetched_.clear();
        for (auto it = direct_.begin(); it != direct_.end(); ++it)
            it->requestedAt = -10000;
    });
}
bool ReadReceiptService::usable() const
{
    return backend_.loggedIn() && !backend_.networkSession().retired()
        && backend_.getStorage().loginUser;
}
bool ReadReceiptService::eligible(const BackendPost& post)
{
    return !post.isDeleted && !post.id.isEmpty() && post.create_at > 0
        && post.type.isEmpty() && !post.props.toObject().value(QStringLiteral("from_webhook")).toBool();
}
QString ReadReceiptService::directPeer(const QString& id) const
{
    if (!usable() || !validId(id)) return {};
    const auto& storage = backend_.getStorage();
    const auto* channel = storage.getChannelById(id);
    if (!channel || channel->type != BackendChannel::directChannel
        || storage.channelMembershipUnconfirmed(id)) return {};
    const auto ids = channel->name.split(QStringLiteral("__"));
    const auto me = storage.loginUser->id;
    if (ids.size() != 2 || ids[0] == ids[1]) return {};
    const auto other = ids[0] == me ? ids[1] : ids[1] == me ? ids[0] : QString();
    return validId(other) ? other : QString();
}
int ReadReceiptService::status(const BackendPost& post) const
{
    if (!eligible(post) || !post.isOwnPost()) return 0;
    if (mentions_ == Availability::Available && !readers_.value(post.id).isEmpty()) return 2;
    // Channel view timestamps do not prove that collapsed thread replies were read.
    const auto it = direct_.constFind(post.channel_id);
    if (dm_ == Availability::Available && post.root_id.isEmpty() && it != direct_.cend()
        && it->viewed >= 0 && quint64(it->viewed) >= post.create_at && !directPeer(post.channel_id).isEmpty())
        return 2;
    return 1;
}
QStringList ReadReceiptService::readers(const BackendPost& post) const
{
    if (!post.isOwnPost() || !eligible(post) || mentions_ != Availability::Available) return {};
    return readers_.value(post.id);
}
void ReadReceiptService::clear()
{
    ++generation_;
    batchTimer_.stop();
    dm_ = mentions_ = Availability::Unknown;
    direct_.clear();
    ownChannels_.clear();
    readers_.clear();
    fetch_.clear();
    fetched_.clear();
    mark_.clear();
    marked_.clear();
    fetchBusy_ = markBusy_ = false;
}
void ReadReceiptService::refreshDirect(const QString& id)
{
    const auto peer = directPeer(id);
    if (peer.isEmpty() || dm_ == Availability::Missing) return;
    if (!direct_.contains(id) && direct_.size() >= cacheLimit) return;
    auto& state = direct_[id];
    const auto now = clock_.elapsed();
    if (state.fetching || now - state.requestedAt < 5000) return;
    state.requestedAt = now;
    state.fetching = true;
    const auto generation = generation_, revision = state.revision;
    NetworkRequest request(backend_.networkSession(), QString(), dmPath + id);
    backend_.httpTransport().get(request, HttpResponseCallback(
        [this, generation, revision, id, peer](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (generation != generation_ || !usable() || !direct_.contains(id)) return;
            auto& state = direct_[id];
            state.fetching = false;
            const auto object = doc.object();
            if (httpStatus(reply) == 404) {
                dm_ = Availability::Missing;
                emit changed(QString());
                return;
            }
            if (ok(reply) && httpStatus(reply) == 204) {
                state.notifyPending = false;
                state.viewed = -1;
                emit changed(id);
                return;
            }
            if (!ok(reply) || object.value(QStringLiteral("reader_id")).toString() != peer
                || !object.value(QStringLiteral("last_viewed_at")).isDouble()
                || directPeer(id) != peer) return;
            const auto at = object.value(QStringLiteral("last_viewed_at")).toVariant().toLongLong();
            if (at < 0) return;
            dm_ = Availability::Available;
            if (state.revision == revision) state.viewed = at;
            const bool notify = state.notifyPending;
            state.notifyPending = false;
            emit changed(id);
            if (notify) sendDirect(id);
        }));
}
void ReadReceiptService::notifyDirect(const QString& id)
{
    if (directPeer(id).isEmpty() || dm_ == Availability::Missing) return;
    if (dm_ != Availability::Available || !direct_.contains(id)) {
        if (!direct_.contains(id) && direct_.size() >= cacheLimit) return;
        direct_[id].notifyPending = true;
        refreshDirect(id);
        return;
    }
    sendDirect(id);
}
void ReadReceiptService::sendDirect(const QString& id)
{
    if (directPeer(id).isEmpty() || dm_ != Availability::Available) return;
    NetworkRequest request(backend_.networkSession(), QString(), dmPath + id);
    backend_.httpTransport().post(request, QJsonDocument(QJsonObject{}),
        HttpResponseCallback([this, generation = generation_](const QJsonDocument&, const QNetworkReply& reply) {
            if (generation == generation_ && httpStatus(reply) == 404) {
                dm_ = Availability::Missing;
                emit changed(QString());
            }
        }));
}
void ReadReceiptService::watchOwn(const BackendPost& post)
{
    if (!usable() || mentions_ == Availability::Missing || !eligible(post)
        || !post.isOwnPost() || !mentionsSomeone(post) || !validId(post.id)) return;
    if (!ownChannels_.contains(post.id) && ownChannels_.size() >= cacheLimit) return;
    ownChannels_.insert(post.id, post.channel_id);
    if (fetched_.contains(post.id) || fetch_.contains(post.id)) return;
    fetch_.insert(post.id);
    if (!fetchBusy_ && !batchTimer_.isActive()) batchTimer_.start();
}
void ReadReceiptService::observeRead(const BackendPost& post)
{
    if (!usable() || mentions_ == Availability::Missing || !eligible(post)
        || post.isOwnPost() || post.user_id == backend_.getStorage().loginUser->id
        || !mentionsSomeone(post) || !validId(post.id) || marked_.contains(post.id)
        || mark_.contains(post.id) || marked_.size() + mark_.size() >= cacheLimit) return;
    mark_.insert(post.id);
    if (!markBusy_ && !batchTimer_.isActive()) batchTimer_.start();
}
void ReadReceiptService::flushMentions()
{
    if (!usable() || mentions_ == Availability::Missing) return;
    const auto generation = generation_;
    // An empty, authenticated GET is the non-mutating capability probe.
    if (!fetchBusy_ && (!fetch_.isEmpty() || (mentions_ == Availability::Unknown && !mark_.isEmpty()))) {
        const auto batch = takeBatch(fetch_);
        for (const auto& id : batch) fetched_.insert(id);
        fetchBusy_ = true;
        NetworkRequest request(backend_.networkSession(), QString(),
            mentionPath + QStringLiteral("?post_ids=") + batch.join(QLatin1Char(',')));
        backend_.httpTransport().get(request, HttpResponseCallback(
            [this, generation, batch](const QJsonDocument& doc, const QNetworkReply& reply) {
                if (generation != generation_ || !usable()) return;
                fetchBusy_ = false;
                if (httpStatus(reply) == 404) {
                    mentions_ = Availability::Missing;
                    fetch_.clear(); mark_.clear();
                    emit changed(QString());
                    return;
                }
                const auto object = doc.object().value(QStringLiteral("receipts"));
                if (!ok(reply) || !object.isObject()) {
                    for (const auto& id : batch) fetched_.remove(id);
                    // Retry on subsequent evidence, not a tight network loop.
                    return;
                }
                mentions_ = Availability::Available;
                const auto receiptMap = object.toObject();
                QSet<QString> changedChannels;
                for (const auto& id : batch) {
                    QStringList readers;
                    const auto entries = receiptMap.value(id).toObject();
                    for (auto it = entries.begin(); it != entries.end(); ++it)
                        if (validId(it.key()) && it.key() != backend_.getStorage().loginUser->id
                            && it.value().toVariant().toLongLong() > 0)
                            readers.append(it.key());
                    readers.sort();
                    if (readers_.value(id) != readers) {
                        readers_.insert(id, readers);
                        changedChannels.insert(ownChannels_.value(id));
                    }
                }
                for (const auto& channel : changedChannels) emit changed(channel);
                if (!fetch_.isEmpty() || !mark_.isEmpty()) batchTimer_.start();
            }));
    }
    if (!markBusy_ && mentions_ == Availability::Available && !mark_.isEmpty()) {
        const auto batch = takeBatch(mark_);
        QJsonArray ids;
        for (const auto& id : batch) { ids.append(id); marked_.insert(id); }
        markBusy_ = true;
        NetworkRequest request(backend_.networkSession(), QString(), mentionPath + QStringLiteral("/mark"));
        backend_.httpTransport().post(request, QJsonDocument(QJsonObject{{QStringLiteral("post_ids"), ids}}),
            HttpResponseCallback([this, generation, batch](const QJsonDocument& doc, const QNetworkReply& reply) {
                if (generation != generation_ || !usable()) return;
                markBusy_ = false;
                if (httpStatus(reply) == 404) {
                    mentions_ = Availability::Missing;
                    fetch_.clear(); mark_.clear();
                    emit changed(QString());
                    return;
                }
                if (!ok(reply) || doc.object().value(QStringLiteral("status")).toString() != QLatin1String("ok")) {
                    for (const auto& id : batch) marked_.remove(id);
                    return;
                }
                if (!fetch_.isEmpty() || !mark_.isEmpty()) batchTimer_.start();
            }));
    }
}
void ReadReceiptService::event(const QString& name, const QJsonObject& data, const QJsonObject& broadcast)
{
    if (!usable()) return;
    if (name == QLatin1String("custom_io.github.686f6c61.read-receipts_read")) {
        const auto id = data.value(QStringLiteral("channel_id")).toString();
        const auto peer = directPeer(id);
        const auto at = data.value(QStringLiteral("last_viewed_at")).toVariant().toLongLong();
        if (peer.isEmpty() || peer != data.value(QStringLiteral("reader_id")).toString()
            || broadcast.value(QStringLiteral("user_id")).toString() != backend_.getStorage().loginUser->id
            || !data.value(QStringLiteral("last_viewed_at")).isDouble() || at < 0
            || (!direct_.contains(id) && direct_.size() >= cacheLimit)) return;
        dm_ = Availability::Available;
        auto& state = direct_[id];
        ++state.revision;
        state.viewed = at;
        emit changed(id);
    } else if (name == QLatin1String("custom_mention-read-receipts_read_receipt_updated")) {
        const auto id = data.value(QStringLiteral("post_id")).toString();
        // Upstream broadcasts to the entire channel. Never retain another
        // author's reader identity; use the authorized GET as the source.
        if (!ownChannels_.contains(id)
            || broadcast.value(QStringLiteral("channel_id")).toString() != ownChannels_.value(id)) return;
        mentions_ = Availability::Available;
        fetch_.insert(id);
        if (!batchTimer_.isActive()) batchTimer_.start();
    }
}
}
