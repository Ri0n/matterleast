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
#include "backend/FollowingModel.h"
#include "backend/PostRepository.h"

#include <algorithm>

#include <QApplication>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QPixmap>
#include <QLabel>
#include <QMouseEvent>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QSet>

#include <QTimer>

#include "PostTimestampPresentation.h"
#include "ReactionChipStyle.h"
#include "Settings.h"
#include "options/MLOptions.h"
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
                                         BackendPost& rootPost, QPushButton* subscription,
                                         QWidget* parent, Account* account)
    : QWidget(parent)
    , _account(account)
    , channel(&channel)
    , rootId(rootPost.id)
    , layout(new QHBoxLayout(this))
    , chip(new QWidget(this))
    , followButton(subscription)
    , chipLayout(new QHBoxLayout(chip))
{
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    ReactionChipStyle::apply(chip, chipLayout, QStringLiteral("threadReactionChip"),
                             ReactionChipStyle::Background::OnHover);
    chip->setToolTip(tr("Open thread"));
    chip->setAccessibleName(tr("Open thread"));
    chip->installEventFilter(this);
    followButton->installEventFilter(this);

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

    auto* options = MLOptions::instance();
    auto* showFollow = options->optionObject(SHOW_THREAD_FOLLOW_ICON, true);
    if (!showFollow->value().toBool()) followButton->hide();
    connect(showFollow, &MLOptionObject::changed, followButton,
            [subscription](const QVariant& value) { subscription->setVisible(value.toBool()); });
    connect(options->optionObject(SHOW_LAST_REPLY_TIME, false), &MLOptionObject::changed,
            this, &ThreadSummaryWidget::refreshReplyTime);
    connect(options->optionObject(THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT),
            &MLOptionObject::changed, this, &ThreadSummaryWidget::refreshReplyTime);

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

    if (backend) setSession(backend);
    else refresh();
}

void ThreadSummaryWidget::setReplyChipFirst(bool first)
{
    if (replyChipFirst_ == first || retired_)
        return;

    replyChipFirst_ = first;
    layout->removeWidget(chip);
    if (replyTime) {
        layout->removeWidget(separator);
        layout->removeWidget(replyTime);
    }
    layout->removeWidget(followButton);
    positionControls();
    updateGeometry();
}

void ThreadSummaryWidget::positionControls()
{
    int index = replyChipFirst_ ? 0 : layout->count();
    layout->insertWidget(index++, chip, 0, Qt::AlignVCenter);
    if (replyTime) {
        layout->insertWidget(index++, separator, 0, Qt::AlignVCenter);
        layout->insertWidget(index++, replyTime, 0, Qt::AlignVCenter);
    }
    layout->insertWidget(index, followButton, 0, Qt::AlignVCenter);
}

void ThreadSummaryWidget::setSession(Backend* session)
{
    if (retired_ || backend == session) return;
    if (backend) disconnect(backend, &Backend::onRealtimeRecovered, this, nullptr);
    backend = session;
    if (backend) {
        connect(backend, &Backend::onRealtimeRecovered, this, [this] {
            if (retired_ || !requestedReplyCount_) return;
            requestedReplyCount_ = 0;
            chip->update();
        });
    }
    requestedReplyCount_ = 0;
    subscriptionRequested_ = false;
    followButton->update();
    refresh();
}

bool ThreadSummaryWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == followButton && event && event->type() == QEvent::Hide)
        subscriptionRequested_ = false;
    // Long lists materialize a buffer outside the viewport. Only resolve bells
    // that stay on screen long enough to be useful during scrolling.
    if (watched == followButton && event && event->type() == QEvent::Paint
        && backend && !retired_ && !subscriptionRequested_) {
        subscriptionRequested_ = true;
        QTimer::singleShot(120, this, [this] {
            if (!backend || retired_ || followButton->visibleRegion().isEmpty()) {
                subscriptionRequested_ = false;
                return;
            }
            emit subscriptionVisible();
        });
    }
    if (watched == chip && event && event->type() == QEvent::Hide) requestedReplyCount_ = 0;
    if (watched == chip && event && event->type() == QEvent::Paint) {
        // Changing screens does not necessarily change the font or palette.
        if (!qFuzzyCompare(iconDpr_, chipIcon->devicePixelRatioF()))
            refreshTheme();
        if (!requestedReplyCount_)
            requestMissingReplyTime();
    }
    if (watched == chip && event && replyTime) {
        if (event->type() == QEvent::Hide && replyTimer) replyTimer->stop();
        if (event->type() == QEvent::Show) refreshReplyTime();
    }
    if (watched == chip && event && event->type() == QEvent::MouseButtonRelease) {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::MiddleButton) {
            emit middleClicked();
            return true;
        }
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
    if (replyTimer) replyTimer->stop();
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
    refreshReplyTime();
    refreshTheme();
    chip->adjustSize();
    updateGeometry();
}

void ThreadSummaryWidget::requestMissingReplyTime()
{
    if (retired_ || !_account || !channel || !backend) return;
    const auto* root = channel->postIdToPost.value(rootId);
    if (!root || root->reply_count <= 0 || root->last_reply_at || requestedReplyCount_ == root->reply_count)
        return;
    if (!MLOptions::instance()->value<bool>(SHOW_LAST_REPLY_TIME, false)) return;
    requestedReplyCount_ = root->reply_count;
    QTimer::singleShot(150, this, [this, count = requestedReplyCount_] {
        if (requestedReplyCount_ != count) return;
        if (retired_ || !_account || !backend || !channel || chip->visibleRegion().isEmpty()
            || !MLOptions::instance()->value<bool>(SHOW_LAST_REPLY_TIME, false)) {
            requestedReplyCount_ = 0;
            return;
        }
        auto* starter = channel->postIdToPost.value(rootId);
        if (!starter || starter->last_reply_at || starter->reply_count <= 0) return;
        const auto* entry = _account->following().findEntry(channel->id, rootId);
        _account->posts().ensureLastReplyTime(*channel, rootId,
            entry && !entry->synthetic ? entry->lastReplyAt : 0);
    });
}

void ThreadSummaryWidget::refreshReplyTime()
{
    if (replyTimer) replyTimer->stop();
    if (retired_) return;
    const auto* root = channel ? channel->postIdToPost.value(rootId) : nullptr;
    const auto* options = MLOptions::instance();
    const bool enabled = options->value<bool>(SHOW_LAST_REPLY_TIME, false);
    if (!enabled || !root || root->last_reply_at) requestedReplyCount_ = 0;
    else if (chip->isVisible()) requestMissingReplyTime();
    if (!root || root->reply_count <= 0 || !root->last_reply_at || !enabled) {
        if (!replyTime || replyTime->isHidden()) return;
        separator->hide();
        replyTime->hide();
    } else {
        if (!replyTime) {
            separator = new QLabel(QStringLiteral("·"), this);
            separator->setAlignment(Qt::AlignCenter);
            separator->setContentsMargins(0, 0, 3, 0);
            replyTime = new QLabel(this);
            // The parent post also opens threads on middle-click.
            separator->setAttribute(Qt::WA_NoMousePropagation);
            replyTime->setAttribute(Qt::WA_NoMousePropagation);
            replyTime->setObjectName(QStringLiteral("threadLastReplyTime"));
            const int index = layout->indexOf(chip);
            layout->insertWidget(index + 1, separator, 0, Qt::AlignVCenter);
            layout->insertWidget(index + 2, replyTime, 0, Qt::AlignVCenter);
            applyPresentationFont();
        }
        const auto timestamp = static_cast<qint64>(root->last_reply_at);
        const auto locale = QLocale::system();
        if (options->value<bool>(THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT)) {
            const auto now = QDateTime::currentMSecsSinceEpoch();
            replyTime->setText(PostTimestampPresentation::threadRelativeTime(timestamp, now, locale));
            if (!replyTimer) {
                replyTimer = new QTimer(this);
                replyTimer->setSingleShot(true);
                connect(replyTimer, &QTimer::timeout, this, &ThreadSummaryWidget::refreshReplyTime);
            }
            if (chip->isVisible())
                replyTimer->start(PostTimestampPresentation::threadRefreshIntervalMs(timestamp, now));
        } else {
            replyTime->setText(PostTimestampPresentation::absoluteTime(timestamp, locale));
        }
        replyTime->setToolTip(PostTimestampPresentation::fullTimestamp(timestamp, locale));
        separator->show();
        replyTime->show();
    }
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

void ThreadSummaryWidget::setUnreadEmphasis(bool enabled)
{
    if (unreadEmphasis_ == enabled) return;
    unreadEmphasis_ = enabled;
    applyPresentationFont();
}

void ThreadSummaryWidget::applyPresentationFont()
{
    if (!chip || !chipCount || !chipLayout) {
        return;
    }

    chip->setFont(font());
    const int boxExtent = ReactionChipStyle::iconBoxExtent(font());
    chipIcon->setFixedSize(boxExtent, boxExtent);
    const int height = ReactionChipStyle::chipHeight(font());
    followButton->setFixedSize(height, height);
    auto countFont = ReactionChipStyle::countFont(font());
    countFont.setBold(unreadEmphasis_);
    chipCount->setFont(countFont);
    if (replyTime) {
        countFont.setBold(false);
        separator->setFont(countFont);
        replyTime->setFont(countFont);
    }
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

    QPalette currentPalette = qApp ? qApp->palette() : palette();
    currentPalette.setColor(QPalette::WindowText, currentPalette.color(QPalette::PlaceholderText));
    chipCount->setPalette(currentPalette);
    if (replyTime) {
        replyTime->setPalette(currentPalette);
        auto dotPalette = currentPalette;
        auto dotColor = currentPalette.color(QPalette::WindowText);
        dotColor.setAlphaF(dotColor.alphaF() * 0.6);
        dotPalette.setColor(QPalette::WindowText, dotColor);
        separator->setPalette(dotPalette);
    }

    const QColor iconColor = currentPalette.color(unreadEmphasis_ ? QPalette::Text : QPalette::WindowText);
    const int extent = ReactionChipStyle::iconExtent(font());
    followButton->setIconSize(QSize(extent, extent));
    iconDpr_ = chipIcon->devicePixelRatioF();
    chipIcon->setPixmap(IconUtils::tintedSymbolicPixmap(
        QStringLiteral(":/icons/message-balloon"), iconColor, QSize(extent, extent), iconDpr_));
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
        if (widget && widget != chip && widget != followButton && widget != separator && widget != replyTime) {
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

    positionControls();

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
