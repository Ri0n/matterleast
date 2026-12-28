// SPDX-License-Identifier: MIT
#include "AndroidUpdates.h"
#include "options/MLOptions.h"
#include "update/UpdateTrustPolicy.h"
#include "update/UpdateVersionPolicy.h"

#include <QDir>
#include <QGuiApplication>
#include <QJniObject>
#include <QStandardPaths>

namespace Mattermost {
namespace {
constexpr auto installer = "io/github/ri0n/matterleast/ApkInstaller";
constexpr int interval = 6 * 60 * 60 * 1000;

bool unmeteredWifi()
{
    return QJniObject::callStaticMethod<jboolean>(installer, "unmeteredWifi",
        "(Landroid/content/Context;)Z", QNativeInterface::QAndroidApplication::context().object());
}
}

AndroidUpdates::AndroidUpdates(QObject* parent) : QObject(parent)
{
    _path = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                .filePath(QStringLiteral("updates/MatterLeast.apk"));
    QFile::remove(_path);
    QFile::remove(_path + QStringLiteral(".part"));
    connect(&_transfer, &UpdateTransfer::offered, this, &AndroidUpdates::onOffer);
    connect(&_transfer, &UpdateTransfer::failed, this, &AndroidUpdates::finish);
    connect(&_transfer, &UpdateTransfer::progressChanged, this, [this](qint64 bytes, qint64 total) {
        const QString message = tr("Downloading update… %1%").arg(bytes * 100 / total);
        if (_status == message) return;
        _status = message;
        emit changed();
    });
    connect(&_transfer, &UpdateTransfer::verified, this, [this] {
        _ready = true;
        finish(tr("Ready to install %1").arg(_transfer.identity()));
        emit notifyUser();
    });
    connect(&_poll, &QTimer::timeout, this, &AndroidUpdates::pollInstall);
    auto* periodic = new QTimer(this);
    connect(periodic, &QTimer::timeout, this, [this] { check(true); });
    periodic->start(interval);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) check(true);
    });
    QTimer::singleShot(20000, this, [this] { check(true); });
}

bool AndroidUpdates::automatic() const { return MLOptions::instance()->value<bool>(QStringLiteral("apkUpdates/automatic"), true); }
bool AndroidUpdates::wifi() const { return MLOptions::instance()->value<bool>(QStringLiteral("apkUpdates/wifi"), true); }
bool AndroidUpdates::nightly() const
{
    return MLOptions::instance()->value<bool>(QStringLiteral("apkUpdates/nightly"), defaultUpdateChannelName() == QStringLiteral("nightly"));
}

void AndroidUpdates::setAutomatic(bool enabled)
{
    MLOptions::instance()->setValue(QStringLiteral("apkUpdates/automatic"), enabled);
    emit changed();
}

void AndroidUpdates::setWifi(bool enabled)
{
    MLOptions::instance()->setValue(QStringLiteral("apkUpdates/wifi"), enabled);
    emit changed();
}

void AndroidUpdates::setNightly(bool enabled)
{
    if (_busy || enabled == nightly()) return;
    MLOptions::instance()->setValue(QStringLiteral("apkUpdates/nightly"), enabled);
    _available = _ready = false;
    QFile::remove(_path);
    finish({});
}

void AndroidUpdates::finish(const QString& message)
{
    _busy = false;
    _status = message;
    emit changed();
}

void AndroidUpdates::checkNow() { check(false); }

void AndroidUpdates::check(bool background)
{
    if (_busy || _ready) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const QString key = nightly() ? QStringLiteral("apkUpdates/lastNightly") : QStringLiteral("apkUpdates/lastStable");
    const auto elapsed = now - MLOptions::instance()->value<qint64>(key);
    if (background && (!automatic() || qGuiApp->applicationState() != Qt::ApplicationActive
                       || (elapsed >= 0 && elapsed < interval))) return;
    MLOptions::instance()->setValue(key, now);
    _background = background;
    _available = false;
    _busy = true;
    _status = tr("Checking for updates…");
    emit changed();
    _transfer.check(nightly() ? QStringLiteral("nightly") : QStringLiteral("stable"));
}

void AndroidUpdates::onOffer()
{
    const QString id = _transfer.identity();
    const QString channel = nightly() ? QStringLiteral("nightly") : QStringLiteral("stable");
    if (updateAlreadyCurrentOrOlder(channel, QStringLiteral(MATTERLEAST_ANDROID_INSTALL_ID), id,
            QVersionNumber::fromString(QCoreApplication::applicationVersion()).normalized(),
            QVersionNumber::fromString(_transfer.version()).normalized())) {
        finish(tr("No updates available"));
        return;
    }
    if (_background && MLOptions::instance()->value<QString>(QStringLiteral("apkUpdates/skip/") + channel) == id) {
        finish(tr("Skipped %1").arg(id));
        return;
    }
    _available = true;
    finish(tr("Update available: %1").arg(id));
    if (!_background || !automatic() || qGuiApp->applicationState() != Qt::ApplicationActive) return;
    if (wifi() && unmeteredWifi()) {
        auto* monitor = new QTimer(this);
        connect(monitor, &QTimer::timeout, this, [this] {
            if (!unmeteredWifi()) _transfer.cancelDownload();
        });
        connect(&_transfer, &UpdateTransfer::verified, monitor, &QObject::deleteLater);
        connect(&_transfer, &UpdateTransfer::failed, monitor, &QObject::deleteLater);
        monitor->start(1000);
        download();
    } else {
        emit notifyUser();
    }
}

void AndroidUpdates::skip()
{
    if (_busy || !_available) return;
    MLOptions::instance()->setValue(nightly() ? QStringLiteral("apkUpdates/skip/nightly")
                                          : QStringLiteral("apkUpdates/skip/stable"), _transfer.identity());
    _available = _ready = false;
    QFile::remove(_path);
    finish(tr("Skipped %1").arg(_transfer.identity()));
}

void AndroidUpdates::download()
{
    if (_busy || !_available || _ready) return;
    _busy = true;
    _status = tr("Downloading update… %1%").arg(0);
    emit changed();
    _transfer.download(_path);
}

void AndroidUpdates::install()
{
    if (_busy || !_ready) return;
    const auto context = QNativeInterface::QAndroidApplication::context();
    const auto result = QJniObject::callStaticMethod<jint>(installer, "install",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I",
        context.object(), QJniObject::fromString(_path).object(),
        QJniObject::fromString(_transfer.version()).object(),
        QJniObject::fromString(_transfer.sha256()).object());
    if (result == 1) {
        _busy = true;
        _status = tr("Preparing installation…");
        emit changed();
        _poll.start(1000);
    } else if (result == 2) {
        finish(tr("Allow installation from this source, then tap Install again."));
    } else {
        finish(tr("Could not open the Android installer."));
    }
}

void AndroidUpdates::pollInstall()
{
    const auto result = QJniObject::callStaticMethod<jint>(installer, "status", "()I");
    if (result == 1) return;
    _poll.stop();
    if (result == 2) {
        _ready = false;
        QFile::remove(_path);
        finish(tr("APK verification failed. Download the update again."));
    } else {
        finish(tr("Installation cancelled or failed. You can retry."));
    }
}
} // namespace Mattermost
