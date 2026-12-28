// SPDX-License-Identifier: MIT
#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>
#include <unistd.h>

namespace Mattermost {
inline void acknowledgeMacUpdate(QCoreApplication& app)
{
    const auto args = QCoreApplication::arguments();
    const int probeArg = args.indexOf(QStringLiteral("--matterleast-update-stage"));
    if (probeArg >= 0 && probeArg + 1 < args.size()) {
        const auto name = args.at(probeArg + 1);
        const QDir parent(QCoreApplication::applicationDirPath() + QStringLiteral("/../../.."));
        const QFileInfo stage(parent.filePath(name));
        if (name.startsWith(QStringLiteral(".matterleast-")) && name == stage.fileName()
            && stage.isDir() && !stage.isSymLink() && stage.ownerId() == getuid()) {
            const auto acknowledge = [stage] {
                QFile marker(stage.absoluteFilePath() + QStringLiteral("/startup.ok"));
                marker.open(QIODevice::WriteOnly | QIODevice::NewOnly);
            };
            QTimer::singleShot(15000, &app, acknowledge);
            // A deliberate early quit is also a successful startup.
            QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, acknowledge);
        }
    }
}
} // namespace Mattermost
