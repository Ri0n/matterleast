/**
 * Copyright 2026 Sergei Ilinykh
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

#include "ThreadSummaryWidget.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"

#include <algorithm>

#include <QApplication>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPalette>
#include <QPointer>
#include <QSet>

#include "ReactionChipStyle.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"
#include "ui/AvatarUtils.h"
#include "ui/ClickableLabel.h"
#include "ui/IconUtils.h"

namespace Mattermost {

namespace {

constexpr int ParticipantAvatarSize = 16;
constexpr int MaxParticipantAvatars = 5;

} // namespace

ThreadSummaryWidget::ThreadSummaryWidget(Backend* backend, BackendChannel& channel,
                                         BackendPost& rootPost, QWidget* parent, Account* account)
    : QWidget(parent)
    , _account(account)
    , backend(backend)
    , channel(&channel)
    , rootId(rootPost.id)
    , layout(new QHBoxLayout(this))
    , chip(new QWidget(this))
    , chipLayout(new QHBoxLayout(chip))
{
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    ReactionChipStyle::apply(chip, chipLayout, QStringLiteral("threadReactionChip"));
    chip->setToolTip(tr("Open thread"));
    chip->setAccessibleName(tr("Open thread"));
    chip->installEventFilter(this);

    chipIcon = new QLabel(chip);
    chipIcon->setObjectName(QStringLiteral("threadSummaryIcon"));
    chipIcon->setAlignment(Qt::AlignCenter);
    chipIcon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    chipLayout->addWidget(chipIcon, 0, Qt::AlignVCenter);

    chipCount = new QLabel(chip);
    chipCount->setObjectName(QStringLiteral("threadSummaryCount"));
    chipCount->setAlignment(Qt::AlignCenter);
    chipCount->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    chipCount->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    chipLayout->addWidget(chipCount, 0, Qt::AlignVCenter);

    applyPresentationFont();

    connect(&channel, &BackendChannel::onPostEdited, this,
            [this](BackendPost& edited) {
        if (edited.id == rootId) {
            refresh();
        }
    });
    connect(&channel, &BackendChannel::onThreadSummaryChanged, this,
            [this](BackendPost& changedRoot) {
        if (changedRoot.id == rootId) {
            refresh();
        }
    });

    refresh();
}

void ThreadSummaryWidget::setReplyChipFirst(bool first)
{
    if (replyChipFirst_ == first || retired_)
        return;

    replyChipFirst_ = first;
    layout->removeWidget(chip);
    layout->insertWidget(first ? 0 : layout->count(), chip, 0, Qt::AlignVCenter);
    updateGeometry();
}

void ThreadSummaryWidget::setSession(Backend* session)
{
    if (retired_ || backend == session) return;
    backend = session;
    refresh();
}

bool ThreadSummaryWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == chip && event && event->type() == QEvent::MouseButtonRelease) {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton) {
            emit clicked();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ThreadSummaryWidget::retirePresentation()
{
    retired_ = true;
    backend.clear();
    channel.clear();
    hide();
}

void ThreadSummaryWidget::refresh()
{
    const auto* root = channel ? channel->postIdToPost.value(rootId, nullptr) : nullptr;
    if (retired_ || !root) return;
    rebuildParticipantAvatars();
    if (root->reply_count > 0) {
        chipCount->setText(QString::number(root->reply_count));
        chipCount->show();
    } else {
        chipCount->clear();
        chipCount->hide();
    }
    refreshTheme();
    chip->adjustSize();
    updateGeometry();
}

void ThreadSummaryWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!event) {
        return;
    }
    if (event->type() == QEvent::FontChange) {
        applyPresentationFont();
    }
    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::ApplicationPaletteChange
        || event->type() == QEvent::StyleChange) {
        refreshTheme();
    }
}

void ThreadSummaryWidget::applyPresentationFont()
{
    if (!chip || !chipCount || !chipLayout) {
        return;
    }

    chip->setFont(font());
    const int boxExtent = ReactionChipStyle::iconBoxExtent(font());
    chipIcon->setFixedSize(boxExtent, boxExtent);
    chipCount->setFont(ReactionChipStyle::countFont(font()));
    chipCount->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    ReactionChipStyle::updateMetrics(chip, chipLayout, font());
    refreshTheme();
    chip->adjustSize();
    updateGeometry();
}

void ThreadSummaryWidget::refreshTheme()
{
    if (!chipIcon || !chipCount) {
        return;
    }

    const QPalette currentPalette = qApp ? qApp->palette() : palette();
    chipCount->setPalette(currentPalette);

    const QColor iconColor = currentPalette.color(QPalette::WindowText);
    const int extent = ReactionChipStyle::iconExtent(font());
    chipIcon->setPixmap(IconUtils::tintedSymbolicIcon(
        QStringLiteral(":/icons/message-balloon"), iconColor)
                            .pixmap(extent, extent));
    chipIcon->update();
    chipCount->update();
}

void ThreadSummaryWidget::rebuildParticipantAvatars()
{
    const auto* root = channel ? channel->postIdToPost.value(rootId, nullptr) : nullptr;
    if (retired_ || !root) return;
    while (layout->count() > 0) {
        QLayoutItem* item = layout->takeAt(0);
        QWidget* widget = item ? item->widget() : nullptr;
        if (widget && widget != chip) {
            widget->hide();
            widget->setEnabled(false);
            widget->deleteLater();
        }
        delete item;
    }

    QStringList participantIds;
    QSet<QString> seen;

    // Locally materialized replies are authoritative for the very latest live
    // activity and complement the transient participant sample returned on the
    // root post by Mattermost collapsed-thread responses.
    for (auto it = channel->posts.rbegin(); it != channel->posts.rend(); ++it) {
        const auto& reply = **it;
        if (reply.root_id != rootId || reply.user_id.isEmpty() || seen.contains(reply.user_id)) {
            continue;
        }
        seen.insert(reply.user_id);
        participantIds.push_back(reply.user_id);
        if (participantIds.size() >= MaxParticipantAvatars) {
            break;
        }
    }

    // Mattermost stores thread participants oldest -> newest. Walk the sample
    // backwards so the chip shows the most recent unique participants first,
    // without having to load the thread itself.
    for (auto it = root->threadParticipantUserIds.crbegin();
         it != root->threadParticipantUserIds.crend()
         && participantIds.size() < MaxParticipantAvatars; ++it) {
        if (it->isEmpty() || seen.contains(*it)) {
            continue;
        }
        seen.insert(*it);
        participantIds.push_back(*it);
    }

    QStringList missingUserIds;
    for (const QString& userId : participantIds) {
        const BackendUser* user = channel->storage.getUserById(userId);
        if (!user) {
            missingUserIds.push_back(userId);
            continue;
        }

        watchUser(user);
        if (auto* account = _account.data())
            AvatarService::forAccount(*account)->ensureAvatar(*user);

        auto* avatar = new ClickableLabel(this);
        avatar->setFixedSize(ParticipantAvatarSize, ParticipantAvatarSize);
        avatar->setAlignment(Qt::AlignCenter);
        avatar->setToolTip(user->getDisplayName());
        if (!user->avatar.isNull()) {
            avatar->setPixmap(AvatarUtils::circular(avatarPixmap(user->avatar), ParticipantAvatarSize));
        }
        connect(avatar, &ClickableLabel::clicked, this, [this, userId] {
            const auto* current = channel ? channel->storage.getUserById(userId) : nullptr;
            if (retired_ || !current) return;
            if (_account)
                UserProfileDialog::showTransient(*_account, *current, this);
            else
                UserProfileDialog::showTransient(*current, this);
        });
        layout->addWidget(avatar, 0, Qt::AlignVCenter);
    }

    layout->insertWidget(replyChipFirst_ ? 0 : layout->count(), chip, 0, Qt::AlignVCenter);

    if (backend && !missingUserIds.isEmpty()) {
        QPointer<ThreadSummaryWidget> guard(this);
        UserProfileService::instance(*backend).ensureUsers(
            missingUserIds, [guard] {
                if (guard) {
                    guard->refresh();
                }
            });
    }
}

void ThreadSummaryWidget::watchUser(const BackendUser* user)
{
    if (!user) {
        return;
    }
    connect(user, &BackendUser::onAvatarChanged,
            this, &ThreadSummaryWidget::refresh, Qt::UniqueConnection);
}

} // namespace Mattermost
