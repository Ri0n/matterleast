#pragma once

#include <list>

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>

#include "backend/types/BackendFile.h"

class QNetworkReply;
class QProgressDialog;
class QWidget;

namespace Mattermost {

class AttachmentService;

// The transfer is account-owned, not PostWidget-owned: virtualized posts can
// leave the viewport while saving multiple files to a chosen directory.
class AttachmentBatchSave final : public QObject
{
public:
    // Snapshot file metadata before the modal directory picker runs: a
    // virtualized PostWidget may disappear inside its nested event loop.
    static void chooseFolderAndSave(AttachmentService& attachments,
                                    std::list<BackendFile> files,
                                    QWidget* parent = nullptr);

private:
    AttachmentBatchSave(AttachmentService& attachments, std::list<BackendFile> files,
                        QString directory);
    ~AttachmentBatchSave() override;
    void startNext();
    void finish();
    void cancel();

    AttachmentService& _attachments;
    std::list<BackendFile> _files;
    QString _directory;
    QStringList _errors;
    QSet<QString> _reservedNames;
    QPointer<QProgressDialog> _dialog;
    QPointer<QNetworkReply> _reply;
    int _completed = 0;
    int _saved = 0;
    bool _cancelled = false;
    bool _finished = false;
};

} // namespace Mattermost
