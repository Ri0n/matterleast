/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "OutgoingPostCreator.h"

#include <QDebug>
#include <QImage>
#include <QMimeData>
#include <QPixmap>
#include <memory>
#include "OutgoingAttachmentList.h"
#include "backend/PostLengthPolicy.h"
#include "backend/AttachmentUploadService.h"
#include "backend/types/BackendChannel.h"
#include "backend/Storage.h"

namespace Mattermost {

bool OutgoingPostCreator::attachOversizedPaste(const QString& text)
{
    // Do not copy the document for normal small pastes until checking the
    // complete canonical message (including auto-converted emoji shortcodes).
    if (text.isEmpty() || !canAttachMimeFiles())
        return false;
    const auto existing = messageText();
    std::unique_ptr<QMimeData> selected;
    if (textCursor().hasSelection())
        selected.reset(createMimeDataFromSelection());
    if (!PostLengthPolicy::pasteExceedsLimit(existing, selected ? selected->text() : QString(),
                                           text, maxPostSize()))
        return false;

    if (previewAttachments().size() >= PostLengthPolicy::MaxAttachments) {
        setStatusLabelText(tr("Cannot attach pasted text: attachment limit reached."));
        return false; // Keep normal paste available; Send validates the limit.
    }
    QString error;
    const QString path = AttachmentUploadService::storePastedText(text, error,
        channel ? channel->storage.attachmentLimits() : AttachmentUploadLimits{});
    if (path.isEmpty()) {
        setStatusLabelText(tr("Cannot attach pasted text: %1").arg(error));
        return false;
    }
    QStringList files {path};
    createAttachmentList(files);
    setStatusLabelText(tr("Long pasted text attached as a file."));
    return true;
}

void OutgoingPostCreator::insertFromMimeData(const QMimeData* source)
{
    // File-manager paste and drag/drop both carry text/uri-list. Prefer
    // actual local files even if the MIME data also advertises text or images.
    if (hasLocalFileUrls(source)) {
        attachLocalFiles(source);
        return;
    }

    if (!source || !source->hasImage()) {
        if (source && source->hasText() && attachOversizedPaste(source->text()))
            return;
        MessageTextEditWidget::insertFromMimeData(source);
        return;
    }

    // Keep the attachment set immutable once sendPostButtonAction() has
    // snapshotted it into OutgoingPostData. This mirrors attach-button and
    // drag/drop behaviour while an upload/send is in progress.
    if (isWaitingForPostServerResponse()) {
        qDebug() << "Cannot paste an image while sending a post";
        return;
    }

    const QVariant imageData = source->imageData();
    QImage image;
    if (imageData.canConvert<QImage>()) {
        image = qvariant_cast<QImage>(imageData);
    }
    if (image.isNull() && imageData.canConvert<QPixmap>()) {
        image = qvariant_cast<QPixmap>(imageData).toImage();
    }

    if (image.isNull() || !attachmentParent) {
        // Preserve QTextEdit's normal paste semantics when an advertised image
        // cannot actually be decoded, or when the composer is not initialized.
        MessageTextEditWidget::insertFromMimeData(source);
        return;
    }

    const QString filePath = AttachmentUploadService::newClipboardFilePath();
    if (filePath.isEmpty()) {
        qWarning() << "Cannot create durable directory for pasted image";
        MessageTextEditWidget::insertFromMimeData(source);
        return;
    }

    if (!image.save(filePath, "PNG")) {
        AttachmentUploadService::removeManagedLocalFile(filePath);
        qWarning() << "Cannot encode pasted clipboard image as PNG";
        MessageTextEditWidget::insertFromMimeData(source);
        return;
    }

    QStringList files {filePath};
    createAttachmentList(files);
}

} // namespace Mattermost
