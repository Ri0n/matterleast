#pragma once

#include "ButtonFeedback.h"

#include <QPushButton>
#include <QStyleOptionButton>

namespace Mattermost {

class CompactPushButton : public QPushButton
{
public:
    using QPushButton::QPushButton;

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (property(MenuFeedbackProperty).toBool() && !selectionColors().menuBackground.isValid()) {
            QPushButton::paintEvent(event);
            return;
        }
        QPainter painter(this);
        const auto feedback = buttonColors(*this);
        paintButtonFeedback(painter, *this, feedback);
        QStyleOptionButton option;
        initStyleOption(&option);
        option.palette.setColor(QPalette::ButtonText, buttonInk(*this, feedback, option.palette.color(QPalette::ButtonText)));
        option.state &= ~(QStyle::State_MouseOver | QStyle::State_Sunken | QStyle::State_Raised);
        style()->drawControl(QStyle::CE_PushButtonLabel, &option, &painter, this);
    }
};

} // namespace Mattermost
