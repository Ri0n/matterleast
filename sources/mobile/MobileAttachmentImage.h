// SPDX-License-Identifier: MIT
#pragma once
#include <optional>
#include <QImage>
#include <QPointer>
#include <QUrl>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>
#include "backend/AttachmentService.h"

namespace Mattermost {
class MobileAttachmentImage : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* service READ service WRITE setService NOTIFY serviceChanged)
    Q_PROPERTY(QString fileId READ fileId WRITE setFileId NOTIFY fileIdChanged)
    // Only trusted local draft paths supplied by the controller, not message URLs.
    Q_PROPERTY(QUrl localFile READ localFile WRITE setLocalFile NOTIFY localFileChanged)
    Q_PROPERTY(QUrl externalUrl READ externalUrl WRITE setExternalUrl NOTIFY externalUrlChanged)
    Q_PROPERTY(bool fullSize READ fullSize WRITE setFullSize NOTIFY fullSizeChanged)
    Q_PROPERTY(bool allowOriginal READ allowOriginal WRITE setAllowOriginal NOTIFY allowOriginalChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY statusChanged)
    Q_PROPERTY(QSize imageSize READ imageSize NOTIFY statusChanged)
    Q_PROPERTY(qreal viewScale READ viewScale WRITE setViewScale NOTIFY viewChanged)
    Q_PROPERTY(QPointF viewOffset READ viewOffset WRITE setViewOffset NOTIFY viewChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY statusChanged)
    Q_PROPERTY(bool previewLoadingEnabled READ previewLoadingEnabled WRITE setPreviewLoadingEnabled NOTIFY previewLoadingEnabledChanged)
public:
    explicit MobileAttachmentImage(QQuickItem* parent = nullptr);
    QObject* service() const { return _service.data(); }
    void setService(QObject*);
    QString fileId() const { return _fileId; }
    void setFileId(const QString&);
    QUrl localFile() const { return _localFile; }
    void setLocalFile(const QUrl&);
    QUrl externalUrl() const { return _externalUrl; }
    void setExternalUrl(const QUrl&);
    bool fullSize() const { return _fullSize; }
    void setFullSize(bool);
    bool allowOriginal() const { return _allowOriginal; }
    void setAllowOriginal(bool);
    bool ready() const { return !_image.isNull(); }
    QSize imageSize() const { return _image.size(); }
    qreal viewScale() const { return _viewScale; }
    QPointF viewOffset() const { return _viewOffset; }
    void setViewScale(qreal value);
    void setViewOffset(const QPointF& value);
    bool loading() const { return _loading; }
    bool previewLoadingEnabled() const { return _previewLoadingEnabled; }
    void setPreviewLoadingEnabled(bool enabled);
    void paint(QPainter*) override;
signals:
    void serviceChanged();
    void fileIdChanged();
    void localFileChanged();
    void externalUrlChanged();
    void fullSizeChanged();
    void allowOriginalChanged();
    void statusChanged();
    void viewChanged();
    void previewLoadingEnabledChanged();
private:
    enum Stage { Original, Preview, Thumbnail, Local, External };
    void reset();
    void scheduleLoad();
    void request(Stage, quint64);
    void decoded(Stage, quint64, QImage);
    QPointer<AttachmentService> _service;
    QString _fileId;
    QUrl _localFile;
    QUrl _externalUrl;
    QImage _image;
    qreal _viewScale = 1;
    QPointF _viewOffset;
    quint64 _generation = 0;
    bool _scheduled = false;
    bool _previewLoadingEnabled = true;
    bool _loadPending = true;
    std::optional<Stage> _deferredStage;
    bool _loading = false;
    bool _fullSize = false;
    bool _allowOriginal = false;
};
}
