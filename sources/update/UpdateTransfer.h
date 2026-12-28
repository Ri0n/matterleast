// SPDX-License-Identifier: MIT
#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>
#include <functional>

namespace Mattermost {
class UpdateTransfer final : public QObject
{
    Q_OBJECT
public:
    enum class Target { WindowsX64, AndroidArm64, MacArm64, MacX64 };
    explicit UpdateTransfer(Target target, QNetworkAccessManager* network = nullptr)
        : _target(target), _network(network ? network : new QNetworkAccessManager(this)) {}
    ~UpdateTransfer() override;
    static bool safeIdentity(const QString& id);
    void check(const QString& channel);
    void download(const QString& finalPath);
    void cancelDownload();
    QString identity() const { return _identity; }
    QString version() const { return _version; }
    QString sha256() const { return _sha256; }
    qint64 size() const { return _size; }
    qint64 received() const { return _received; }

signals:
    void offered();
    void progressChanged(qint64 received, qint64 total);
    void verified(const QString& path);
    void failed(const QString& reason);

private:
    void downloadBytes(const QUrl& url, int limit,
                       const std::function<void(QByteArray)>& done);
    void manifestReceived(const QByteArray& raw);
    void authenticatedManifest(const QByteArray& raw);

    const Target _target;
    QNetworkAccessManager* const _network;
    QPointer<QNetworkReply> _reply;
    QFile _packageFile;
    QCryptographicHash _digest { QCryptographicHash::Sha256 };
    QByteArray _rawManifest;
    QString _checkChannel;
    QString _identity;
    QString _version;
    QString _sha256;
    QUrl _packageUrl;
    qint64 _size = 0;
    qint64 _received = 0;
};
} // namespace Mattermost
