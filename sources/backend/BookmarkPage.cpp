// SPDX-License-Identifier: MIT
#include "BookmarkPage.h"
#include "ChannelBookmarks.h"
#include "Backend.h"
#include "NetworkRequest.h"
#include "types/BackendUser.h"
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include "LocalContentKeyStore.h"
#include "LocalMessageCrypto.h"

namespace Mattermost {
namespace {
constexpr int MaxBytes = 256 * 1024;
const QRegularExpression marker(QStringLiteral("^(<<<<<<< LOCAL|>>>>>>> SERVER)$"),
                                QRegularExpression::MultilineOption);
}

BookmarkPage::BookmarkPage(ChannelBookmarks& owner) : QObject(&owner), owner_(owner)
{
    autosave_.setSingleShot(true);
    autosave_.setInterval(600);
    connect(&autosave_, &QTimer::timeout, this, &BookmarkPage::persist);
    connect(&owner, &ChannelBookmarks::changed, this, [this] {
        if (!active_ || busy_ || creating()) return;
        const auto row = current(owner_.rows_);
        if (row.value("file_id").toString() != file_ || row.value("id").toString() != id_) {
            notice_ = tr("This page changed on the server. Check for changes before saving.");
            emit stateChanged();
        }
    });
}

BookmarkPage::~BookmarkPage() { persist(); }

QString BookmarkPage::path(const QString& id) const
{
    return scope_ + (id.isEmpty() ? QStringLiteral("new") : id) + ".json";
}

bool BookmarkPage::persist()
{
    autosave_.stop();
    if (!active_) return false;
    if (!dirty() && history_.isEmpty()) {
        memory_.remove(id_);
        if (!scope_.isEmpty()) QFile::remove(path(id_));
        return true;
    }
    QJsonObject data{{"history", history_}};
    if (dirty()) {
        data.insert("title", title_);
        data.insert("base", base_);
        data.insert("text", text_);
    }
    if (scope_.isEmpty()) {
        memory_[id_] = data;
        return true;
    }
    QSaveFile file(path(id_));
    const auto bytes = LocalMessageCrypto::encrypt(QJsonDocument(data).toJson(QJsonDocument::Compact),
                                                   key_, path(id_).toUtf8());
    if (bytes.isEmpty() || !QDir().mkpath(scope_) || !file.open(QIODevice::WriteOnly)
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(bytes) != bytes.size() || !file.commit()) {
        notice_ = tr("Could not save the local draft.");
        emit stateChanged();
        return false;
    }
    return true;
}

void BookmarkPage::persistAfterMove(const QString& old)
{
    if (!persist() || old == id_) return;
    memory_.remove(old);
    if (!scope_.isEmpty()) QFile::remove(path(old));
}

void BookmarkPage::start(const QVariantMap& row)
{
    busy_ = true;
    const auto serial = ++serial_;
    LocalContentKeyStore::request(this, [this, row, serial](const QByteArray& key) {
        if (serial_ != serial || !owner_.session_) return;
        key_ = key;
        readDraft(row);
        if (!creating()) return load(row, false);
        busy_ = false;
        active_ = true;
        emit contentChanged();
        emit stateChanged();
        emit opened();
    });
}

void BookmarkPage::readDraft(const QVariantMap& row)
{
    id_ = row.value("id").toString();
    file_ = row.value("file_id").toString();
    title_ = row.value("display_name").toString();
    const auto user = owner_.session_->getStorage().loginUser;
    const auto partition = owner_.session_->networkSession().cachePartitionId(user ? user->id : QString());
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    scope_ = key_.isEmpty() || partition.isEmpty() || root.isEmpty() ? QString()
        : root + "/pages/" + partition + "/" + owner_.channel_ + "/";
    const auto previous = row.value("original_id").toString();
    QJsonObject data = memory_.value(id_, memory_.value(previous.isEmpty() ? id_ : previous));
    if (!scope_.isEmpty()) {
        QFile file(path(id_));
        if (!file.exists() && QRegularExpression("^[a-z0-9]{26}$").match(previous).hasMatch())
            file.setFileName(path(previous));
        if (file.exists()) {
            QByteArray clear;
            if (!file.open(QIODevice::ReadOnly) || !LocalMessageCrypto::decrypt(
                    file.readAll(), key_, file.fileName().toUtf8(), &clear)) {
                scope_.clear();
            } else {
                data = QJsonDocument::fromJson(clear).object();
            }
        }
    }
    history_ = data.value("history").toArray();
    if (!data.contains("text")) return;
    if (creating()) title_ = data.value("title").toString();
    base_ = data.value("base").toString();
    text_ = data.value("text").toString();
    notice_ = tr("Local draft restored.");
}

void BookmarkPage::create()
{
    if (active_ || busy_ || !owner_.session_ || !owner_.available_ || owner_.busy()) return;
    start({});
}

void BookmarkPage::open(const QVariantMap& row)
{
    if (active_ || busy_ || owner_.busy() || !owner_.session_) return;
    start(row);
}

void BookmarkPage::close()
{
    if (!active_ && !busy_) return;
    persist();
    ++serial_;
    key_.clear();
    active_ = busy_ = false;
    scope_.clear();
    id_.clear();
    file_.clear();
    title_.clear();
    base_.clear();
    text_.clear();
    notice_.clear();
    history_ = {};
    emit closed();
}

void BookmarkPage::edit(const QString& title, const QString& text)
{
    if (!active_ || busy_) return;
    if (creating()) title_ = title;
    text_ = text;
    autosave_.start();
    emit stateChanged();
}

void BookmarkPage::exportTo(const QUrl& destination)
{
    if (!active_) return;
    QSaveFile file(destination.isLocalFile() ? destination.toLocalFile() : destination.toString(QUrl::FullyEncoded));
    if (destination.scheme() == "content") file.setDirectWriteFallback(true);
    else if (!destination.isLocalFile()) return;
    const auto bytes = text_.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        notice_ = file.errorString();
        emit stateChanged();
    }
}

void BookmarkPage::discard()
{
    if (busy_) return;
    text_ = base_;
    if (creating()) title_.clear();
    notice_.clear();
    persist();
    emit contentChanged();
    emit stateChanged();
}

void BookmarkPage::remember(const QString& text)
{
    if (text.isEmpty()) return;
    for (int i = 0; i < history_.size(); ++i) {
        if (history_.at(i).toObject().value("text").toString() == text) {
            if (i == 0) return;
            history_.removeAt(i);
            break;
        }
    }
    history_.prepend(QJsonObject{{"time", QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss")},
                                 {"text", text}});
    while (history_.size() > 5) history_.removeLast();
}

QStringList BookmarkPage::history() const
{
    QStringList result;
    for (const auto& item : history_) result << item.toObject().value("time").toString();
    return result;
}

void BookmarkPage::restore(int index)
{
    if (!active_ || busy_ || index < 0 || index >= history_.size()) return;
    const auto previous = history_.at(index).toObject().value("text").toString();
    if (dirty()) remember(text_);
    edit(title_, previous);
    emit contentChanged();
}

void BookmarkPage::fail(const QString& reason)
{
    if (!active_) {
        close();
        emit owner_.failed(reason);
        return;
    }
    busy_ = false;
    notice_ = reason;
    emit stateChanged();
}

QVariantMap BookmarkPage::current(const QVariantList& rows) const
{
    QVariantMap replacement;
    for (const auto& entry : rows) {
        const auto row = entry.toMap();
        if (!row.value("page").toBool()) continue;
        if (row.value("id") == id_) return row;
        if (row.value("original_id") == id_) replacement = row;
    }
    return replacement;
}

void BookmarkPage::load(const QVariantMap& row, bool reconcile)
{
    const auto file = row.value("file").toMap();
    if (file.value("size").toLongLong() > MaxBytes) {
        fail(tr("Pages must be UTF-8 Markdown up to 256 KiB."));
        if (!reconcile) emit owner_.fileRequested(file);
        return;
    }
    busy_ = true;
    emit stateChanged();
    NetworkRequest req(owner_.session_->networkSession(), "files/" + row.value("file_id").toString());
    owner_.session_->httpTransport().get(req, HttpResponseCallback(
        [self = QPointer<BookmarkPage>(this), serial = serial_, row, reconcile]
        (QVariant error, QByteArray bytes, const QNetworkReply& reply) {
            if (!self || self->serial_ != serial) return;
            if (error.toInt() || reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
                return self->fail(tr("Could not load this page."));
            QString remote = QString::fromUtf8(bytes.constData(), bytes.size());
            if (bytes.startsWith("\xef\xbb\xbf")) bytes.remove(0, 3);
            if (bytes.size() > MaxBytes || bytes.contains('\0') || remote.toUtf8() != bytes) {
                self->fail(tr("Pages must be UTF-8 Markdown up to 256 KiB."));
                if (!reconcile) emit self->owner_.fileRequested(row.value("file").toMap());
                return;
            }
            remote.replace("\r\n", "\n");
            const auto old = self->id_;
            self->id_ = row.value("id").toString();
            self->file_ = row.value("file_id").toString();
            self->title_ = row.value("display_name").toString();
            if (self->dirty() && self->base_ != remote) {
                self->remember(self->text_);
                self->text_ = merge(self->base_, self->text_, remote);
                self->notice_ = marker.match(self->text_).hasMatch()
                    ? tr("Conflicting edits. Combine both versions and remove the conflict markers.")
                    : tr("Server changes merged. Review before saving.");
            } else if (!self->dirty()) {
                self->text_ = remote;
                self->notice_.clear();
            }
            self->base_ = remote;
            self->busy_ = false;
            self->active_ = true;
            self->persistAfterMove(old);
            emit self->contentChanged();
            emit self->stateChanged();
            if (!reconcile) emit self->opened();
        }));
}

void BookmarkPage::save()
{
    if (!active_ || busy_ || owner_.busy() || !owner_.session_) return;
    if (!creating() && !dirty()) {
        busy_ = true;
        notice_.clear();
        emit stateChanged();
        return check();
    }
    if (creating() && (title_.trimmed().isEmpty() || title_.trimmed().toUcs4().size() > 64))
        return fail(ChannelBookmarks::tr("Enter a title of up to 64 characters."));
    if (text_.toUtf8().size() > MaxBytes || text_.contains(QChar::Null))
        return fail(tr("Pages must be UTF-8 Markdown up to 256 KiB."));
    if (text_.trimmed().isEmpty() || marker.match(text_).hasMatch())
        return fail(tr("Enter page text and resolve any conflicts first."));
    persist();
    busy_ = true;
    notice_.clear();
    emit stateChanged();
    if (creating()) upload();
    else check();
}

void BookmarkPage::check(const QString& uploaded)
{
    NetworkRequest req(owner_.session_->networkSession(), "channels/" + owner_.channel_ + "/bookmarks");
    owner_.session_->httpTransport().get(req, HttpResponseCallback(
        [self = QPointer<BookmarkPage>(this), serial = serial_, uploaded]
        (const QJsonDocument& json, const QNetworkReply& reply) {
            if (!self || self->serial_ != serial) return;
            if (reply.error() || !json.isArray()) return self->fail(tr("Could not check the server version."));
            const auto row = self->current(ChannelBookmarks::parse(json.array(), self->owner_.channel_));
            if (row.isEmpty()) return self->fail(tr("Page unavailable. Your changes have not been published."));
            if (row.value("file_id") != self->file_ || row.value("id") != self->id_)
                return self->load(row, true);
            if (!self->dirty()) {
                self->busy_ = false;
                emit self->stateChanged();
                return;
            }
            if (uploaded.isEmpty()) return self->upload();
            self->owner_.writing_ = true;
            emit self->owner_.changed();
            self->owner_.request(ChannelBookmarks::Op::EditPage, self->id_, {{"file_id", uploaded}});
        }));
}

void BookmarkPage::upload()
{
    auto* channel = owner_.session_->getStorage().getChannelById(owner_.channel_);
    if (!channel) return fail(tr("Could not prepare the page upload."));
    auto name = title_.trimmed().left(48);
    name.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N} _-]")), "_");
    owner_.session_->uploadFile(*channel, "page-" + name + ".md",
        [self = QPointer<BookmarkPage>(this), serial = serial_](const QString& id, const QString& error) {
            if (!self || self->serial_ != serial) return;
            if (id.isEmpty()) return self->fail(error.isEmpty() ? ChannelBookmarks::tr("File upload failed.") : error);
            if (!self->creating()) return self->check(id);
            self->owner_.writing_ = true;
            emit self->owner_.changed();
            self->owner_.request(ChannelBookmarks::Op::CreatePage, {},
                {{"display_name", self->title_.trimmed()}, {"type", "file"}, {"file_id", id}});
        }, {}, Backend::UploadTarget::Bookmark, text_.toUtf8());
}

void BookmarkPage::finish(const QJsonObject& response)
{
    const auto row = creating() ? response : response.value("updated").toObject();
    const auto rows = ChannelBookmarks::parse({row}, owner_.channel_);
    if (rows.isEmpty() || !rows.first().toMap().value("page").toBool())
        return fail(tr("Could not confirm the save. Check the channel before retrying."));
    const auto old = id_;
    if (!creating()) remember(base_);
    id_ = row.value("id").toString();
    file_ = row.value("file_id").toString();
    title_ = row.value("display_name").toString();
    base_ = text_;
    busy_ = false;
    notice_.clear();
    // A simultaneous writer can win after our last check. Retain the exact
    // submitted version even if we never see it again in the server list.
    remember(text_);
    persistAfterMove(old);
    emit contentChanged();
    emit stateChanged();
}
}
