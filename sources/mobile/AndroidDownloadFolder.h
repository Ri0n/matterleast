// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QString>
#include "backend/AttachmentDownloadIndex.h"

namespace Mattermost {

// Android grants directory access to the installation, not to a server
// account. The provider URI is not a filesystem path or a portable setting.
class AndroidDownloadFolder final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString label READ label NOTIFY changed)
    Q_PROPERTY(QString storageUsage READ storageUsage NOTIFY changed)
    Q_PROPERTY(bool checking READ checking NOTIFY changed)
    Q_PROPERTY(QString storageStatus READ storageStatus NOTIFY changed)
public:
    AndroidDownloadFolder();
    QString label() const;
    QString storageUsage() const;
    bool checking() const { return _checking; }
    QString storageStatus() const { return _storageStatus; }
    Q_INVOKABLE void refreshUsage() { emit changed(); }
    Q_INVOKABLE void recheckStorage();
    Q_INVOKABLE void choose();
    Q_INVOKABLE void clear();
    static QString selectedFolder();
    static AttachmentDownloadIndex::ProviderDocument exportFile(
        const QString& folder, const QString& path, const QString& name, qint64 expectedSize);
    static bool restoreFile(const QString& folder,
                            const AttachmentDownloadIndex::ProviderDocument& document,
                            const QString& path);
    static bool openFile(const QString& folder, const QString& uri);
signals:
    void changed();
private:
    bool _checking = false;
    QString _storageStatus;
};

} // namespace Mattermost
