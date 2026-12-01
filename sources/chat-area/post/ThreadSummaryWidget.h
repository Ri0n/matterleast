/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * MatterLeast is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with MatterLeast. If not, see https://www.gnu.org/licenses/.
 */

#pragma once
#include <QPointer>

#include <QWidget>

class QEvent;
class QHBoxLayout;
class QLabel;

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendPost;
class BackendUser;

class ThreadSummaryWidget final : public QWidget
{
    Q_OBJECT
public:
    ThreadSummaryWidget(Backend& backend,
                        BackendChannel& channel,
                        BackendPost& rootPost,
                        QWidget* parent = nullptr, Account* account = nullptr);

    ThreadSummaryWidget(Backend* session, BackendChannel& channel, BackendPost& rootPost,
                        QWidget* parent = nullptr, Account* account = nullptr);
    void setSession(Backend* session);

signals:
    void clicked();

public slots:
    void refresh();

protected:
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void applyPresentationFont();
    void refreshTheme();
    void rebuildParticipantAvatars();
    void watchUser(const BackendUser* user);

    QPointer<Account> _account;
    QPointer<Backend> backend;
    BackendChannel& channel;
    BackendPost& rootPost;
    QHBoxLayout* layout = nullptr;
    QWidget* chip = nullptr;
    QHBoxLayout* chipLayout = nullptr;
    QLabel* chipIcon = nullptr;
    QLabel* chipCount = nullptr;
};

} // namespace Mattermost
