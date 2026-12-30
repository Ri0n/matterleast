/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <QImage>
#include <QPixmap>
#include <QString>
#include <QWidget>

class MediaNavigationSource;

namespace Ui {
class AttachedImageFile;
}

namespace Mattermost {

class AttachmentService;
class BackendFile;
class BackendPost;
class AbstractPostSource;

class AttachedImageFile: public QWidget {
    Q_OBJECT

public:
    explicit AttachedImageFile (AttachmentService& attachments, const BackendFile& file, const QString& authorName, QWidget *parent = nullptr);
    ~AttachedImageFile();

    const QString& imageFileId() const { return fileId; }
    QImage displayedImage() const;
    QSize previewAspectSize() const;
    int previewWidthHint(int availableWidth) const;
    void setTileSize(const QSize& size);
    void setAvailableWidth(int width);
    void saveImageAs();
    static MediaNavigationSource* createGallery(AttachmentService& service, AbstractPostSource* source,
                                                const BackendPost* post, const BackendFile& selected,
                                                QWidget* borrowedPlayer, QWidget* origin);
    static bool tryOpenMedia(AttachmentService& attachments, const BackendFile& file, QWidget* owner);
    static void openPreview(AttachmentService& attachments, const QString& fileId,
                            const QString& name, const QString& author,
                            const QString& mimeType, const QString& extension, QWidget* owner,
                            QWidget* borrowedPlayer = nullptr, bool fullscreen = false);

    // Copies the original file, falling back to an already rendered image when
    // the original cannot be downloaded or decoded.
    static void copyFileImageToClipboard(AttachmentService& attachments,
                                         const QString& fileId,
                                         const QImage& fallback);
private:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void setPreviewPixmap(QPixmap pixmap);
    void showPreviewFallback(bool notify = true);
    void updatePreviewPixmap(bool notify = true);
    void updateTilePreview();
    QSize previewFitSize(int width) const;
signals:
	void dimensionsChanged ();

private:
    Ui::AttachedImageFile*	ui;
    QString                     fileId;
    QString                     fileName;
    QString                     fileAuthor;
    QString                     fileMimeType;
    QString                     fileExtension;
    QPixmap                     sourcePixmap;
    QSize                       metadataSize;
    QSize                       tileSize;
    int                         availableWidth = QWIDGETSIZE_MAX;
    QPoint                      _pressPosition;
    AttachmentService& attachments;
};

} /* namespace Mattermost */
