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

#pragma once

#include <QVector>
#include <QWidget>

class QEvent;

namespace Ui {
class PostReactionList;
}

namespace Mattermost {

class Storage;
class EmojiRegistry;
class UserProfileService;

using BackendPostReaction = QVector<QString>;

class PostReactionList: public QWidget
{
    Q_OBJECT
public:
    explicit PostReactionList(Storage& storage, EmojiRegistry& registry, QWidget* parent = nullptr);
    ~PostReactionList();
    void retirePresentation();

    void addReaction(const QString& emojiName,
                     const QString& emojiValue,
                     const BackendPostReaction& reactionData,
                     UserProfileService* profiles = nullptr);

signals:
    void reactionClicked(const QString& emojiName);
    void dimensionsChanged();

protected:
    void changeEvent(QEvent* event) override;

private:
    void applyPresentationFont();
    Storage& storage_;
    EmojiRegistry& registry_;
    Ui::PostReactionList* ui_;
};

} /* namespace Mattermost */
