/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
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

#include <QDesktopServices>
#include "chat-area/post/MessageContentWidget.h"
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QPainter>
#include <QPalette>
#include <QPaintEvent>
#include <QPointer>
#include <QStandardPaths>
#include <QClipboard>
#include <QGuiApplication>
#include <QStyle>
#include <QToolButton>
#include <QHBoxLayout>
#include <QUrl>
#include <QSaveFile>
#include <QNetworkReply>

#include "Settings.h"
#include "AttachedBinaryFile.h"
#include "AttachmentPresentation.h"
#include "AttachmentSaveFile.h"
#include "ui_AttachedBinaryFile.h"
#include "backend/AttachmentService.h"
#include "backend/types/BackendFile.h"
#include "options/DownloadLocation.h"
#include "options/MLOptions.h"

namespace Mattermost {

AttachedBinaryFile::AttachedBinaryFile(AttachmentService& attachments, const BackendFile& file, QWidget* parent)
    : QWidget(parent)
    , ui(new Ui::AttachedBinaryFile)
    , _attachments(&attachments)
    , _fileId(file.id)
    , _fileName(file.name)
{
    ui->setupUi(this);
    ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
    ui->verticalLayout_2->setAlignment(Qt::AlignTop);
    ui->metadataLabel->setTextFormat(Qt::RichText);
    ui->metadataLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ui->metadataLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    ui->metadataLabel->setWordWrap(true);
    ui->downloadedLabel->clear();
    ui->downloadedLabel->hide();
    ui->downloadedLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ui->downloadedLabel->setWordWrap(true);
    ui->downloadedLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ui->downloadedLabel->setTextFormat(Qt::PlainText);
    ui->downloadButton->setText({});
    ui->downloadButton->setIcon(style()->standardIcon(QStyle::SP_DialogSaveButton));
    ui->downloadButton->setToolTip(tr("Download file"));
    ui->downloadButton->setFixedSize(30, 30);
    ui->openButton->setText({});
    ui->openButton->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
    ui->openButton->setToolTip(tr("Open file"));
    ui->openButton->setFixedSize(30, 30);

    auto* revealButton = new QToolButton(this);
    revealButton->setIcon(style()->standardIcon(QStyle::SP_DirOpenIcon));
    revealButton->setToolTip(tr("Show in file manager"));
    revealButton->setFixedSize(30, 30);
    revealButton->setEnabled(false);
    ui->horizontalLayout_3->insertWidget(2, revealButton);
    connect(revealButton, &QToolButton::clicked, this, [this] {
        AttachmentPresentation::revealFile(downloadedPath);
    });
    auto* cancelButton = new QToolButton(this);
    cancelButton->setIcon(style()->standardIcon(QStyle::SP_DialogCancelButton));
    cancelButton->setToolTip(tr("Cancel download"));
    cancelButton->setFixedSize(30, 30);
    cancelButton->hide();
    ui->horizontalLayout_3->insertWidget(3, cancelButton);
    connect(cancelButton, &QToolButton::clicked, this, [this] {
        if (_downloadReply) _downloadReply->abort();
    });


    setFileMetadata(file);

    const QString fileId = file.id;
    const QString fileName = file.name;
    const qint64 fileSize = static_cast<qint64>(file.size);
    const auto detectExistingDownload = [this, &attachments, fileId, fileSize, revealButton] {
        const QString known = attachments.localFilePath(fileId, fileSize);
        if (known.isEmpty()) {
            if (!downloadedPath.isEmpty()) {
                downloadedPath.clear();
                ui->downloadedLabel->hide();
                revealButton->setEnabled(false);
                emit dimensionsChanged();
            }
            return;
        }
        downloadedPath = known;
        ui->downloadedLabel->setText(downloadedPath);
        ui->downloadedLabel->setToolTip(tr("Select and copy the saved file path"));
        ui->downloadedLabel->show();
        revealButton->setEnabled(true);
        emit dimensionsChanged();
    };
    connect(&attachments, &AttachmentService::localFileSaved, this,
        [fileId, detectExistingDownload](const QString& id) {
            if (id == fileId) detectExistingDownload();
        });
    detectExistingDownload();
    const auto updateSession = [this, &attachments, cancelButton] {
        if (!attachments.online() && !cancelButton->isHidden()) {
            _downloadReply.clear();
            cancelButton->hide();
            ui->downloadedLabel->setText(tr("Download interrupted"));
            emit dimensionsChanged();
        }
        ui->downloadButton->setEnabled(attachments.online() && !_downloadReply);
        ui->openButton->setEnabled(!_downloadReply);
    };
    connect(&attachments, &AttachmentService::sessionChanged, this, updateSession);
    connect(&attachments, &AttachmentService::accountDataCleared, this, detectExistingDownload);
    updateSession();

    const auto transfer = [this, &attachments, fileId, fileName, fileSize, mime = file.mimeType, cancelButton,
                           detectExistingDownload, updateSession](bool openAfter) {
        if (_downloadReply) return;
        detectExistingDownload();
        if (!downloadedPath.isEmpty()) {
            if (openAfter && !MessageContentWidget::openPlainTextFile(downloadedPath, mime, this)
                && !QDesktopServices::openUrl(QUrl::fromLocalFile(downloadedPath)))
                QMessageBox::warning(this, tr("Open failed"), downloadedPath);
            return;
        }
        const QString directory = MLOptions::instance()
            ->value<QString>(DOWNLOAD_LOCATION, defaultDownloadLocation());
        ui->downloadButton->setEnabled(false);
        ui->openButton->setEnabled(false);
        cancelButton->show();
        ui->downloadedLabel->setText(tr("Downloading…"));
        ui->downloadedLabel->show();
        emit dimensionsChanged();
        const QPointer<AttachedBinaryFile> self(this);
        _downloadReply = attachments.downloadManagedFile(
            fileId, fileName, fileSize, directory,
            [self](qint64 received, qint64 total) {
                if (self && total > 0)
                    self->ui->downloadedLabel->setText(
                        self->tr("Downloading: %1 / %2")
                            .arg(QLocale::system().formattedDataSize(received))
                            .arg(QLocale::system().formattedDataSize(total)));
            },
            [self, openAfter, mime, cancelButton, detectExistingDownload, updateSession](
                const QString& path, const QString& error) {
                if (self) {
                    self->_downloadReply.clear();
                    cancelButton->hide();
                    updateSession();
                    if (error.isEmpty()) {
                        detectExistingDownload();
                    } else {
                        self->ui->downloadedLabel->setText(self->tr("Download failed: %1").arg(error));
                        self->ui->downloadedLabel->show();
                    }
                    emit self->dimensionsChanged();
                }
                // The explicit Open request survives eviction of its message row.
                if (error.isEmpty() && openAfter && !path.isEmpty()
                    && !MessageContentWidget::openPlainTextFile(path, mime, self.data())
                    && !QDesktopServices::openUrl(QUrl::fromLocalFile(path)) && self) {
                    QMessageBox::warning(self, self->tr("Open failed"), path);
                }
            });
    };
    connect(ui->openButton, &QPushButton::clicked, this, [transfer] { transfer(true); });
    connect(ui->downloadButton, &QPushButton::clicked, this,
        [this, transfer] {
            if (MLOptions::instance()->value<bool>(DOWNLOAD_ASK, DOWNLOAD_ASK_DEFAULT))
                saveAttachmentAs();
            else
                transfer(false);
        });
}

AttachedBinaryFile::~AttachedBinaryFile()
{
    // The account service owns the transfer, not the virtualized card.
    delete ui;
}

void AttachedBinaryFile::saveAttachmentAs()
{
    if (_attachments && !_downloadReply)
        AttachmentSaveFile::chooseAndSave(*_attachments, _fileId, _fileName, this);
}

void AttachedBinaryFile::paintEvent(QPaintEvent* event)
{
    QWidget::paintEvent(event);

    QPainter painter(this);
    painter.fillRect(QRect(0, 0, 3, height()),
                     palette().color(QPalette::Highlight));
}

void AttachedBinaryFile::setFileMetadata(const BackendFile& file)
{
    const auto presentation = AttachmentPresentation::describeFile(file.name);
    const QString displaySize = QLocale::system().formattedDataSize(
        file.size, 2, QLocale::DataSizeTraditionalFormat);
    // A single label owns all metadata lines, so the font metrics and
    // inter-line spacing are identical regardless of the post's width.
    ui->metadataLabel->setText(
        tr("<b>File:</b> %1<br/><b>Type:</b> %2<br/><b>Size:</b> %3")
            .arg(file.name.toHtmlEscaped(),
                 presentation.mimeTypeName.toHtmlEscaped(),
                 displaySize.toHtmlEscaped()));

    const QPixmap pixmap = presentation.icon.pixmap(QSize(64, 64));
    // QLabel's fixed size policy uses its device-independent pixmap size
    // hint. The raw pixel size would allocate extra space on HiDPI screens.
    ui->fileIcon->setPixmap(pixmap);
    ui->fileIcon->setVisible(!pixmap.isNull());
}

} /* namespace Mattermost */
