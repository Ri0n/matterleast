// SPDX-License-Identifier: MIT
#include <QtTest>
#include "application/ApplicationTranslations.h"
#include "options/MLOptions.h"
#include "Settings.h"

using namespace Mattermost;

class ApplicationTranslationTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        // Use the same isolated native settings scope convention as MLOptionsTest.
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("application-translation-test"));
        auto* options = MLOptions::instance();
        if (options->contains(INTERFACE_LANGUAGE))
            options->setValue(INTERFACE_LANGUAGE, QString::fromLatin1(INTERFACE_LANGUAGE_DEFAULT));
    }

    void cleanupTestCase()
    {
        auto* options = MLOptions::instance();
        options->setValue(INTERFACE_LANGUAGE, QString::fromLatin1(INTERFACE_LANGUAGE_DEFAULT));
        QVERIFY(options->persistenceHealthy());
    }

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
            QCOMPARE(QCoreApplication::translate("ApplicationSettings", "Maximum managed download storage"),
                     QString::fromUtf8("Лимит места для скачанных файлов"));
            QCOMPARE(QCoreApplication::translate("Mattermost::SettingsWindow", "Managed downloads"),
                     QString::fromUtf8("Управление загрузками"));
            QCOMPARE(QCoreApplication::translate("Mattermost::SettingsWindow", "Used: %1"),
                     QString::fromUtf8("Занято: %1"));
            QCOMPARE(QCoreApplication::translate("QObject", "%1 files — %2"),
                     QString::fromUtf8("Файлов: %1 — %2"));
            QCOMPARE(QCoreApplication::translate("SettingsPopup", "Recheck storage"),
                     QString::fromUtf8("Проверить загрузки"));
            QCOMPARE(QCoreApplication::translate("AttachmentDownloadIndex", "Cannot open the download index"),
                     QString::fromUtf8("Не удалось открыть индекс загрузок"));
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

    void manualLanguageOverridesLocale()
    {
        {
            ApplicationTranslations russian(QLocale(QStringLiteral("en_US")), QStringLiteral("ru"));
            QCOMPARE(QCoreApplication::translate("Main", "Channels"), QString::fromUtf8("Каналы"));
            QCOMPARE(QCoreApplication::translate("ApplicationSettings", "Language (after restart)"),
                     QString::fromUtf8("Язык (после перезапуска)"));
        }
        {
            ApplicationTranslations english(QLocale(QStringLiteral("ru_RU")), QStringLiteral("en"));
            QCOMPARE(QCoreApplication::translate("Main", "Channels"), QStringLiteral("Channels"));
        }
        ApplicationTranslations automatic(QLocale(QStringLiteral("ru_BY")), QStringLiteral("system"));
        QCOMPARE(QCoreApplication::translate("Main", "Channels"), QString::fromUtf8("Каналы"));
    }

    void persistedSelectionCanReturnToAutomatic()
    {
        auto* options = MLOptions::instance();
        const auto key = QString::fromLatin1(INTERFACE_LANGUAGE);
        const auto read = [&] {
            return options->value<QString>(key, QString::fromLatin1(INTERFACE_LANGUAGE_DEFAULT));
        };
        QString systemText;
        {
            ApplicationTranslations automatic(QLocale::system(), QStringLiteral("system"));
            systemText = QCoreApplication::translate("Main", "Channels");
        }
        const auto choose = [&](const QString& language) {
            options->setValue(key, language);
            QCOMPARE(read(), language);
            QVERIFY(options->persistenceHealthy());
        };
        QCOMPARE(read(), QStringLiteral("system"));
        choose(QStringLiteral("ru"));
        {
            ApplicationTranslations translations;
            QCOMPARE(QCoreApplication::translate("Main", "Channels"), QString::fromUtf8("Каналы"));
            choose(QStringLiteral("en"));
            // A persisted edit takes effect only on the next startup.
            QCOMPARE(QCoreApplication::translate("Main", "Channels"), QString::fromUtf8("Каналы"));
        }
        {
            ApplicationTranslations translations;
            QCOMPARE(QCoreApplication::translate("Main", "Channels"), QStringLiteral("Channels"));
        }
        choose(QStringLiteral("system"));
        ApplicationTranslations translations;
        QCOMPARE(QCoreApplication::translate("Main", "Channels"), systemText);
    }
};

QTEST_GUILESS_MAIN(ApplicationTranslationTest)
#include "ApplicationTranslationTest.moc"
