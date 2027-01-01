// SPDX-License-Identifier: MIT
#include "ChannelBookmarks.h"
#include "AttachmentUploadService.h"
#include "Backend.h"
#include "NetworkRequest.h"
#include "QByteArrayCreator.h"
#include "Storage.h"
#include "emoji/EmojiInfo.h"
#include "types/BackendChannel.h"
#include <QJsonArray>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QThread>
#include <algorithm>
#include <memory>
#include <QSet>

namespace Mattermost {
namespace {
bool safeId(const QString& id)
{
    static const QRegularExpression valid(QStringLiteral("^[a-z0-9]{26}$"));
    return valid.match(id).hasMatch();
}

bool safeLink(const QUrl& url)
{
    return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty()
        && (url.scheme() == "https" || url.scheme() == "http" || url.scheme() == "mattermost");
}

struct ImportedFile {
    QString path, error;
    ~ImportedFile() { if (!path.isEmpty()) AttachmentUploadService::removeManagedLocalFile(path); }
};
}

ChannelBookmarks::ChannelBookmarks(QObject* parent) : QObject(parent), page_(*this) {}

QVariantList ChannelBookmarks::parse(const QJsonArray& data, const QString& channelId)
{
    QVariantList result;
    QSet<QString> seen;
    for (const auto& value : data) {
        const auto obj = value.toObject();
        const QString id = obj.value("id").toString();
        const QString type = obj.value("type").toString();
        if (!safeId(id) || seen.contains(id) || obj.value("channel_id").toString() != channelId
            || obj.value("delete_at").toDouble() != 0 || (type != "file" && type != "link")) continue;
        seen.insert(id);
        auto row = obj.toVariantMap();
        auto file = obj.value("file").toObject();
        if (type == "file") {
            row.insert("page", safeId(obj.value("file_id").toString())
                && file.value("name").toString().endsWith(".md", Qt::CaseInsensitive));
            file.insert("id", obj.value("file_id"));
            if (file.value("name").toString().isEmpty()) file.insert("name", obj.value("display_name"));
            row.insert("file", file.toVariantMap());
        }
        result.append(row);
    }
    std::stable_sort(result.begin(), result.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("sort_order").toInt() < b.toMap().value("sort_order").toInt();
    });
    return result;
}

void ChannelBookmarks::bind(Backend* session, const QString& channelId)
{
    if (!safeId(channelId)) session = nullptr;
    if (session_ == session && channel_ == channelId) return;
    if (session_) disconnect(session_, nullptr, this, nullptr);
    page_.close();
    page_.memory_.clear();
    ++generation_;
    session_ = session;
    channel_ = channelId;
    rows_.clear();
    fetching_ = writing_ = dirty_ = available_ = false;
    emit reset();
    emit changed();
    if (!session) return;
    connect(session, &Backend::sessionEnding, this, [this] { bind(nullptr, {}); });
    connect(session, &Backend::channelBookmarksChanged, this, [this](const QString& id) {
        if (id == channel_) refresh();
    });
    connect(session, &Backend::onRealtimeRecovered, this, &ChannelBookmarks::refresh);
    connect(session, &Backend::onWebSocketConnect, this, &ChannelBookmarks::refresh);
    refresh();
}

void ChannelBookmarks::setActive(bool value)
{
    if (active_ == value) return;
    active_ = value;
    emit activeChanged();
    if (active_ && dirty_) refresh();
}

void ChannelBookmarks::refresh()
{
    if (!session_ || session_->bookmarksUnsupported()) return;
    dirty_ = true;
    if (!active_ || fetching_ || writing_) return;
    dirty_ = false;
    fetching_ = true;
    request(Op::List);
}

QVariantMap ChannelBookmarks::find(const QString& id) const
{
    for (const auto& row : rows_)
        if (row.toMap().value("id").toString() == id) return row.toMap();
    return {};
}

void ChannelBookmarks::open(const QString& id)
{
    const auto row = find(id);
    const QUrl url(row.value("link_url").toString(), QUrl::StrictMode);
    if (!session_ || row.isEmpty()) return;
    if (row.value("page").toBool()) page_.open(row);
    else if (row.value("type") == "file" && safeId(row.value("file_id").toString()))
        emit fileRequested(row.value("file").toMap());
    else if (row.value("type") == "link" && safeLink(url))
        emit linkRequested(url);
    else
        emit failed(tr("This bookmark is unavailable."));
}

void ChannelBookmarks::finishError(const QString& error)
{
    writing_ = false;
    emit changed();
    emit failed(error);
    if (dirty_) refresh();
}

void ChannelBookmarks::request(Op op, const QString& id, const QJsonObject& data, int position)
{
    QString path = QStringLiteral("channels/%1/bookmarks").arg(channel_);
    if (!id.isEmpty()) path += "/" + id;
    if (op == Op::Move) path += "/sort_order";
    NetworkRequest req(session_->networkSession(), path);
    auto& http = session_->httpTransport();
    HttpResponseCallback callback([self = QPointer<ChannelBookmarks>(this), generation = generation_, op, serial = page_.serial_]
        (const QJsonDocument& json, const QNetworkReply& reply) {
        if (!self || !self->session_ || generation != self->generation_) return;
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
        if (op == Op::List) {
            self->fetching_ = false;
            if (ok && json.isArray()) {
                const auto rows = parse(json.array(), self->channel_);
                if (!self->available_ || self->rows_ != rows) {
                    self->available_ = true;
                    self->rows_ = rows;
                    emit self->changed();
                }
            } else if (status == 403 || status == 404 || status == 501) {
                // Only 501 is session-wide. Permissions and missing channels
                // must never disable bookmarks for other conversations.
                if (status == 501) self->session_->markBookmarksUnsupported();
                self->available_ = false;
                self->rows_.clear();
                emit self->changed();
            } else {
                // Retry transient failures on the next activation, without polling.
                self->dirty_ = true;
                return;
            }
            if (self->dirty_) self->refresh();
            return;
        }
        const auto failure = [&] {
            const auto message = json.object().value("message").toString().trimmed();
            const auto reason = message.isEmpty() ? self->tr("Could not change channel bookmarks.") : message;
            return reason + (status ? QStringLiteral(" (HTTP %1)").arg(status)
                                    : QStringLiteral(" (Qt %1)").arg(int(reply.error())));
        };
        if (op == Op::CreatePage || op == Op::EditPage) {
            self->writing_ = false;
            if (serial != self->page_.serial_) { emit self->changed(); self->refresh(); return; }
            emit self->changed();
            if (ok) self->page_.finish(json.object());
            else self->page_.fail(failure());
            self->refresh();
            return;
        }
        if (!ok) {
            self->finishError(failure());
            return;
        }
        self->writing_ = false;
        emit self->changed();
        emit self->saved();
        self->refresh();
    });
    switch (op) {
    case Op::List: http.get(req, callback); break;
    case Op::CreatePage:
    case Op::Create: http.post(req, data, callback); break;
    case Op::EditPage:
    case Op::Edit: http.patch(req, data, callback); break;
    case Op::Delete: http.del(req, QByteArrayCreator(QByteArray()), callback); break;
    case Op::Move:
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        http.post(req, QByteArrayCreator(QByteArray::number(position)), callback);
        break;
    }
}

void ChannelBookmarks::remove(const QString& id)
{
    if (!session_ || writing_ || find(id).isEmpty()) return;
    writing_ = true;
    emit changed();
    request(Op::Delete, id);
}

void ChannelBookmarks::move(const QString& id, int position)
{
    if (!session_ || writing_ || find(id).isEmpty() || position < 0 || position >= rows_.size()) return;
    writing_ = true;
    emit changed();
    request(Op::Move, id, {}, position);
}

QString ChannelBookmarks::editorEmoji(const QString& name) const
{
    static const QRegularExpression shortcode(QStringLiteral("^[a-zA-Z0-9_+-]+$"));
    return shortcode.match(name).hasMatch() ? QStringLiteral(":%1:").arg(name) : name;
}

void ChannelBookmarks::save(const QString& id, const QString& title, const QString& url,
                            const QString& emoji, const QUrl& file)
{
    if (!session_ || !available_ || writing_) return;
    const auto old = find(id);
    if (!id.isEmpty() && old.isEmpty()) {
        emit failed(tr("This bookmark no longer exists."));
        return;
    }
    const bool isFile = id.isEmpty() ? !file.isEmpty() : old.value("type") == "file";
    if (title.trimmed().isEmpty() || title.trimmed().toUcs4().size() > 64) {
        emit failed(tr("Enter a title of up to 64 characters."));
        return;
    }
    QString icon = emoji.trimmed();
    const auto unicode = EmojiInfo::builtInNameForUnicode(icon);
    if (!unicode.isEmpty()) icon = unicode;
    else if (icon.size() >= 2 && icon.startsWith(':') && icon.endsWith(':'))
        icon = icon.mid(1, icon.size() - 2);
    QJsonObject data;
    if (id.isEmpty() || title.trimmed() != old.value("display_name").toString())
        data.insert("display_name", title.trimmed());
    if (id.isEmpty() || icon != old.value("emoji").toString())
        data.insert("emoji", icon);
    const auto op = id.isEmpty() ? Op::Create : Op::Edit;
    if (id.isEmpty()) data.insert("type", isFile ? "file" : "link");
    if (!isFile && (id.isEmpty() || url.trimmed() != old.value("link_url").toString())) {
        const QUrl target(url.trimmed(), QUrl::StrictMode);
        if (!safeLink(target)) {
            emit failed(tr("Enter a valid HTTP, HTTPS or Mattermost link."));
            return;
        }
        data.insert("link_url", target.toString(QUrl::FullyEncoded));
    }
    if (data.isEmpty() && (!isFile || file.isEmpty())) {
        emit saved();
        return;
    }
    writing_ = true;
    emit changed();
    if (!isFile || file.isEmpty()) {
        request(op, id, data);
        return;
    }

    auto imported = std::make_shared<ImportedFile>();
    const auto upload = [this, imported, id, data, op](const QString& path) {
        auto* channel = session_->getStorage().getChannelById(channel_);
        if (path.isEmpty() || !channel) {
            finishError(imported->error.isEmpty() ? tr("Cannot open the selected file.") : imported->error);
            return;
        }
        session_->uploadFile(*channel, path,
            [self = QPointer<ChannelBookmarks>(this), generation = generation_, imported, id, data, op]
            (const QString& fileId, const QString& error) mutable {
                if (!self || !self->session_ || self->generation_ != generation) return;
                if (fileId.isEmpty()) {
                    self->finishError(error.isEmpty() ? self->tr("File upload failed.") : error);
                    return;
                }
                auto payload = data;
                payload.insert("file_id", fileId);
                self->request(op, id, payload);
            }, {}, Backend::UploadTarget::Bookmark);
    };
    if (file.isLocalFile()) {
        upload(file.toLocalFile());
    } else if (file.scheme() == "content") {
        const auto limits = session_->getStorage().attachmentLimits();
        auto* worker = QThread::create([imported, file, limits] {
            imported->path = AttachmentUploadService::importLocalFile(
                file.toString(QUrl::FullyEncoded), imported->error, {}, limits);
        });
        connect(worker, &QThread::finished, this, [this, generation = generation_, imported, upload] {
            if (session_ && generation_ == generation) upload(imported->path);
        });
        connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        worker->start();
    } else {
        finishError(tr("Cannot open the selected file."));
    }
}
}
