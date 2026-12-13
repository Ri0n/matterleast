// SPDX-License-Identifier: MIT
#include "ApplicationTranslations.h"

#include <QCoreApplication>
#include <QDir>
#include <QStringList>

namespace Mattermost {

ApplicationTranslations::ApplicationTranslations(const QLocale& locale)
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
    if (languages.isEmpty())
        languages.append(locale.name());
    QStringList tried;
    for (auto language : languages) {
        language.replace(QLatin1Char('-'), QLatin1Char('_'));
        // Try the exact tag, Qt's canonical language/territory and the
        // language alone (e.g. ru_Cyrl_RU -> ru_RU -> ru).
        const QString canonical = QLocale(language).name();
        const QString base = language.section(QLatin1Char('_'), 0, 0);
        if (base == QLatin1String("en") || base == QLatin1String("C"))
            return; // Source language is an intentional preferred fallback.
        for (const auto& candidate : {language, canonical, base}) {
            if (candidate == QLatin1String("C") || tried.contains(candidate))
                continue;
            tried.append(candidate);
            for (const auto& root : roots) {
                const auto file = QDir(root).filePath(candidate
                    + QStringLiteral("/LC_MESSAGES/matterleast.qm"));
                if (_translator.load(file) && !_translator.isEmpty()) {
                    QCoreApplication::installTranslator(&_translator);
                    return;
                }
            }
        }
    }
}

} // namespace Mattermost
