// SPDX-License-Identifier: MIT
#pragma once
#include "StorageProfile.h"
#include <QDir>
#include <QStandardPaths>

namespace Mattermost {
inline QString defaultDownloadLocation()
{
    const auto downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return QDir(downloads.isEmpty() ? QDir::homePath() : downloads)
        .filePath(StorageProfile::current().downloadFolder());
}
}
