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

#include "FilePreview.h"
#include "ui_FilePreview.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QClipboard>
#include <QMenu>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QResizeEvent>
#include <QScreen>
#include <QSizePolicy>
#include <QStandardPaths>
#if QT_VERSION < QT_VERSION_CHECK(6,0,0)
#include <QDesktopWidget>
#endif

namespace Mattermost  {

FilePreview::FilePreview(const FilePreviewData& file, QWidget* parent)
    : FilePreview(
          QImage::fromData(file.fileContents),
          file.fileName,
          file.fileAuthor,
          parent,
          [contents = file.fileContents](const QString& destination) {
              QFile output(destination);
              if (!output.open(QIODevice::WriteOnly)) {
                  qWarning() << "Cannot save image to" << destination << ":"
                             << output.errorString();
                  return;
              }
              output.write(contents);
          })
{
}

FilePreview::FilePreview(const QImage& image,
                         const QString& fileName,
                         const QString& fileAuthor,
                         QWidget* parent,
                         SaveCallback saveCallback)
    : QDialog(parent)
    , ui(new Ui::FilePreview)
    , fileName(fileName)
    , saveCallback(std::move(saveCallback))
{
    ui->setupUi(this);
    setWindowTitle(fileName + " [" + fileAuthor + "] - Mattermost");

    sourcePixmap = QPixmap::fromImage(image);
    ui->fileContents->setScaledContents(false);
    ui->fileContents->setAlignment(Qt::AlignCenter);
    ui->fileContents->setMinimumSize(1, 1);
    ui->fileContents->setSizePolicy(QSizePolicy::Expanding,
                                    QSizePolicy::Expanding);
    ui->fileContents->installEventFilter(this);
    ui->fileContents->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->fileContents, &QWidget::customContextMenuRequested,
            this, &FilePreview::showContextMenu);

    const QSize imageArea = initialImageAreaSize();
    resize(imageArea);
    updateDisplayedPixmap(imageArea);
}

FilePreview::~FilePreview()
{
    delete ui;
}

QSize FilePreview::fitImageSize(const QSize& availableSize,
                                bool allowUpscale) const
{
    if (sourcePixmap.isNull() || availableSize.isEmpty()) {
        return QSize(1, 1);
    }

    QSize fitted = sourcePixmap.size();
    fitted.scale(availableSize.expandedTo(QSize(1, 1)), Qt::KeepAspectRatio);

    // Initial presentation should never blow a small source up to screen size.
    // Once the user explicitly enlarges the window, however, use the whole
    // available area just like an ordinary image viewer.
    if (!allowUpscale
        && (fitted.width() > sourcePixmap.width()
            || fitted.height() > sourcePixmap.height())) {
        fitted = sourcePixmap.size();
    }

    return fitted.expandedTo(QSize(1, 1));
}

QSize FilePreview::initialImageAreaSize() const
{
#if QT_VERSION < QT_VERSION_CHECK(6,0,0)
    const QRect screenGeometry = QApplication::desktop()->screenGeometry(
        const_cast<FilePreview*>(this));
#else
    QScreen* targetScreen = screen();
    if (!targetScreen) {
        targetScreen = QGuiApplication::primaryScreen();
    }
    const QRect screenGeometry = targetScreen
        ? targetScreen->availableGeometry()
        : QRect(0, 0, 1024, 768);
#endif

    const QSize bounds(
        std::max(240, qRound(screenGeometry.width() * 0.9)),
        std::max(180, qRound(screenGeometry.height() * 0.8)));
    return fitImageSize(bounds, false);
}

void FilePreview::updateDisplayedPixmap(const QSize& availableSize)
{
    if (!ui || !ui->fileContents || sourcePixmap.isNull()) {
        return;
    }

    const QSize fitted = fitImageSize(availableSize, true);
    const QSizeF scaled = QSizeF(fitted) * zoomFactor;
    const int maxX = qMax(0, qRound((scaled.width() - availableSize.width()) / 2));
    const int maxY = qMax(0, qRound((scaled.height() - availableSize.height()) / 2));
    panOffset.setX(qBound(-maxX, panOffset.x(), maxX));
    panOffset.setY(qBound(-maxY, panOffset.y(), maxY));
    if (!dragging)
        ui->fileContents->setCursor(maxX || maxY ? Qt::OpenHandCursor : Qt::ArrowCursor);

    if (!maxX && !maxY) {
        ui->fileContents->setPixmap(sourcePixmap.scaled(
            scaled.toSize().expandedTo(QSize(1, 1)), Qt::KeepAspectRatio,
            Qt::SmoothTransformation));
        return;
    }

    // Render only the visible area: a large zoom must not allocate a
    // full-size scaled copy of a high-resolution original.
    const qreal dpr = ui->fileContents->devicePixelRatioF();
    QPixmap visible((QSizeF(availableSize) * dpr).toSize());
    visible.setDevicePixelRatio(dpr);
    visible.fill(Qt::transparent);
    QPainter painter(&visible);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QPointF origin((availableSize.width() - scaled.width()) / 2 + panOffset.x(),
                         (availableSize.height() - scaled.height()) / 2 + panOffset.y());
    painter.drawPixmap(QRectF(origin, scaled), sourcePixmap, QRectF(sourcePixmap.rect()));
    painter.end();
    ui->fileContents->setPixmap(visible);
}

void FilePreview::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    if (!event) {
        return;
    }

    updateDisplayedPixmap(event->size());
}

void FilePreview::wheelEvent(QWheelEvent* event)
{
    if (!(event->modifiers() & Qt::ControlModifier) || sourcePixmap.isNull()) {
        QDialog::wheelEvent(event);
        return;
    }
    const int delta = event->angleDelta().y();
    if (delta) {
        zoomFactor = qBound(qreal(0.1), zoomFactor * std::pow(1.2, delta / 120.0), qreal(16));
        updateDisplayedPixmap(ui->fileContents->size());
    }
    event->accept();
}

void FilePreview::keyPressEvent(QKeyEvent* event)
{
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_0) {
        zoomFactor = 1.0;
        panOffset = {};
        updateDisplayedPixmap(ui->fileContents->size());
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

bool FilePreview::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != ui->fileContents)
        return QDialog::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::Wheel: {
        auto* wheel = static_cast<QWheelEvent*>(event);
        if (!(wheel->modifiers() & Qt::ControlModifier)) break;
        wheelEvent(wheel);
        return wheel->isAccepted();
    }
    case QEvent::MouseButtonPress: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton
            || ui->fileContents->cursor().shape() != Qt::OpenHandCursor) break;
        dragging = true;
        dragPosition = mouse->pos();
        ui->fileContents->setCursor(Qt::ClosedHandCursor);
        return true;
    }
    case QEvent::MouseMove: {
        if (!dragging) break;
        auto* mouse = static_cast<QMouseEvent*>(event);
        panOffset += mouse->pos() - dragPosition;
        dragPosition = mouse->pos();
        updateDisplayedPixmap(ui->fileContents->size());
        return true;
    }
    case QEvent::MouseButtonRelease:
        if (dragging && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            dragging = false;
            updateDisplayedPixmap(ui->fileContents->size());
            return true;
        }
        break;
    case QEvent::UngrabMouse:
        if (dragging) {
            dragging = false;
            updateDisplayedPixmap(ui->fileContents->size());
        }
        break;
    default:
        break;
    }
    return QDialog::eventFilter(watched, event);
}

void FilePreview::showContextMenu(const QPoint& pos)
{
    if (!ui || !ui->fileContents) {
        return;
    }

    QMenu menu(this);
    QAction* copyAction = menu.addAction(tr("Copy image"), this, [this] {
        if (!sourcePixmap.isNull()) {
            // Copy original pixels, never the screen-scaled preview.
            QGuiApplication::clipboard()->setImage(sourcePixmap.toImage());
        }
    });
    copyAction->setEnabled(!sourcePixmap.isNull());
    if (saveCallback) {
    menu.addAction(tr("Save As…"), this, [this] {
        const QString downloadDir =
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        const QString suggestedPath =
            QDir(downloadDir).filePath(fileName);
        const QString destination = QFileDialog::getSaveFileName(
            this,
            tr("Save image as…"),
            suggestedPath);
        if (!destination.isEmpty() && saveCallback) {
            saveCallback(destination);
        }
    });
    }
    menu.exec(ui->fileContents->mapToGlobal(pos));
}

} /* namespace Mattermost */
