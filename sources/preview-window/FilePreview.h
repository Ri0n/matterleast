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

#ifndef FILEPREVIEW_H
#define FILEPREVIEW_H

#include <functional>

#include <QDialog>
#include <QImage>
#include <QPixmap>
#include <QPoint>
#include <QSize>

class QResizeEvent;
class QWheelEvent;
class QKeyEvent;

namespace Ui {
class FilePreview;
}

namespace Mattermost  {

struct FilePreviewData {
	QByteArray 			fileContents;
	QString				fileName;
	QString				fileAuthor;
};

class FilePreview: public QDialog {
    Q_OBJECT
public:
    using SaveCallback = std::function<void(const QString&)>;

    explicit FilePreview (const FilePreviewData& file, QWidget *parent = nullptr);
    FilePreview(const QImage& image,
                const QString& fileName,
                const QString& fileAuthor,
                QWidget* parent = nullptr,
                SaveCallback saveCallback = {});
    ~FilePreview();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QSize fitImageSize(const QSize& availableSize, bool allowUpscale) const;
    QSize initialImageAreaSize() const;
    void updateDisplayedPixmap(const QSize& availableSize);
    void showContextMenu(const QPoint& pos);

    Ui::FilePreview* ui;
    QPixmap sourcePixmap;
    qreal zoomFactor = 1.0;
    QPoint panOffset;
    QPoint dragPosition;
    bool dragging = false;
    QString fileName;
    SaveCallback saveCallback;
};

} /* namespace Mattermost */

#endif // FILEPREVIEW_H
