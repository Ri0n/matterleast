#include "InteractivePostWidget.h"

#include <utility>

#include <QEasingCurve>
#include <QPainter>
#include <QPalette>
#include <QVariantAnimation>

namespace Mattermost {

namespace {

constexpr int NavigationDurationMs = 3000;
constexpr int UnreadPulseDurationMs = 900;

} // namespace

InteractivePostWidget::InteractivePostWidget(Account& account, BackendPost& post, QWidget* parent,
                                             ChatArea* chatArea)
    : PostWidget(account, post, parent, chatArea)
{
}

void InteractivePostWidget::animateNavigationHighlight(std::function<void()> onCompleted)
{
    if (onCompleted) {
        _navigationHighlightCallbacks.push_back(std::move(onCompleted));
    }
    if (!navigationAnimation) {
        navigationAnimation = new QVariantAnimation(this);
        navigationAnimation->setEasingCurve(QEasingCurve::InOutSine);

        connect(navigationAnimation, &QVariantAnimation::valueChanged,
                this, [this](const QVariant& value) {
            navigationAlpha = value.toInt();
            update();
        });
        connect(navigationAnimation, &QVariantAnimation::finished,
                this, [this] {
            navigationAlpha = 0;
            update();
            auto callbacks = std::move(_navigationHighlightCallbacks);
            _navigationHighlightCallbacks.clear();
            for (auto& callback : callbacks) {
                callback();
            }
        });
    }

    navigationAnimation->stop();
    // The divider can appear or disappear while the same widget survives.
    // Replace the entire curve so earlier peaks cannot leak into a single pulse.
    if (hasUnreadBoundary()) {
        navigationAnimation->setDuration(UnreadPulseDurationMs);
        navigationAnimation->setKeyValues({{0.0, 0}, {0.35, 100}, {1.0, 0}});
    } else {
        navigationAnimation->setDuration(NavigationDurationMs);
        navigationAnimation->setKeyValues({{0.0, 0}, {0.08, 120}, {0.27, 35}, {0.43, 100},
                                           {0.62, 20}, {0.78, 70}, {1.0, 0}});
    }
    navigationAlpha = 0;
    navigationAnimation->start();
}

void InteractivePostWidget::paintEvent(QPaintEvent* event)
{
    PostWidget::paintEvent(event);

    if (navigationAlpha <= 0) {
        return;
    }

    QColor background = palette().color(QPalette::Highlight);
    background.setAlpha(navigationAlpha);
    QPainter painter(this);
    painter.fillRect(rect(), background);
}

} // namespace Mattermost
