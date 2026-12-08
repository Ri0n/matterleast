#include "build-config.h"

#if BUILD_MULTIMEDIA

#include "AttachmentMediaOpener.h"

#include <algorithm>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QTimer>
#include <QUrlQuery>

#include <qitemedia.h>

#include "backend/AttachmentService.h"
#include "backend/AttachmentCacheFiles.h"
#include "backend/types/BackendFile.h"

namespace Mattermost {

struct AttachmentMediaOpener::Waiter {
    QPointer<QObject> receiver;
    OpenDone done;
    bool cancelled = false;
};

struct AttachmentMediaOpener::Entry {
    QString key;
    QString fileId;
    QString fileName;
    QString path;
    qint64 expectedSize = -1;
    bool managed = false;
    AttachmentService::MediaFileLease downloadLease;
    ITEMediaState* state = nullptr;
    QPointer<QNetworkReply> reply;
    QVector<std::shared_ptr<Waiter>> waiters;
};

namespace {
// Keep a managed original alive even after its message or download entry
// is released. Qite owns this device through the decoder's input lifetime.
class LeasedFile final : public QFile
{
public:
    LeasedFile(const QString& path, AttachmentService::MediaFileLease lease, QObject* parent)
        : QFile(path, parent), _lease(std::move(lease)) {}
    ~LeasedFile() override { close(); }
private:
    AttachmentService::MediaFileLease _lease;
};
}

AttachmentMediaOpener& AttachmentMediaOpener::instance(AttachmentService& attachments)
{
    constexpr auto name = "attachmentMediaOpener";
    if (auto* existing = attachments.findChild<AttachmentMediaOpener*>(
            QString::fromLatin1(name), Qt::FindDirectChildrenOnly)) {
        return *existing;
    }
    auto* opener = new AttachmentMediaOpener(attachments);
    opener->setObjectName(QString::fromLatin1(name));
    return *opener;
}

AttachmentMediaOpener::AttachmentMediaOpener(AttachmentService& attachments)
    : ITEMediaOpener(&attachments)
    , _attachments(attachments)
{
    connect(&attachments, &AttachmentService::accountDataCleared, this, [this] { delete this; });
    connect(&attachments, &AttachmentService::sessionChanged, this, [this] {
        if (_attachments.online()) return;
        const QString error = tr("Account is offline");
        for (auto it = _entries.begin(); it != _entries.end(); ++it) {
            const auto entry = it.value();
            if (entry->waiters.isEmpty()) continue;
            entry->reply.clear();
            entry->downloadLease.reset();
            entry->state->setDownload(false, -1, error);
            auto waiters = std::move(entry->waiters);
            const QUrl source(it.key());
            QTimer::singleShot(0, this, [waiters = std::move(waiters), source, error] {
                for (const auto& waiter : waiters) {
                    if (!waiter->cancelled && waiter->receiver && waiter->done)
                        waiter->done(nullptr, source, error);
                }
            });
        }
    });
}

QUrl AttachmentMediaOpener::sourceFor(const BackendFile& file)
{
    QUrl url;
    url.setScheme(QStringLiteral("matterleast-media"));
    url.setPath(QLatin1Char('/') + file.id);
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("name"), file.name);
    query.addQueryItem(QStringLiteral("size"), QString::number(qulonglong(file.size)));
    url.setQuery(query);
    return url;
}

QString AttachmentMediaOpener::cachedFilePath(const QUrl& source) const
{
    const auto entry = _entries.value(source.toString(QUrl::FullyEncoded));
    if (entry)
        return AttachmentCacheFiles::valid(entry->path, entry->expectedSize) ? entry->path : QString();
    if (source.scheme() != QLatin1String("matterleast-media") || source.path().size() < 2)
        return {};
    const QUrlQuery query(source);
    const auto size = query.queryItemValue(QStringLiteral("size")).toLongLong();
    const auto path = _attachments.mediaCachePath(source.path().mid(1), query.queryItemValue(QStringLiteral("name")));
    return AttachmentCacheFiles::valid(path, size > 0 ? size : -1) ? path : QString();
}

std::shared_ptr<AttachmentMediaOpener::Entry>
AttachmentMediaOpener::ensureEntry(const QUrl& source)
{
    if (source.isLocalFile()) {
        // qite retains the resolved file URL for replay/retry. Only recognize
        // files we ourselves placed in this account's private media cache.
        const QString path = source.toLocalFile();
        for (const auto& entry : _entries) {
            if (entry->path == path
                || _attachments.localFilePath(
                    entry->fileId, entry->expectedSize, path) == path)
                return entry;
        }
        return {};
    }
    if (source.scheme() != QLatin1String("matterleast-media")
        || source.path().size() < 2) {
        return {};
    }
    const QString key = source.toString(QUrl::FullyEncoded);
    if (auto existing = _entries.value(key)) {
        return existing;
    }

    auto entry = std::make_shared<Entry>();
    entry->key = key;
    entry->fileId = source.path().mid(1);
    const QUrlQuery query(source);
    entry->fileName = query.queryItemValue(QStringLiteral("name"));
    const auto size = query.queryItemValue(QStringLiteral("size")).toLongLong();
    entry->expectedSize = size > 0 ? size : -1;
    entry->path = _attachments.mediaCachePath(entry->fileId, entry->fileName);
    entry->managed = !entry->path.isEmpty();
    if (!entry->managed) {
        if (!_directory)
            _directory = std::make_unique<QTemporaryDir>();
        if (!_directory->isValid())
            return {};
        entry->path = AttachmentCacheFiles::path(_directory->path(), QStringLiteral("temporary"),
            QStringLiteral("account"), entry->fileId, entry->fileName);
    }
    entry->state = new ITEMediaState(this);
    entry->state->setDuration(_attachments.mediaDuration(entry->fileId));
    _attachments.requestMediaMetadata(entry->fileId);
    connect(&_attachments, &AttachmentService::mediaDurationChanged, entry->state,
        [this, id = entry->fileId, state = entry->state](const QString& changedId) {
            if (changedId == id)
                state->setDuration(_attachments.mediaDuration(id));
        });
    connect(entry->state, &ITEMediaState::durationChanged, this, [this, id = entry->fileId](qint64 duration) {
        _attachments.rememberMediaDuration(id, duration);
    });
    const auto refreshAvailability = [this, weak = std::weak_ptr<Entry>(entry)](const QString& id) {
        if (const auto current = weak.lock(); current && (id.isEmpty() || id == current->fileId)) {
            const bool available = AttachmentCacheFiles::valid(current->path, current->expectedSize)
                || !_attachments.localFilePath(current->fileId, current->expectedSize).isEmpty();
            current->state->setCachedRanges(available ? ITEMediaState::Ranges{{0, 1}} : ITEMediaState::Ranges{});
        }
    };
    refreshAvailability(entry->fileId);
    connect(&_attachments, &AttachmentService::mediaAvailabilityChanged, entry->state, refreshAvailability);
    _entries.insert(key, entry);
    return entry;
}

QIODevice* AttachmentMediaOpener::open(QUrl& source)
{
    const auto entry = ensureEntry(source);
    if (!entry) return nullptr;
    const QString saved = _attachments
        .localFilePath(entry->fileId, entry->expectedSize,
                       source.isLocalFile() ? source.toLocalFile() : QString());
    auto lease = entry->managed ? _attachments.leaseMediaFile(entry->path) : AttachmentService::MediaFileLease{};
    const bool privateHit = (!entry->managed || lease)
        && AttachmentCacheFiles::valid(entry->path, entry->expectedSize);
    const QString path = privateHit ? entry->path : saved;
    if (path.isEmpty()) return nullptr;
    auto* device = new LeasedFile(path, privateHit ? std::move(lease) : AttachmentService::MediaFileLease{}, this);
    if (!device->open(QIODevice::ReadOnly)) {
        delete device;
        return nullptr;
    }
    // Use a local URL with the correct extension as the decoder's format hint.
    // Authentication and network access are entirely owned by AttachmentService.
    if (privateHit && entry->managed)
        AttachmentCacheFiles::touch(path);
    source = QUrl::fromLocalFile(path);
    return device;
}

ITEMediaOpener::CancelOpen AttachmentMediaOpener::openAsync(
    QUrl source, QObject* receiver, OpenDone done)
{
    const auto entry = ensureEntry(source);
    if (!entry || !receiver) {
        if (receiver) {
            QTimer::singleShot(0, receiver, [source, done = std::move(done)] {
                if (done) done(nullptr, source, QStringLiteral("Media source unavailable"));
            });
        }
        return {};
    }

    const QString key = entry->key;
    const auto waiter = std::make_shared<Waiter>();
    waiter->receiver = receiver;
    waiter->done = std::move(done);
    const QPointer<AttachmentMediaOpener> guard(this);
    const std::weak_ptr<Waiter> weak(waiter);
    const CancelOpen cancel = [guard, key, weak] {
        if (auto pending = weak.lock()) pending->cancelled = true;
        if (guard) guard->cancelUnused(key);
    };

    // A file already downloaded for this account is reusable across players.
    // Completion is queued so qite can establish its cancellation callback.
    auto hitLease = entry->managed ? _attachments.leaseMediaFile(entry->path) : AttachmentService::MediaFileLease{};
    if (((!entry->managed || hitLease) && AttachmentCacheFiles::valid(entry->path, entry->expectedSize))
        || !_attachments.localFilePath(entry->fileId, entry->expectedSize).isEmpty()) {
        entry->state->setCachedRanges({{0, 1}});
        QTimer::singleShot(0, this, [guard, waiter, source, hitLease] {
            if (!guard || waiter->cancelled || !waiter->receiver) return;
            QUrl resolved = source;
            auto* device = guard->open(resolved);
            auto done = std::move(waiter->done);
            if (done) done(device, resolved,
                           device ? QString() : QStringLiteral("Cannot open media file"));
        });
        return cancel;
    }

    if (entry->managed && !hitLease) {
        QTimer::singleShot(0, this, [waiter, source] {
            if (!waiter->cancelled && waiter->receiver && waiter->done)
                waiter->done(nullptr, source, QStringLiteral("Cannot open attachment cache"));
        });
        return cancel;
    }
    entry->state->setCachedRanges({});
    entry->waiters.push_back(waiter);
    connect(receiver, &QObject::destroyed, this, [guard, key, weak] {
        if (auto pending = weak.lock()) pending->cancelled = true;
        if (guard) guard->cancelUnused(key);
    });
    if (entry->reply) return cancel;

    entry->state->setSourceError({});
    entry->state->setDownload(true);
    entry->downloadLease = std::move(hitLease);
    entry->reply = _attachments.downloadToFile(
        entry->fileId, entry->path,
        [guard, key](qint64 received, qint64 total) {
            if (!guard) return;
            const auto current = guard->_entries.value(key);
            if (current && total > 0) {
                current->state->setDownload(
                    true, qBound(qreal(0), qreal(received) / total, qreal(1)));
            }
        },
        [guard, key, source, lease = entry->downloadLease](const QString& downloadError) {
            if (!guard) return;
            const auto current = guard->_entries.value(key);
            if (!current) return;
            current->reply = nullptr;
            current->downloadLease.reset();
            QString error = downloadError;
            if (error.isEmpty()) {
                const bool valid = current->managed
                    ? guard->_attachments.rememberCachedMedia(current->fileId, current->fileName,
                                                               current->path, current->expectedSize)
                    : AttachmentCacheFiles::valid(current->path, current->expectedSize);
                if (!valid)
                    error = QStringLiteral("Attachment size or cache validation failed");
            }
            if (!guard) return;
            current->state->setDownload(false, -1, error);
            if (error.isEmpty()) {
                current->state->setCachedRanges({{0, 1}});
            }
            auto waiters = std::move(current->waiters);
            current->waiters.clear();
            for (const auto& pending : waiters) {
                if (pending->cancelled || !pending->receiver) continue;
                QUrl resolved = source;
                QIODevice* device = error.isEmpty() ? guard->open(resolved) : nullptr;
                auto done = std::move(pending->done);
                if (done) {
                    done(device, resolved, !error.isEmpty() ? error
                        : device ? QString() : QStringLiteral("Cannot open media file"));
                }
            }
        });
    return cancel;
}

void AttachmentMediaOpener::cancelUnused(const QString& key)
{
    const auto entry = _entries.value(key);
    if (!entry || !entry->reply) return;
    const bool hasWaiters = std::any_of(
        entry->waiters.cbegin(), entry->waiters.cend(),
        [](const std::shared_ptr<Waiter>& w) {
            return !w->cancelled && w->receiver;
        });
    if (!hasWaiters) {
        entry->reply->abort();
    }
}

void AttachmentMediaOpener::close(QIODevice* device)
{
    delete device;
}

void AttachmentMediaOpener::abort(QIODevice* device)
{
    // Local QFile reads are non-blocking and have nothing to interrupt.
    Q_UNUSED(device);
}

QVariant AttachmentMediaOpener::metadata(const QUrl& url)
{
    Q_UNUSED(url);
    return {};
}

ITEMediaState* AttachmentMediaOpener::mediaState(const QUrl& source)
{
    const auto entry = ensureEntry(source);
    return entry ? entry->state : nullptr;
}

void AttachmentMediaOpener::retry(const QUrl& source)
{
    if (const auto entry = ensureEntry(source)) {
        entry->state->setSourceError({});
        entry->state->setDownload(false);
    }
}

} // namespace Mattermost

#endif // BUILD_MULTIMEDIA
