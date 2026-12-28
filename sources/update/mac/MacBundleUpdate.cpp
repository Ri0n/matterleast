// SPDX-License-Identifier: MIT
#include "../DesktopUpdateController.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>

namespace Mattermost {
namespace {
QString helper(const QString& root)
{
    return root + QStringLiteral("/Contents/MacOS/MatterLeastBundleUpdater");
}
}

bool DesktopUpdateController::installedLayout() const
{
    const QFileInfo app(_root);
    return app.fileName() == QStringLiteral("MatterLeast.app")
        && !_root.startsWith(QStringLiteral("/Volumes/"))
        && !_root.contains(QStringLiteral("/AppTranslocation/"))
        && app.isDir() && QFileInfo(app.absolutePath()).isWritable()
        && QFileInfo(helper(_root)).isExecutable();
}

QString DesktopUpdateController::currentIdentity() const
{
    return QCoreApplication::instance()->property("matterleast-build-id").toString();
}

void DesktopUpdateController::stagePackage()
{
    // Keep the candidate on the same volume for RENAME_SWAP. The private
    // directory belongs to the controller until the detached helper takes over.
    _stage = std::make_unique<QTemporaryDir>(
        QFileInfo(_root).absolutePath() + QStringLiteral("/.matterleast-XXXXXX"));
    if (!_stage->isValid()) {
        setState(State::Failed, _stage->errorString());
        return;
    }
    setState(State::Downloading);
    _transfer.download(_stage->filePath(QStringLiteral("update.dmg")));
}

void DesktopUpdateController::startPreparing(const QString& image)
{
    setState(State::Preparing);
    auto* process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        setState(State::Failed, process->errorString());
        process->deleteLater();
    });
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, process, image](int code, QProcess::ExitStatus status) {
        QFile::remove(image);
        process->deleteLater();
        if (status != QProcess::NormalExit || code != 0) {
            setState(State::Failed, tr("Could not prepare the macOS update. %1")
                .arg(QString::fromUtf8(process->readAll().right(512)).trimmed()));
            return;
        }
        setState(State::Ready);
        emit updatePrepared(_identity);
    });
    const QString script = _root + QStringLiteral("/Contents/Resources/prepare.sh");
    process->start(QStringLiteral("/bin/bash"),
        {script, image, _transfer.version(), QSysInfo::buildCpuArchitecture()});
}

void DesktopUpdateController::startUpdateAndRestart()
{
    if (!canApply() || !_stage || !installedLayout()) return;
    const QStringList args {QString::number(QCoreApplication::applicationPid()), _root, _stage->path()};
    if (!QProcess::startDetached(helper(_root), args, _stage->path())) {
        setState(State::Failed, tr("Could not launch version switcher"));
        return;
    }
    _stage->setAutoRemove(false);
    setState(State::Preparing);
    QCoreApplication::quit();
}
} // namespace Mattermost
