// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>
#include <QNetworkReply>
#include <QtQml/qqmlregistration.h>
#include "backend/AttachmentService.h"

namespace Mattermost {
// Own the private, temporary video file only while its gallery page is active.
class MobileVideoSource : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* service READ service WRITE setService NOTIFY serviceChanged)
    Q_PROPERTY(QString fileId READ fileId WRITE setFileId NOTIFY fileIdChanged)
    Q_PROPERTY(QUrl source READ source NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    using QObject::QObject;
    ~MobileVideoSource() override;
    QObject* service() const { return _service.data(); }
    void setService(QObject*);
    QString fileId() const { return _id; }
    void setFileId(const QString&);
    QUrl source() const { return _source; }
    bool loading() const { return _loading; }
    QString error() const { return _error; }
    Q_INVOKABLE void retry();
signals:
    void serviceChanged();
    void fileIdChanged();
    void changed();
private:
    void reset();
    void schedule();
    QPointer<AttachmentService> _service;
    QPointer<QNetworkReply> _reply;
    QTemporaryDir _directory;
    QString _id;
    QUrl _source;
    QString _error;
    quint64 _generation = 0;
    bool _loading = false;
    bool _scheduled = false;
};
}
