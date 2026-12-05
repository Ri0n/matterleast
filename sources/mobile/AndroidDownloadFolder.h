// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QString>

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
    static bool exportFile(const QString& folder, const QString& path, const QString& name);
signals:
    void changed();
};

} // namespace Mattermost
