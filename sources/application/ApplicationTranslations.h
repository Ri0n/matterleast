// SPDX-License-Identifier: MIT
#pragma once

#include <QLocale>
#include <QTranslator>

namespace Mattermost {

// Owned by the frontend for its entire lifetime, before services and UI.
class ApplicationTranslations final
{
public:
    explicit ApplicationTranslations(const QLocale& locale = QLocale::system());

private:
    QTranslator _translator;
};

} // namespace Mattermost
