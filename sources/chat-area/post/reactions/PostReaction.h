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
class QFont;
class QMouseEvent;

namespace Ui {
class PostReaction;
}

namespace Mattermost {

class Storage;
class EmojiRegistry;
class UserProfileService;

using BackendPostReaction = QVector<QString>;

class PostReaction: public QWidget
{
    Q_OBJECT
public:
    explicit PostReaction(Storage& storage, EmojiRegistry& registry,
                          const QString& emojiName,
                          const QString& emojiValue,
                          const BackendPostReaction& reactionData,
                          QWidget* parent = nullptr, UserProfileService* profiles = nullptr);
    ~PostReaction();

    void setPresentationFont(const QFont& font);
    void retirePresentation();

signals:
    void clicked(const QString& emojiName);

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    void applyPresentationFont();
    void refreshCountColor();
    void updateToolTip();

    Storage& storage_;
    EmojiRegistry& registry_;
    QString emojiName_;
    QString emojiSource_;
    QString emojiValue_;
    BackendPostReaction reactionData_;
    bool profileLookupFinished_ = false;
    bool retired_ = false;
    Ui::PostReaction* ui_;
};

} /* namespace Mattermost */
