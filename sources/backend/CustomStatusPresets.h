#pragma once

#include <QCoreApplication>
#include <QVector>
#include "types/BackendUserProps.h"

namespace Mattermost {

struct CustomStatusPreset {
    QString id;
    BackendUserCustomStatus status;
};

inline QVector<CustomStatusPreset> customStatusPresets()
{
    // Keep the existing desktop translation context and object-name IDs.
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("Mattermost::CustomStatusEditorDialog", text);
    };
    return {
        {QStringLiteral("Meeting"), {QStringLiteral("calendar"), tr(QT_TRANSLATE_NOOP("Mattermost::CustomStatusEditorDialog", "In a meeting")), QStringLiteral("one_hour"), {}}},
        {QStringLiteral("Lunch"), {QStringLiteral("hamburger"), tr(QT_TRANSLATE_NOOP("Mattermost::CustomStatusEditorDialog", "Out for lunch")), QStringLiteral("thirty_minutes"), {}}},
        {QStringLiteral("Sick"), {QStringLiteral("sneezing_face"), tr(QT_TRANSLATE_NOOP("Mattermost::CustomStatusEditorDialog", "Out sick")), QStringLiteral("today"), {}}},
        {QStringLiteral("Home"), {QStringLiteral("house"), tr(QT_TRANSLATE_NOOP("Mattermost::CustomStatusEditorDialog", "Working from home")), QStringLiteral("today"), {}}},
        {QStringLiteral("Vacation"), {QStringLiteral("palm_tree"), tr(QT_TRANSLATE_NOOP("Mattermost::CustomStatusEditorDialog", "On a vacation")), QStringLiteral("this_week"), {}}}
    };
}

inline bool isRecentCustomStatusPreset(const BackendUserCustomStatus& preset,
                                       const QVector<BackendUserCustomStatus>& recent)
{
    for (const auto& status : recent)
        if (status.text == preset.text)
            return true;
    return false;
}

} // namespace Mattermost
