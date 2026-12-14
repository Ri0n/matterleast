// SPDX-License-Identifier: MIT
#include "ApplicationTranslations.h"
#include "Settings.h"
#include "options/MLOptions.h"

#include <QCoreApplication>
#include <QDir>
#include <QLoggingCategory>
#include <QStringList>

namespace Mattermost {

namespace {
Q_LOGGING_CATEGORY(translationsLog, "mattermost.translations")
}

ApplicationTranslations::ApplicationTranslations()
    : ApplicationTranslations(QLocale::system(), MLOptions::instance()->value<QString>(
          INTERFACE_LANGUAGE, QString::fromLatin1(INTERFACE_LANGUAGE_DEFAULT)))
{
}

ApplicationTranslations::ApplicationTranslations(const QLocale& locale, const QString& language)
{
#ifdef MATTERLEAST_LOCALE_FROM_BINDIR
    const QDir executable(QCoreApplication::applicationDirPath());
    const QStringList roots{
        executable.filePath(QStringLiteral(MATTERLEAST_LOCALE_FROM_BINDIR)),
        executable.filePath(QStringLiteral("locale"))
    };
#else
    const QStringList roots{QStringLiteral(":/matterleast/locale")};
#endif
    auto languages = locale.uiLanguages();
    qCInfo(translationsLog) << "Locale:" << locale.name()
        << "UI languages:" << languages << "Preference:" << language;
    if (language == QLatin1String("en") || language == QLatin1String("ru"))
        languages = QStringList{language};
    else if (languages.isEmpty())
        languages.append(locale.name());
    QStringList tried;
    for (auto language : languages) {
        language.replace(QLatin1Char('-'), QLatin1Char('_'));
        // Try the exact tag, Qt's canonical language/territory and the
        // language alone (e.g. ru_Cyrl_RU -> ru_RU -> ru).
        const QString canonical = QLocale(language).name();
        const QString base = language.section(QLatin1Char('_'), 0, 0);
        if (base == QLatin1String("en")) {
            qCInfo(translationsLog) << "Using source language (English)";
            return;
        }
        if (base == QLatin1String("C"))
            continue; // C is not a UI language preference.
        for (const auto& candidate : {language, canonical, base}) {
            if (candidate == QLatin1String("C") || tried.contains(candidate))
                continue;
            tried.append(candidate);
            for (const auto& root : roots) {
                const auto file = QDir(root).filePath(candidate
                    + QStringLiteral("/LC_MESSAGES/matterleast.qm"));
                if (_translator.load(file) && !_translator.isEmpty()) {
                    QCoreApplication::installTranslator(&_translator);
                    qCInfo(translationsLog) << "Loaded catalog:" << candidate;
                    return;
                }
            }
        }
    }
    if (language == QLatin1String("ru"))
        qCWarning(translationsLog) << "Requested Russian catalog unavailable; using English";
    else
        qCInfo(translationsLog) << "No matching catalog; using English. Tried:" << tried;
}

} // namespace Mattermost
