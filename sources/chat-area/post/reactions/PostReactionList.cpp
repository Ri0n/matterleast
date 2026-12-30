/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "PostReactionList.h"

#include <QEvent>
#include <QResizeEvent>
#include <QTimer>

#include "PostReaction.h"
#include "ui/FlowLayout.h"

namespace Mattermost {

PostReactionList::PostReactionList(Storage& storage, EmojiRegistry& registry, QWidget* parent)
    : QWidget(parent)
    , storage_(storage)
    , registry_(registry)
{
    new FlowLayout(this, 0, 4);
}

QSize PostReactionList::sizeHint() const
{
    // Let short bubbles grow to fit one row, without making that width
    // a minimum when the viewport or the thread summary limits space.
    QSize hint(0, 0);
    for (int i = 0; i < layout()->count(); ++i) {
        const auto chip = layout()->itemAt(i)->sizeHint();
        hint.rwidth() += chip.width() + (i ? layout()->spacing() : 0);
        hint.setHeight(qMax(hint.height(), chip.height()));
    }
    return hint;
}

void PostReactionList::retirePresentation()
{
    for (auto* reaction : findChildren<PostReaction*>(QString(), Qt::FindDirectChildrenOnly))
        reaction->retirePresentation();
}

void PostReactionList::addReaction(const QString& emojiName,
                                   const QString& emojiValue,
                                   const BackendPostReaction& reactionData,
                                   UserProfileService* profiles)
{
    auto* reaction = new PostReaction(
        storage_, registry_, emojiName, emojiValue, reactionData, this, profiles);
    reaction->setPresentationFont(font());
    connect(reaction, &PostReaction::clicked,
            this, &PostReactionList::reactionClicked);
    layout()->addWidget(reaction);
    setMinimumHeight(qMax(minimumHeight(), reaction->minimumHeight()));
    updateGeometry();
}

void PostReactionList::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (event->size().width() != event->oldSize().width())
        updateRowHeight();
}

void PostReactionList::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        for (auto* chip : findChildren<PostReaction*>(QString(), Qt::FindDirectChildrenOnly))
            chip->setPresentationFont(font());
        layout()->invalidate();
        updateRowHeight();
    }
}

void PostReactionList::updateRowHeight()
{
    // LongListWidget also measures the settled minimum height of the post.
    const int height = layout()->heightForWidth(width());
    if (height != minimumHeight()) {
        setMinimumHeight(height);
        // Let the parent layout settle before the timeline commits geometry.
        QTimer::singleShot(0, this, &PostReactionList::dimensionsChanged);
    }
}

} /* namespace Mattermost */
