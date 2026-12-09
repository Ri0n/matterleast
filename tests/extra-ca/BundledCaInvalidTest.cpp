// SPDX-License-Identifier: MIT
#include "../../sources/application/BundledCaCertificates.h"

#include <QtTest>
#include <QSslConfiguration>
#include <QSslSocket>

class BundledCaInvalidTest : public QObject {
    Q_OBJECT
private slots:
    void rejectsEntireInvalidBundle()
    {
        QVERIFY(QSslSocket::supportsSsl());
        const auto previous = QSslConfiguration::defaultConfiguration();
        QVERIFY(!Mattermost::installBundledCaCertificates());
        QVERIFY(QSslConfiguration::defaultConfiguration() == previous);
    }
};
QTEST_GUILESS_MAIN(BundledCaInvalidTest)
#include "BundledCaInvalidTest.moc"
