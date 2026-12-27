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
#include <QHash>
#include <QPointer>
#include <QStringList>

#include <QWidget>

class QEvent;
class QHBoxLayout;
class QLabel;
class QTimer;

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendPost;

class ThreadSummaryWidget final : public QWidget
{
    Q_OBJECT
public:

    ThreadSummaryWidget(Backend* session, BackendChannel& channel, BackendPost& rootPost,
                        QWidget* parent, Account* account);
    void setSession(Backend* session);
    void retirePresentation();
    QWidget* openThreadControl() const { return chip; }
    void setUnreadEmphasis(bool enabled);
    void setReplyChipFirst(bool first);

signals:
    void clicked();
    void middleClicked();
    void subscriptionVisible();

public slots:
    void refresh();

protected:
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void positionControls();
    void applyPresentationFont();
    void refreshTheme();
    void refreshReplyTime();
    void requestMissingReplyTime();
    void rebuildParticipantAvatars();
    void syncParticipantAvatars(const QStringList& ids);

    QPointer<Account> _account;
    QPointer<Backend> backend;
    QMetaObject::Connection participantProfiles_;
    QHash<QString, QLabel*> avatars_;
    QPointer<BackendChannel> channel;
    QString rootId;
    bool unreadEmphasis_ = false;
    bool retired_ = false;
    bool subscriptionRequested_ = false;
    qint64 requestedReplyCount_ = 0;
    bool replyChipFirst_ = false;
    QHBoxLayout* layout = nullptr;
    QWidget* chip = nullptr;
    QHBoxLayout* chipLayout = nullptr;
    QLabel* chipIcon = nullptr;
    qreal iconDpr_ = 0;
    QLabel* chipCount = nullptr;
    QLabel* separator = nullptr;
    QLabel* replyTime = nullptr;
    QTimer* replyTimer = nullptr;
};

} // namespace Mattermost
