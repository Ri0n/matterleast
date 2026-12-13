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
            QCOMPARE(QCoreApplication::translate("Mattermost::NavigationUiController", "Forward"),
                     QString::fromUtf8("Вперёд"));
            QCOMPARE(QCoreApplication::translate("Mattermost::ForwardPostDialog", "Forward"),
                     QString::fromUtf8("Переслать"));
            QCOMPARE(QCoreApplication::translate("Mattermost::MainWindow", "Muted"),
                     QString::fromUtf8("Заглушённые"));
            QCOMPARE(QCoreApplication::translate("QueuePage", "Muted"),
                     QString::fromUtf8("Заглушённые"));
            QCOMPARE(QCoreApplication::translate("CallPopup", "Muted"),
                     QString::fromUtf8("Микрофон выключен"));
            QCOMPARE(QCoreApplication::translate("Mattermost::MainWindow", "Settings"),
                     QString::fromUtf8("Настройки"));
            QCOMPARE(QCoreApplication::translate("Mattermost::MainWindow", "Help"),
                     QString::fromUtf8("Справка"));
            QCOMPARE(QCoreApplication::translate("ApplicationSettings", "Light"),
                     QString::fromUtf8("Светлая"));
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
