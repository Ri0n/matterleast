// SPDX-License-Identifier: MIT
#include "BundledCaCertificates.h"

#ifdef MATTERLEAST_HAS_EXTRA_CA
#include <QDir>
#include <QFile>
#include <QResource>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QDebug>

// The resource lives in a static library; explicitly reference its initializer.
static void initExtraCaResources()
{
    Q_INIT_RESOURCE(matterleast_extra_ca);
}
#endif

namespace Mattermost {

bool installBundledCaCertificates()
{
#ifdef MATTERLEAST_HAS_EXTRA_CA
    static const bool resourcesInitialized = [] {
        initExtraCaResources();
        return true;
    }();
    Q_UNUSED(resourcesInitialized);
    if (!QSslSocket::supportsSsl()) {
        qCritical("Cannot install bundled CA certificates: Qt TLS is unavailable");
        return false;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
    qInfo() << "Qt TLS backend:" << QSslSocket::activeBackend()
            << "runtime:" << QSslSocket::sslLibraryVersionString();
#endif

    const QDir dir(QStringLiteral(":/matterleast/extra-ca"));
    const auto files = dir.entryList(QDir::Files);
    if (files.isEmpty()) {
        qCritical("Bundled CA certificate resources are missing");
        return false;
    }

    QList<QSslCertificate> extra;
    for (const auto& name : files) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            qCritical() << "Cannot read bundled CA certificate" << name;
            return false;
        }
        const auto data = file.readAll();
        auto certificates = QSslCertificate::fromData(data, QSsl::Pem);
        const auto beginCount = data.count("-----BEGIN CERTIFICATE-----");
        const auto endCount = data.count("-----END CERTIFICATE-----");
        if (beginCount == 0 && endCount == 0)
            certificates = QSslCertificate::fromData(data, QSsl::Der);
        if (certificates.isEmpty()
            || (beginCount == 0 && (certificates.size() != 1 || certificates.first().toDer() != data))
            || (beginCount != 0 && certificates.size() != beginCount)
            || beginCount != endCount) {
            qCritical() << "Invalid bundled CA certificate" << name;
            return false;
        }
        for (const auto& certificate : certificates) {
            if (!extra.contains(certificate))
                extra.append(certificate);
        }
    }

    auto config = QSslConfiguration::defaultConfiguration();
    auto trusted = config.caCertificates();
    // Setting explicit CAs disables lazy root loading on some Qt TLS backends.
    // Materialize system roots first, preserving existing default additions too.
    const auto system = QSslConfiguration::systemCaCertificates();
    for (const auto& certificate : system) {
        if (!trusted.contains(certificate))
            trusted.append(certificate);
    }
    for (const auto& certificate : extra) {
        if (!trusted.contains(certificate))
            trusted.append(certificate);
    }
    config.setCaCertificates(trusted);
    QSslConfiguration::setDefaultConfiguration(config);
    qInfo() << "Installed bundled CA certificates:" << extra.size();
#endif
    return true;
}

} // namespace Mattermost
