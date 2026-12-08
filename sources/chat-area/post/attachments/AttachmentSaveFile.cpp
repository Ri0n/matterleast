#include "AttachmentSaveFile.h"

#include <memory>

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QStandardPaths>
#include <QThread>

#include "AttachmentSavePaths.h"
#include "Settings.h"
#include "backend/AttachmentService.h"
#include "options/MLOptions.h"

namespace Mattermost {

void AttachmentSaveFile::chooseAndSave(AttachmentService& attachments, const QString& fileId,
                                       const QString& fileName, QWidget* parent,
                                       const QString& cachedPath)
{
    // QFileDialog enters a nested event loop. The originating message may be
    // pruned while it is open; snapshot all data and guard the account service first.
    const QString id = fileId;
    const QString name = fileName;
    const QString cached = cachedPath;
    const auto dialogLease = attachments.leaseMediaFile(cached);
    const QPointer<AttachmentService> owner(&attachments);
    const auto generation = attachments.dataGeneration();
    const QPointer<QWidget> parentGuard(parent);
    const QString defaultDir =
        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const QString preferred = MLOptions::instance()
        ->optionObject<QString>(DOWNLOAD_LOCATION, defaultDir)->value().toString();
    const QString destination = QFileDialog::getSaveFileName(
        parent, QObject::tr("Save attachment as…"),
        QDir(preferred).filePath(AttachmentSavePaths::safeName(name)));
    if (destination.isEmpty() || !owner || owner->dataGeneration() != generation) return;
    saveToPath(*owner, id, destination, parentGuard, cached);
}

void AttachmentSaveFile::saveToPath(AttachmentService& attachments, const QString& fileId,
                                    const QString& destination, QWidget* parent,
                                    const QString& cachedPath)
{
    const QPointer<QWidget> feedback(parent);
    const auto reportError = [feedback](const QString& error) {
        if (error.isEmpty()) return;
        if (feedback) {
            QMessageBox::warning(feedback, QObject::tr("Save attachment failed"), error);
        } else {
            qWarning().noquote() << "ATTACHMENT_SAVE_FAILED" << error;
        }
    };

    // Reuse a complete original without another HTTP request. Pin managed
    // bytes for the worker and commit atomically to the user's destination.
    const auto lease = attachments.leaseMediaFile(cachedPath);
    const QString sourcePath = !cachedPath.isEmpty() && QFileInfo::exists(cachedPath)
        ? cachedPath : attachments.localFilePath(fileId);
    if (!sourcePath.isEmpty()) {
        auto error = std::make_shared<QString>();
        auto* worker = QThread::create([sourcePath, destination, lease, error] {
            *error = AttachmentSavePaths::copyFileAtomically(sourcePath, destination);
        });
        const auto generation = attachments.dataGeneration();
        QObject::connect(worker, &QThread::finished, &attachments,
                         [&attachments, generation, fileId, destination, error, reportError] {
            if (error->isEmpty() && attachments.dataGeneration() == generation) {
                attachments.rememberLocalFile(
                    fileId, destination);
            }
            reportError(*error);
        });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        worker->start();
        return;
    }

    // QSaveFile inside AttachmentService also prevents partially saved media
    // and handles authentication, redirects and HTTP/server errors.
    attachments.downloadToFile(
        fileId, destination, {}, [&attachments, fileId, destination, reportError](const QString& error) {
            if (error.isEmpty()) {
                attachments.rememberLocalFile(
                    fileId, destination);
            }
            reportError(error);
        });
}

} // namespace Mattermost
