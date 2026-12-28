#include "WindowsUpdateController.h"

#ifdef Q_OS_WIN
#include "WindowsZipInstaller.h"
#include "UpdateTrustPolicy.h"
#include "UpdateVersionPolicy.h"
#include "options/MLOptions.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QThread>
#include <QVersionNumber>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <appmodel.h>

namespace Mattermost {
namespace {
bool packagedByStore()
{
    UINT32 length = 0;
    const LONG result = GetCurrentPackageFamilyName(&length, nullptr);
    return result != APPMODEL_ERROR_NO_PACKAGE;
}

QString activeChannel()
{
    const QString configured = MLOptions::instance()->value<QString>(
        QStringLiteral("updates/channel"), defaultUpdateChannelName());
    return configured == QLatin1String("nightly")
        ? QStringLiteral("nightly") : QStringLiteral("stable");
}
} // namespace

WindowsUpdateController::WindowsUpdateController(QObject* parent)
    : QObject(parent)
{
    // .../versions/<id>/MatterLeast/bin/matterleast.exe
    QDir path(QCoreApplication::applicationDirPath());
    const bool versioned = path.dirName() == QLatin1String("bin")
        && path.cdUp() && path.dirName() == QLatin1String("MatterLeast")
        && path.cdUp() && UpdateTransfer::safeIdentity(path.dirName());
    const QString runningIdentity = versioned ? path.dirName() : QString();
    const bool validRoot = versioned
        && path.cdUp() && path.dirName() == QLatin1String("versions")
        && path.cdUp();
    if (!validRoot || packagedByStore() || !updateChecksCompiled())
        return;

    _root = path.absolutePath();
    if (!installedLayout() || currentIdentity().compare(runningIdentity, Qt::CaseInsensitive) != 0)
        return; // Do not update from an emergency rollback / stale runtime.

    connect(&_transfer, &UpdateTransfer::failed, this,
            [this](const QString& error) { setState(State::Failed, error); });
    connect(&_transfer, &UpdateTransfer::offered, this, &WindowsUpdateController::offerReceived);
    connect(&_transfer, &UpdateTransfer::progressChanged, this, &WindowsUpdateController::progressChanged);
    connect(&_transfer, &UpdateTransfer::verified, this, &WindowsUpdateController::startPreparing);

    setState(State::Idle);
    restorePrepared();

    _periodic.setInterval(6 * 60 * 60 * 1000);
    connect(&_periodic, &QTimer::timeout, this, [this] { check(true); });
    _periodic.start();
    QTimer::singleShot(20000, this, [this] { check(true); });
}

bool WindowsUpdateController::installedLayout() const
{
    return QFileInfo::exists(QDir(_root).filePath(QStringLiteral("MatterLeastLauncher.exe")))
        && QFileInfo::exists(QDir(_root).filePath(QStringLiteral("versions")));
}

QString WindowsUpdateController::currentIdentity() const
{
    QFile pointer(QDir(_root).filePath(QStringLiteral("current.version")));
    if (!pointer.open(QIODevice::ReadOnly)) return {};
    const QString id = QString::fromUtf8(pointer.read(256)).trimmed();
    return UpdateTransfer::safeIdentity(id) ? id : QString();
}

QString WindowsUpdateController::checkChannel() const
{
    return isBusy() && !_checkChannel.isEmpty() ? _checkChannel : activeChannel();
}

QDateTime WindowsUpdateController::lastCheckTime() const
{
    const QString value = MLOptions::instance()->value<QString>(
        QStringLiteral("updates/lastCheck/%1/time").arg(checkChannel()));
    return QDateTime::fromString(value, Qt::ISODate);
}

QString WindowsUpdateController::lastCheckResult() const
{
    return MLOptions::instance()->value<QString>(
        QStringLiteral("updates/lastCheck/%1/result").arg(checkChannel()));
}

void WindowsUpdateController::recordCheckResult(const QString& result)
{
    const QString channel = _checkChannel.isEmpty() ? activeChannel() : _checkChannel;
    MLOptions::instance()->setValue(
        QStringLiteral("updates/lastCheck/%1/time").arg(channel),
        QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    MLOptions::instance()->setValue(
        QStringLiteral("updates/lastCheck/%1/result").arg(channel), result);
    emit checkHistoryChanged();
}

void WindowsUpdateController::setState(State state, const QString& error)
{
    _state = state;
    _error = error;
    if (state == State::Failed)
        recordCheckResult(error);
    emit stateChanged(state);
    if (state == State::Failed && !_automatic)
        emit errorOccurred(error);
}

void WindowsUpdateController::checkNow()
{
    check(false);
}

void WindowsUpdateController::check(bool automatic)
{
    if (automatic && !MLOptions::instance()->value<bool>(
            QStringLiteral("updates/automatic"), true)) return;

    if (!updateChecksCompiled() || !installedLayout() || _state == State::Unavailable) {
        if (!automatic) {
            emit errorOccurred(tr("Updates are unavailable for this installation. "
                                  "Launch MatterLeast via MatterLeastLauncher.exe "
                                  "from a versioned installation. Windows Store builds "
                                  "and legacy installations cannot self-update."));
        }
        return;
    }
    if (_state == State::Checking || _state == State::Downloading
        || _state == State::Preparing) {
        if (!automatic)
            emit errorOccurred(tr("An update check or download is already in progress."));
        return;
    }

    _automatic = automatic;
    _checkChannel = activeChannel();
    setState(State::Checking);
    if (!automatic)
        emit manualCheckStarted();
    _transfer.check(_checkChannel);
}

void WindowsUpdateController::offerReceived()
{
    const QString channel = _checkChannel;
    const QString id = _transfer.identity();
    const QString version = _transfer.version();
    const QString installed = currentIdentity();
    if (installed.isEmpty()) {
        setState(State::Failed, tr("Missing installed version pointer"));
        return;
    }
    const QVersionNumber running = QVersionNumber::fromString(
        QCoreApplication::applicationVersion());
    const QVersionNumber available = QVersionNumber::fromString(version);
    // A completed manual check must always report its result, including a
    // same-version/downgrade response. Automatic checks remain silent.
    const auto noUpdate = [this, channel, version, id] {
        const QString description = tr(
            "No updates available on the %1 channel.\n"
            "Installed version: %2\n"
            "Latest published version: %3 (%4)")
            .arg(channel, QCoreApplication::applicationVersion(), version, id);
        recordCheckResult(description);
        setState(State::Idle);
        if (!_automatic)
            emit noUpdateAvailable(description);
    };
    // A packaged nightly has the manifest buildId as its installed identity.
    // Never fetch the same build, even if the user changes the update channel.
    if (updateAlreadyCurrentOrOlder(channel, installed, id, running, available)) {
        noUpdate();
        return;
    }
    recordCheckResult(tr("Update found: %1 (%2)").arg(version, id));
    _identity = id;
    _sha256 = _transfer.sha256();
    const QString prepared = QDir(_root).filePath(
        QStringLiteral("versions/%1/MatterLeast/bin/MatterLeastUpdater.exe").arg(id));
    if (QFileInfo::exists(prepared)) {
        setState(State::Ready);
        emit updatePrepared(id);
        return;
    }
    setState(State::Downloading);
    _transfer.download(QDir(_root).filePath(QStringLiteral("staging/%1.zip").arg(id)));
}

void WindowsUpdateController::startPreparing(const QString& verifiedPackagePath)
{
    setState(State::Preparing);
    const QString root = _root, identity = _identity;
    const QPointer<WindowsUpdateController> self(this);
    QThread* thread = QThread::create([self, verifiedPackagePath, root, identity] {
        QString reason;
        const bool ok = prepareWindowsUpdateZip(verifiedPackagePath, root, identity, &reason);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, identity, ok, reason] {
            if (!self || self->_identity != identity) return;
            if (!ok) {
                self->setState(State::Failed, reason);
                return;
            }
            QJsonObject manifest {
                { QStringLiteral("identity"), identity },
                { QStringLiteral("sha256"), self->_sha256 }
            };
            QSaveFile output(QDir(self->_root).filePath(QStringLiteral("staging/prepared.json")));
            if (!output.open(QIODevice::WriteOnly)
                || output.write(QJsonDocument(manifest).toJson(QJsonDocument::Compact)) < 0
                || !output.commit()) {
                self->setState(State::Failed, self->tr("Cannot preserve prepared update state"));
                return;
            }
            self->setState(State::Ready);
            emit self->updatePrepared(identity);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void WindowsUpdateController::restorePrepared()
{
    QFile file(QDir(_root).filePath(QStringLiteral("staging/prepared.json")));
    if (!file.open(QIODevice::ReadOnly)) return;
    const QJsonDocument doc = QJsonDocument::fromJson(file.read(4096));
    if (!doc.isObject()) return;
    const QString id = doc.object().value(QStringLiteral("identity")).toString();
    if (!UpdateTransfer::safeIdentity(id) || id == currentIdentity()) return;
    if (!QFileInfo::exists(QDir(_root).filePath(
            QStringLiteral("versions/%1/MatterLeast/bin/MatterLeastUpdater.exe").arg(id)))) return;
    _identity = id;
    setState(State::Ready);
    emit updatePrepared(id);
}

void WindowsUpdateController::startUpdateAndRestart()
{
    if (!canApply() || !UpdateTransfer::safeIdentity(_identity) || _root.isEmpty()) return;
    const QString exe = QDir(_root).filePath(
        QStringLiteral("versions/%1/MatterLeast/bin/MatterLeastUpdater.exe").arg(_identity));
    if (!QFileInfo::exists(exe)) {
        setState(State::Failed, tr("Prepared update helper has disappeared"));
        return;
    }
    const QStringList args = {
        QStringLiteral("--root"), _root,
        QStringLiteral("--target"), _identity,
        QStringLiteral("--wait-pid"),
        QString::number(QCoreApplication::applicationPid())
    };
    if (!QProcess::startDetached(exe, args, QFileInfo(exe).absolutePath())) {
        setState(State::Failed, tr("Could not launch version switcher"));
        return;
    }
    QCoreApplication::quit();
}

} // namespace Mattermost
#endif // Q_OS_WIN
