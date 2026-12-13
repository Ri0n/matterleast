// SPDX-License-Identifier: MIT
#include <QtTest>
#include "application/ApplicationTranslations.h"

using namespace Mattermost;

class ApplicationTranslationTest final : public QObject
{
    Q_OBJECT
private slots:
    void loadsCompiledCatalogAndFallsBack()
    {
        QCOMPARE(QCoreApplication::translate("ApplicationSettings", "Attachments"),
                 QStringLiteral("Attachments"));
        {
            ApplicationTranslations translations(QLocale(QStringLiteral("ru_RU")));
            QCOMPARE(QCoreApplication::translate("ApplicationSettings", "Attachments"),
                     QString::fromUtf8("Вложения"));
            QCOMPARE(QCoreApplication::translate("Main", "Channels"),
                     QString::fromUtf8("Каналы"));
            QCOMPARE(QCoreApplication::translate("CallPopup", "%n participant(s)", nullptr, 21),
                     QString::fromUtf8("21 участник"));
            QCOMPARE(QCoreApplication::translate("CallPopup", "%n participant(s)", nullptr, 2),
                     QString::fromUtf8("2 участника"));
            QCOMPARE(QCoreApplication::translate("CallPopup", "%n participant(s)", nullptr, 5),
                     QString::fromUtf8("5 участников"));
        }
        QCOMPARE(QCoreApplication::translate("ApplicationSettings", "Attachments"),
                 QStringLiteral("Attachments"));
        ApplicationTranslations english(QLocale(QStringLiteral("en_US")));
        QCOMPARE(QCoreApplication::translate("Main", "Channels"), QStringLiteral("Channels"));
    }
};

QTEST_GUILESS_MAIN(ApplicationTranslationTest)
#include "ApplicationTranslationTest.moc"
