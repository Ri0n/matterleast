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

#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QPixmap>
#include <QLabel>
#include <QMouseEvent>
#include <QPalette>
#include <QPointer>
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
                                         BackendPost& rootPost,
                                         QWidget* parent, Account* account)
    : QWidget(parent)
    , _account(account)
    , channel(&channel)
    , rootId(rootPost.id)
    , layout(new QHBoxLayout(this))
    , chip(new QWidget(this))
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
    positionControls();

    auto* options = MLOptions::instance();
    auto* showFollow = options->optionObject(SHOW_THREAD_FOLLOW_ICON, true);
    connect(showFollow, &MLOptionObject::changed, this, [this] {
        subscriptionRequested_ = false;
        chip->update();
    });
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
}

void ThreadSummaryWidget::setSession(Backend* session)
{
    if (retired_ || backend == session) return;
    disconnect(participantProfiles_);
    if (backend) disconnect(backend, &Backend::onRealtimeRecovered, this, nullptr);
    backend = session;
    if (backend) {
        connect(backend, &Backend::onRealtimeRecovered, this, [this] {
            if (retired_) return;
            subscriptionRequested_ = false;
            requestedReplyCount_ = 0;
            chip->update();
        });
    }
    requestedReplyCount_ = 0;
    subscriptionRequested_ = false;
    chip->update();
    refresh();
}

bool ThreadSummaryWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == chip && event && event->type() == QEvent::Hide)
        subscriptionRequested_ = false;
    // Long lists materialize a buffer outside the viewport. Only resolve bells
    // that stay on screen long enough to be useful during scrolling.
    if (watched == chip && event && event->type() == QEvent::Paint
        && backend && !retired_ && !subscriptionRequested_
        && MLOptions::instance()->value<bool>(SHOW_THREAD_FOLLOW_ICON, true)) {
        subscriptionRequested_ = true;
        QTimer::singleShot(120, this, [this] {
            if (!backend || retired_ || chip->visibleRegion().isEmpty()
                || !MLOptions::instance()->value<bool>(SHOW_THREAD_FOLLOW_ICON, true)) {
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
    disconnect(participantProfiles_);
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

    QPalette currentPalette = palette();
    currentPalette.setColor(QPalette::WindowText, currentPalette.color(QPalette::PlaceholderText));
    const auto countColor = currentPalette.color(unreadEmphasis_ ? QPalette::Text : QPalette::WindowText);
    QPalette countPalette;
    countPalette.setColor(QPalette::WindowText, countColor);
    countPalette.setColor(QPalette::Text, countColor);
    chipCount->setPalette(countPalette);
    if (replyTime) {
        replyTime->setPalette(currentPalette);
        auto dotPalette = currentPalette;
        auto dotColor = currentPalette.color(QPalette::WindowText);
        dotColor.setAlphaF(dotColor.alphaF() * 0.6);
        dotPalette.setColor(QPalette::WindowText, dotColor);
        separator->setPalette(dotPalette);
    }

    const int extent = ReactionChipStyle::iconExtent(font());
    iconDpr_ = chipIcon->devicePixelRatioF();
    chipIcon->setPixmap(IconUtils::tintedSymbolicPixmap(
        QStringLiteral(":/icons/message-balloon"), countColor, QSize(extent, extent), iconDpr_));
    chipIcon->update();
    chipCount->update();
}

void ThreadSummaryWidget::rebuildParticipantAvatars()
{
    const auto* root = channel ? channel->postIdToPost.value(rootId, nullptr) : nullptr;
    if (retired_ || !root) return;
    QStringList participantIds;
    QSet<QString> seen;

    // Locally materialized replies are authoritative for the very latest live
    // activity and complement the transient participant sample returned on the
    // root post by Mattermost collapsed-thread responses.
    // Most collapsed threads have no locally loaded replies. Preserve
    // channel order when there are any: replyIds itself is unordered.
    auto remaining = channel->replyIds(rootId).size();
    for (auto it = channel->posts.rbegin(); remaining && it != channel->posts.rend(); ++it) {
        const auto& reply = **it;
        if (reply.root_id != rootId)
            continue;
        --remaining;
        if (reply.user_id.isEmpty() || seen.contains(reply.user_id))
            continue;
        seen.insert(reply.user_id);
        participantIds.push_back(reply.user_id);
        if (participantIds.size() >= MaxParticipantAvatars)
            break;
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

    syncParticipantAvatars(participantIds);
    QStringList missingUserIds;
    for (const auto& id : participantIds) {
        if (!avatars_.contains(id))
            missingUserIds.append(id);
    }

    disconnect(participantProfiles_);
    if (backend && !missingUserIds.isEmpty()) {
        auto& profiles = UserProfileService::instance(*backend);
        // A failed lookup can complete synchronously during cooldown. Only
        // rebuild when a missing participant actually becomes available.
        participantProfiles_ = connect(&profiles, &UserProfileService::profileResolved,
            this, [this, participantIds](const QString& id) {
                if (retired_ || !channel || avatars_.contains(id) || !participantIds.contains(id))
                    return;
                syncParticipantAvatars(participantIds);
                if (avatars_.size() == participantIds.size())
                    disconnect(participantProfiles_);
            });
        for (const auto& id : missingUserIds)
            profiles.ensureUser(id);
    }
}

void ThreadSummaryWidget::syncParticipantAvatars(const QStringList& ids)
{
    for (auto it = avatars_.begin(); it != avatars_.end();) {
        if (ids.contains(it.key())) {
            ++it;
            continue;
        }
        auto* label = it.value();
        layout->removeWidget(label);
        label->hide();
        label->deleteLater();
        it = avatars_.erase(it);
    }

    int index = replyChipFirst_ ? layout->count() - int(avatars_.size()) : 0;
    for (const auto& id : ids) {
        const auto* user = channel->storage.getUserById(id);
        if (!user)
            continue;
        auto* avatar = avatars_.value(id);
        if (!avatar) {
            auto* label = new ClickableLabel(this);
            label->setFixedSize(ParticipantAvatarSize, ParticipantAvatarSize);
            label->setAlignment(Qt::AlignCenter);
            const auto updateImage = [this, label, owner = QPointer<const BackendUser>(user)] {
                if (!retired_ && owner)
                    label->setPixmap(AvatarUtils::circular(avatarPixmap(owner->avatar), ParticipantAvatarSize));
            };
            connect(user, &BackendUser::onAvatarChanged, label, updateImage);
            updateImage();
            connect(label, &ClickableLabel::clicked, this, [this, id] {
                const auto* current = channel ? channel->storage.getUserById(id) : nullptr;
                if (retired_ || !current) return;
                if (_account)
                    UserProfileDialog::showTransient(*_account, *current, this);
                else
                    UserProfileDialog::showTransient(*current, this);
            });
            avatars_.insert(id, label);
            avatar = label;
        }
        avatar->setToolTip(user->getDisplayName());
        if (layout->indexOf(avatar) != index) {
            layout->removeWidget(avatar);
            layout->insertWidget(index, avatar, 0, Qt::AlignVCenter);
        }
        ++index;
        if (auto* account = _account.data())
            AvatarService::forAccount(*account)->ensureAvatar(*user);
    }
}

} // namespace Mattermost
