#pragma once

#include <QApplication>
#include <QPalette>
#include <QVariant>

namespace Mattermost {
inline constexpr char SelectionColorProperty[] = "_matterleast_selectionColor";

inline constexpr char HoverColorProperty[] = "_matterleast_hoverColor";

inline QColor hoverColor()
{
    return qApp->property(HoverColorProperty).value<QColor>();
}

inline QColor selectionColor()
{
    return qApp->property(SelectionColorProperty).value<QColor>();
}

inline QColor selectionBackground(const QPalette& palette)
{
    const auto focus = selectionColor();
    return focus.isValid() ? focus : palette.color(QPalette::Highlight);
}
}
