/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 */

#include "OutgoingPostCreator.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QTextCursor>

#include "AttachmentImageDialog.h"
#include "LocalAttachmentMarkdown.h"
#include "OutgoingAttachmentList.h"

namespace Mattermost {
void OutgoingPostCreator::insertImages()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        tr("Insert image"),
        QString(),
        tr("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.svg);;All files (*)"));
    attachFiles(files, true);
}

// Only explicit user actions come here. Draft recovery and outbox retries
// already have their final paths and must never open another editor.
void OutgoingPostCreator::attachFiles(QStringList files, bool insertMarkdown)
{
    if (files.isEmpty() || !canAttachMimeFiles()) return;
    if (files.size() == 1 && !QImageReader::imageFormat(files.first()).isEmpty()) {
        editImage(files.first(), {}, insertMarkdown);
    } else if (insertMarkdown) {
        insertImageFiles(files);
    } else {
        createAttachmentList(files);
    }
}

void OutgoingPostCreator::editImage(const QString& path, const QImage& image, bool insertMarkdown)
{
    if (!canAttachMimeFiles()) return;
    auto* dialog = new AttachmentImageDialog(this, path, image);
    connect(dialog, &QDialog::accepted, this,
            [this, dialog, insertMarkdown, generation = sessionGeneration_,
             target = channel, root = root_id, editing = postToEdit] {
        if (generation != sessionGeneration_ || target != channel || root != root_id
            || editing != postToEdit
            || !canAttachMimeFiles()) return;
        const QString file = dialog->takeFile();
        if (file.isEmpty()) return;
        QStringList files {file};
        if (insertMarkdown)
            insertImageFiles(files);
        else
            createAttachmentList(files);
    });
    dialog->open();
}

void OutgoingPostCreator::insertImageFiles(QStringList files)
{
    const int previousCount = attachmentList
        ? static_cast<int>(attachmentList->attachments().size()) : 0;
    createAttachmentList(files);
    if (!attachmentList) {
        return;
    }

    const QList<OutgoingAttachmentItem> items = attachmentList->attachments();
    const int itemCount = static_cast<int>(items.size());
    if (previousCount >= itemCount) {
        return;
    }

    QStringList snippets;
    for (int index = previousCount; index < itemCount; ++index) {
        const OutgoingAttachmentItem& item = items.at(index);
        snippets.push_back(LocalAttachmentMarkdown::image(
            QFileInfo(item.path).fileName(), item.id, index));
    }

    QTextCursor cursor = textCursor();
    cursor.beginEditBlock();
    cursor.insertText(snippets.join(QLatin1Char('\n')));
    cursor.endEditBlock();
    setTextCursor(cursor);
    setFocus();
}

void OutgoingPostCreator::syncInlineImageAttachmentReferences(
    const QString& removedAttachmentId)
{
    const QString markdown = toPlainText();
    const QList<LocalAttachmentMarkdown::ImageReference> references =
        LocalAttachmentMarkdown::imageReferences(markdown);
    if (references.isEmpty()) {
        return;
    }

    QHash<QString, int> indexes;
    if (attachmentList) {
        const QList<OutgoingAttachmentItem> items = attachmentList->attachments();
        int deliveredIndex = 0;
        for (const OutgoingAttachmentItem& item : items) {
            // fileRemoved is emitted immediately before the QTreeWidgetItem is
            // deleted, so compute the post-removal ordering explicitly.
            if (!removedAttachmentId.isEmpty()
                && item.id == removedAttachmentId) {
                continue;
            }
            indexes.insert(item.id, deliveredIndex++);
        }
    }

    QTextCursor editCursor(document());
    editCursor.beginEditBlock();
    for (auto it = references.crbegin(); it != references.crend(); ++it) {
        const LocalAttachmentMarkdown::ImageReference& reference = *it;
        if (!removedAttachmentId.isEmpty()
            && reference.attachmentId == removedAttachmentId) {
            editCursor.setPosition(reference.markdownStart);
            editCursor.setPosition(
                reference.markdownStart + reference.markdownLength,
                QTextCursor::KeepAnchor);
            editCursor.removeSelectedText();
            continue;
        }

        const auto indexIt = indexes.constFind(reference.attachmentId);
        if (indexIt == indexes.constEnd()
            || indexIt.value() == reference.attachmentIndex) {
            continue;
        }

        editCursor.setPosition(reference.uriStart);
        editCursor.setPosition(
            reference.uriStart + reference.uriLength,
            QTextCursor::KeepAnchor);
        editCursor.insertText(LocalAttachmentMarkdown::uri(
            reference.attachmentId, indexIt.value()));
    }
    editCursor.endEditBlock();
}

} // namespace Mattermost
