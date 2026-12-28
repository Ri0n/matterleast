// SPDX-License-Identifier: MIT
#include "UpdateTransfer.h"
#include "UpdateTrustPolicy.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSharedPointer>
#include <QTimer>
#include <QUrlQuery>

namespace Mattermost {
namespace {
constexpr qint64 MaxPackage = 900LL * 1024 * 1024;
constexpr int MaxManifest = 128 * 1024;
// Metadata is tiny: never leave a manual check waiting for Qt's 120-second
// transfer stall timeout (or an indefinitely active TLS connection).
constexpr int MetadataTimeoutMs = 15000;
constexpr int Protocol = 1;

bool isHttpSuccess(QNetworkReply* reply)
{
    return reply->error() == QNetworkReply::NoError
        && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200
        && reply->url().scheme() == QLatin1String("https");
}

QNetworkRequest requestFor(const QUrl& url)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    request.setRawHeader("Cache-Control", "no-cache, no-store");
    request.setRawHeader("User-Agent", "MatterLeast-Updater/1");
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(120000);
#endif
    return request;
}

} // namespace

bool UpdateTransfer::safeIdentity(const QString& identity)
{
    static const QRegularExpression re(QStringLiteral("^[a-zA-Z0-9][a-zA-Z0-9._-]{0,89}$"));
    return re.match(identity).hasMatch() && identity != QLatin1String("..");
}

UpdateTransfer::~UpdateTransfer()
{
    if (_reply) {
        _reply->disconnect(this);
        _reply->abort();
    }
}

void UpdateTransfer::check(const QString& name)
{
    if (_reply) return;
    _checkChannel = name;
    _identity.clear();
    _received = 0;
    _size = 0;
    const auto channel = _checkChannel == QLatin1String("nightly")
        ? UpdateChannel::Nightly : UpdateChannel::Stable;
    const QUrl original(updateManifestUrl(channel));
    if (!original.isValid() || original.scheme() != QLatin1String("https")) {
        emit failed(tr("No safe update URL is configured"));
        return;
    }

    QUrl url = original;
    // GitHub Release assets are mutable: force a fresh pointer instead of a
    // cached asset URL from a previous update-channel promotion.
    if (url.host() == QLatin1String("github.com")) {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("nocache"),
            QString::number(QDateTime::currentMSecsSinceEpoch()));
        url.setQuery(query);
    }
    downloadBytes(url, MaxManifest, [this](QByteArray json) {
        manifestReceived(json);
    });
}

void UpdateTransfer::downloadBytes(
    const QUrl& url, int limit, const std::function<void(QByteArray)>& done)
{
    QNetworkReply* reply = _network->get(requestFor(url));
    reply->setReadBufferSize(256 * 1024);
    _reply = reply;
    const auto collected = QSharedPointer<QByteArray>::create();
    // A hard wall-clock timeout is necessary for a usable manual check:
    // transferTimeout() only covers inactivity and the connection may never
    // finish when a proxy/TLS handshake stalls.
    QTimer::singleShot(MetadataTimeoutMs, reply, [reply] {
        if (!reply->isFinished()) {
            reply->setProperty("matterleastTimedOut", true);
            reply->abort();
        }
    });
    connect(reply, &QIODevice::readyRead, this, [reply, collected, limit] {
        collected->append(reply->readAll());
        if (collected->size() > limit)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, collected, limit, done] {
        collected->append(reply->readAll());
        if (_reply == reply) _reply.clear();
        const bool valid = isHttpSuccess(reply) && collected->size() <= limit;
        const bool timedOut = reply->property("matterleastTimedOut").toBool();
        const int httpStatus = reply->attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString networkError = reply->errorString();
        const QString host = reply->url().host();
        reply->deleteLater();
        if (!valid) {
            if (timedOut) {
                emit failed(tr("Update server %1 did not respond within %2 seconds. "
                       "Check your connection, proxy or firewall.")
                        .arg(host).arg(MetadataTimeoutMs / 1000));
            } else if (collected->size() > limit) {
                emit failed(tr("Update metadata exceeds the size limit."));
            } else {
                emit failed(tr("Could not fetch update metadata from %1 "
                       "(HTTP %2): %3")
                        .arg(host).arg(httpStatus).arg(networkError));
            }
            return;
        }
        done(*collected);
    });
}

void UpdateTransfer::manifestReceived(const QByteArray& raw)
{
    if (raw.isEmpty()) {
        emit failed(tr("Empty update manifest"));
        return;
    }
    if (!updateManifestSignatureRequired()) {
        authenticatedManifest(raw);
        return;
    }
    _rawManifest = raw;
    const auto channel = _checkChannel == QLatin1String("nightly")
        ? UpdateChannel::Nightly : UpdateChannel::Stable;
    const QUrl signatureUrl(updateManifestUrl(channel) + QStringLiteral(".sig"));
    downloadBytes(signatureUrl, 1024, [this](QByteArray signature) {
        if (!authenticateUpdateManifest(_rawManifest, signature)) {
            emit failed(tr("Update manifest signature verification failed"));
            return;
        }
        authenticatedManifest(_rawManifest);
        _rawManifest.clear();
    });
}

void UpdateTransfer::authenticatedManifest(const QByteArray& raw)
{
    QJsonParseError parseError {};
    const QJsonDocument json = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !json.isObject()) {
        emit failed(tr("Invalid update manifest JSON"));
        return;
    }
    const QJsonObject doc = json.object();
    const QString channel = _checkChannel;
    const QString version = doc.value(QStringLiteral("version")).toString();
    const QString tag = doc.value(QStringLiteral("releaseTag")).toString();
    const QString id = channel == QLatin1String("nightly")
        ? doc.value(QStringLiteral("buildId")).toString() : tag;
    const QJsonObject package = doc.value(QStringLiteral("package")).toObject();
    const QString format = package.value(QStringLiteral("format")).toString();
    const QString urlText = package.value(QStringLiteral("url")).toString();
    const QString sha = package.value(QStringLiteral("sha256")).toString();
    const double size = package.value(QStringLiteral("size")).toDouble(-1);
    const QUrl packageUrl(urlText);
    static const QRegularExpression ver(QStringLiteral("^\\d+\\.\\d+(?:\\.\\d+)?$"));
    static const QRegularExpression hash(QStringLiteral("^[a-f0-9]{64}$"));
    static const QRegularExpression nightly(QStringLiteral(
        "^nightly-\\d{8}-\\d{6}-[a-f0-9]{7,40}$"));
    const bool windows = _target == Target::WindowsX64;
    const bool apk = _target == Target::AndroidArm64;
    const QString platform = windows ? QStringLiteral("windows-x64")
        : apk ? QStringLiteral("android-arm64")
        : _target == Target::MacArm64 ? QStringLiteral("macos-arm64") : QStringLiteral("macos-x86_64");
    const QString expectedFormat = windows ? QStringLiteral("portable-zip")
        : apk ? QStringLiteral("apk") : QStringLiteral("dmg");
    if (doc.value(QStringLiteral("schema")).toInt(-1) != 1
        || doc.value(QStringLiteral("platform")).toString() != platform
        || doc.value(QStringLiteral("channel")).toString() != channel
        || !ver.match(version).hasMatch()
        || (windows && (doc.value(QStringLiteral("minimumLauncherProtocol")).toInt(999) > Protocol
                     || doc.value(QStringLiteral("minimumLauncherProtocol")).toInt(0) < 1))
        || !safeIdentity(id)
        || (channel == QLatin1String("stable") && tag != QStringLiteral("v") + version)
        || (channel == QLatin1String("nightly")
            && (tag != QLatin1String("updates-nightly") || !nightly.match(id).hasMatch()))
        || format != expectedFormat
        || !packageUrl.isValid() || packageUrl.host().isEmpty() || packageUrl.scheme() != QLatin1String("https")
        || !packageUrl.userInfo().isEmpty() || packageUrl.hasFragment()
        || !hash.match(sha).hasMatch() || size < 1024 || size > MaxPackage
        || size != qint64(size)) {
        emit failed(tr("Unsupported or unsafe update manifest"));
        return;
    }
    // The unsigned public build must not take binaries from arbitrary hosts.
    const QString prefix = QStringLiteral("https://github.com/Ri0n/matterleast/releases/download/") + tag + '/';
    const QString build = channel == QLatin1String("nightly") ? version + '-' + id : version;
    const QString suffix = windows ? QStringLiteral("-windows-x64-portable.zip")
                                   : QStringLiteral("-%1.%2").arg(platform, expectedFormat);
    if (!updateManifestSignatureRequired()
        && urlText != prefix + QStringLiteral("matterleast-") + build + suffix) {
        emit failed(tr("Public updates must use the trusted GitHub release namespace"));
        return;
    }
    _identity = id;
    _size = qint64(size);
    _sha256 = sha;
    _packageUrl = packageUrl;
    _version = version;
    emit offered();
}

void UpdateTransfer::cancelDownload()
{
    if (_reply && _packageFile.isOpen()) _reply->abort();
}

void UpdateTransfer::download(const QString& finalPath)
{
    if (_reply || _identity.isEmpty()) return;
    const QString folder = QFileInfo(finalPath).absolutePath();
    if (!QDir().mkpath(folder)) {
        emit failed(tr("Cannot create update staging directory"));
        return;
    }
    _packageFile.setFileName(finalPath + QStringLiteral(".part"));
    if (QFileInfo::exists(_packageFile.fileName())
        && !QFile::remove(_packageFile.fileName())) {
        emit failed(tr("Cannot remove interrupted package download"));
        return;
    }
    if (!_packageFile.open(QIODevice::WriteOnly)) {
        emit failed(tr("Cannot write downloaded update package"));
        return;
    }
    _received = 0;
    _digest.reset();
    QNetworkReply* reply = _network->get(requestFor(_packageUrl));
    reply->setReadBufferSize(256 * 1024);
    _reply = reply;

    connect(reply, &QIODevice::readyRead, this, [this, reply] {
        const QByteArray data = reply->readAll();
        _received += data.size();
        if (_received > _size || _packageFile.write(data) != data.size()) {
            reply->abort();
            return;
        }
        _digest.addData(data);
        emit progressChanged(_received, _size);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, finalPath] {
        if (_reply == reply) _reply.clear();
        const QByteArray last = reply->readAll();
        if (!last.isEmpty()) {
            _received += last.size();
            if (_received <= _size && _packageFile.write(last) == last.size())
                _digest.addData(last);
        }
        const bool httpOk = isHttpSuccess(reply);
        const int httpStatus = reply->attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString networkError = reply->errorString();
        const QString actualSha256 = QString::fromLatin1(_digest.result().toHex());
        const bool sizeOk = _received == _size;
        const bool digestOk = actualSha256 == _sha256;
        const bool ioOk = _packageFile.error() == QFileDevice::NoError
            && _packageFile.flush();
        const QString fileError = _packageFile.errorString();
        reply->deleteLater();
        _packageFile.close();

        QString failure;
        if (!httpOk) {
            failure = tr("Update download failed (HTTP %1): %2")
                .arg(httpStatus).arg(networkError);
        } else if (!sizeOk) {
            failure = tr("Incomplete update download: received %1 of %2 bytes.")
                .arg(_received).arg(_size);
        } else if (!digestOk) {
            failure = tr("Downloaded package SHA-256 mismatch: expected %1, received %2.")
                .arg(_sha256, actualSha256);
        } else if (!ioOk) {
            failure = tr("Cannot write downloaded update package: %1").arg(fileError);
        } else {
            // The package may be left behind by an earlier successful download
            // followed by failed extraction (e.g. Wine without tar.exe).
            // QFile::rename() never overwrites an existing file on Windows.
            // Replace it only *after* verifying the new package's digest.
            if (QFileInfo::exists(finalPath) && !QFile::remove(finalPath)) {
                failure = tr("Cannot replace previously downloaded package: %1")
                    .arg(finalPath);
            } else if (!QFile::rename(_packageFile.fileName(), finalPath)) {
                failure = tr("Cannot finalize verified update package: %1")
                    .arg(finalPath);
            }
        }
        if (!failure.isEmpty()) {
            QFile::remove(_packageFile.fileName());
            emit failed(failure);
            return;
        }
        emit verified(finalPath);
    });
}

} // namespace Mattermost
