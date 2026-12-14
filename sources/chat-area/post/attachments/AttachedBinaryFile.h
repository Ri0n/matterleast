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

#include <QWidget>
#include <QPointer>

class QPaintEvent;
class QNetworkReply;

namespace Ui {
class AttachedBinaryFile;
}

namespace Mattermost {

class AttachmentService;
class BackendFile;

class AttachedBinaryFile: public QWidget {
    Q_OBJECT

public:
    explicit AttachedBinaryFile (AttachmentService& attachments, const BackendFile& file, QWidget *parent = nullptr);
    ~AttachedBinaryFile();
    void saveAttachmentAs();

signals:
    void dimensionsChanged();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void setFileMetadata(const BackendFile& file);
private:
    Ui::AttachedBinaryFile 	*ui;
    QString					downloadedPath;
    QPointer<QNetworkReply> _downloadReply;
    QPointer<AttachmentService> _attachments;
    QString _fileId;
    QString _fileName;
};

} /* namespace Mattermost */

