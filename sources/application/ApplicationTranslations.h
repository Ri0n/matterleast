// SPDX-License-Identifier: MIT
#pragma once

#include <QLocale>
#include <QTranslator>

namespace Mattermost {

// Owned by the frontend for its entire lifetime, before services and UI.
class ApplicationTranslations final
{
public:
    ApplicationTranslations();
    explicit ApplicationTranslations(const QLocale& locale, const QString& language = {});

private:
    QTranslator _translator;
};

} // namespace Mattermost
