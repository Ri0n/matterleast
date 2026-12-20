/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. If not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <QDialog>
#include <QList>
#include <QString>
#include <QVector>
class QKeySequenceEdit;

class QShowEvent;
class QListWidget;
class QStackedWidget;
namespace SettingsForm { class Form; }

namespace Ui {
class SettingsWindow;
}

namespace Mattermost {

class Account;
class NotificationExceptions;

class SettingsWindow : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsWindow(QWidget *parent = nullptr, bool messageSoundControl = false,
                            const QList<Account*>& accounts = {});
    ~SettingsWindow();
public:
    void applyNewSettings ();

protected:
    void accept() override;
    void reject() override;
    void showEvent(QShowEvent* event) override;

private:
    Ui::SettingsWindow *ui;

    void addSettingsPage(QWidget* page, const QString& title);
    QListWidget* sections_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    SettingsForm::Form* applicationSettings_ = nullptr;
    QVector<QKeySequenceEdit*> shortcutEditors_;
    NotificationExceptions* exceptions_ = nullptr;
    bool pluginsPageAdded_ = false;
};

} /* namespace Mattermost */
