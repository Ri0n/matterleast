// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>
#include <QNetworkReply>
#include <QtQml/qqmlregistration.h>
#include <memory>
#include "backend/AttachmentService.h"

namespace Mattermost {
// One explicitly opened file. Reuse account-owned saved destinations;
// otherwise own a private streamed original for the active presentation.
class MobileFileSource : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* service READ service WRITE setService NOTIFY serviceChanged)
    Q_PROPERTY(QString fileId READ fileId WRITE setFileId NOTIFY fileChanged)
    Q_PROPERTY(QString fileName READ fileName WRITE setFileName NOTIFY fileChanged)
    Q_PROPERTY(qint64 fileSize READ fileSize WRITE setFileSize NOTIFY fileChanged)
    Q_PROPERTY(QUrl source READ source NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(qreal progress READ progress NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool saving READ saving NOTIFY changed)
    Q_PROPERTY(bool defaultSaveAvailable READ defaultSaveAvailable NOTIFY changed)
public:
    using QObject::QObject;
    ~MobileFileSource() override;
    QObject* service() const { return _service.data(); }
    void setService(QObject*);
    QString fileId() const { return _id; }
    void setFileId(const QString&);
    QString fileName() const { return _name; }
    void setFileName(const QString&);
    qint64 fileSize() const { return _size; }
    void setFileSize(qint64);
    QUrl source() const { return _source; }
    bool loading() const { return _loading; }
    qreal progress() const { return _progress; }
    QString error() const { return _error; }
    bool saving() const { return _saving; }
    Q_INVOKABLE void retry();
    Q_INVOKABLE void updateMetadata(const QUrl& source, const QVariantMap& changes);
    Q_INVOKABLE QUrl suggestedSaveUrl() const;
    bool defaultSaveAvailable() const;
    Q_INVOKABLE bool saveDefault();
    Q_INVOKABLE bool saveAs(const QUrl& destination);
    Q_INVOKABLE bool openExternal();
    Q_INVOKABLE QVariantMap textPreview(const QString& mime) const;
signals:
    void serviceChanged();
    void fileChanged();
    void changed();
    void saved(const QString& error);
private:
    void reset();
    void schedule();
    bool startSave(const QUrl& destination, const QString& folder, bool openAfter = false);
    void loadOriginal(quint64 generation);
#ifdef Q_OS_ANDROID
    QString _providerFolder;
    QString _providerUri;
#endif
    QPointer<AttachmentService> _service;
    QPointer<QNetworkReply> _reply;
    std::shared_ptr<QTemporaryDir> _directory;
    QString _id;
    QString _name;
    qint64 _size = -1;
    QUrl _source;
    QString _error;
    quint64 _generation = 0;
    qreal _progress = 0;
    bool _loading = false;
    bool _saving = false;
    bool _scheduled = false;
};
}
