#pragma once

#include "build-config.h"

#if BUILD_MULTIMEDIA

#include <memory>

#include <QHash>
#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>
#include <QVector>

#include <qite.h>

namespace Mattermost {

class AttachmentService;
class BackendFile;

// Account-scoped source provider. A detached qite player and its cache may
// outlive the originating post and a replaced network session.
class AttachmentMediaOpener final : public ITEMediaOpener
{
    Q_OBJECT
public:
    static AttachmentMediaOpener& instance(AttachmentService& attachments);
    static QUrl sourceFor(const BackendFile& file);
    // Returns only a completed, private cached file. The caller may read it
    // concurrently with playback; writing a user destination remains the
    // embedding application's responsibility.
    QString cachedFilePath(const QUrl& source) const;

    QIODevice* open(QUrl& url) override;
    CancelOpen openAsync(QUrl url, QObject* receiver, OpenDone done) override;
    void close(QIODevice* device) override;
    void abort(QIODevice* device) override;
    QVariant metadata(const QUrl& url) override;
    ITEMediaState* mediaState(const QUrl& url) override;
    bool exclusivePlayback() const override { return true; }
    void retry(const QUrl& url) override;

private:
    struct Waiter;
    struct Entry;
    explicit AttachmentMediaOpener(AttachmentService& attachments);
    std::shared_ptr<Entry> ensureEntry(const QUrl& url);
    void cancelUnused(const QString& key);

    AttachmentService& _attachments;
    QTemporaryDir _directory;
    QHash<QString, std::shared_ptr<Entry>> _entries;
};

} // namespace Mattermost

#endif // BUILD_MULTIMEDIA
