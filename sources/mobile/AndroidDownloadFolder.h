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
public:
    AndroidDownloadFolder();
    QString label() const;
    Q_INVOKABLE void choose();
    Q_INVOKABLE void clear();
    static QString selectedFolder();
    static AttachmentDownloadIndex::ProviderDocument exportFile(
        const QString& folder, const QString& path, const QString& name);
    static bool restoreFile(const QString& folder,
                            const AttachmentDownloadIndex::ProviderDocument& document,
                            const QString& path);
    static bool openFile(const QString& folder, const QString& uri);
signals:
    void changed();
};

} // namespace Mattermost
