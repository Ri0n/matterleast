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

#include "PostReaction.h"

#include <QEvent>
#include <QMouseEvent>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>

#include "backend/emoji/EmojiRegistry.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendUser.h"
#include "chat-area/post/ReactionChipStyle.h"
#include "ui/EmojiFont.h"
#include "ui/EmojiPresentation.h"
#include "ui/HoverEmoji.h"
#include "ui_PostReaction.h"

namespace Mattermost {
namespace {

bool looksLikeMattermostId(const QString& value)
{
    if (value.size() != 26) {
        return false;
    }
    for (const QChar ch : value) {
        if (!ch.isDigit() && (ch < QLatin1Char('a') || ch > QLatin1Char('z'))) {
            return false;
        }
    }
    return true;
}

} // namespace

PostReaction::PostReaction(Storage& storage, EmojiRegistry& registry,
                           const QString& emojiName,
                           const QString& emojiValue,
                           const BackendPostReaction& reactionData,
                           QWidget* parent, UserProfileService* profiles)
    : QWidget(parent)
    , storage_(storage)
    , registry_(registry)
    , emojiName_(emojiName)
    , emojiSource_(emojiValue)
    , reactionData_(reactionData)
    , ui_(new Ui::PostReaction)
{
    ui_->setupUi(this);
    // The whole chip is one click target. QLabel children otherwise win
    // hit-testing, which made clicks on later/more tightly packed chips
    // appear to do nothing.
    ui_->emoji->setAttribute(Qt::WA_TransparentForMouseEvents);
    ui_->count->setAttribute(Qt::WA_TransparentForMouseEvents);

    ui_->count->setText(QString::number(reactionData_.size()));

    QStringList unresolvedUserIds;
    for (const QString& value : reactionData_) {
        if (looksLikeMattermostId(value)) {
            unresolvedUserIds.push_back(value);
        }
    }

    ReactionChipStyle::apply(this, ui_->horizontalLayout,
                             QStringLiteral("postReaction"));
    applyPresentationFont();
    refreshCountColor();
    if (parentWidget()) parentWidget()->installEventFilter(this);

    profileLookupFinished_ = !profiles || unresolvedUserIds.isEmpty();
    updateToolTip();

    if (profiles && !unresolvedUserIds.isEmpty()) {
        QPointer<PostReaction> guard(this);
        profiles->ensureUsers(
            unresolvedUserIds,
            [guard] {
                if (!guard || guard->retired_) {
                    return;
                }
                guard->profileLookupFinished_ = true;
                guard->updateToolTip();
            });
    }

}

PostReaction::~PostReaction()
{
    HoverEmoji::clear(this);
    delete ui_;
}

void PostReaction::retirePresentation()
{
    retired_ = true;
    if (parentWidget()) parentWidget()->removeEventFilter(this);
    HoverEmoji::clear(this);
}

void PostReaction::setPresentationFont(const QFont& presentationFont)
{
    if (font() != presentationFont) {
        QWidget::setFont(presentationFont);
    }
    applyPresentationFont();
}

bool PostReaction::event(QEvent* event)
{
    if (event->type() == QEvent::ParentAboutToChange && parentWidget())
        parentWidget()->removeEventFilter(this);
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::ParentChange && !retired_) {
        if (parentWidget()) parentWidget()->installEventFilter(this);
        refreshCountColor();
    }
    return handled;
}

bool PostReaction::eventFilter(QObject* watched, QEvent* event)
{
    // A styled chip may not inherit a new palette from its parent at all.
    // Refresh after the parent's palette propagation and stylesheet polish,
    // rather than depending solely on PaletteChange on the chip itself.
    if (!retired_ && watched == parentWidget() && event->type() == QEvent::PaletteChange)
        QMetaObject::invokeMethod(this, [this] { refreshCountColor(); }, Qt::QueuedConnection);
    return QWidget::eventFilter(watched, event);
}

void PostReaction::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!event)
        return;
    if (event->type() == QEvent::FontChange)
        applyPresentationFont();
    else if (event->type() == QEvent::PaletteChange
             || event->type() == QEvent::ApplicationPaletteChange)
        refreshCountColor();
}

void PostReaction::refreshCountColor()
{
    if (retired_ || !ui_ || !ui_->count)
        return;
    // The chip's local stylesheet can retain a polished child palette
    // across theme changes. Resolve the foreground from the surrounding
    // post, not from that cached label palette.
    const auto colors = parentWidget() ? parentWidget()->palette() : palette();
    const auto style = QStringLiteral("color: %1;").arg(colors.color(QPalette::WindowText).name());
    if (ui_->count->styleSheet() != style)
        ui_->count->setStyleSheet(style);
}

void PostReaction::applyPresentationFont()
{
    if (retired_ || !ui_ || !ui_->count) {
        return;
    }

    const int extent = ReactionChipStyle::iconExtent(font());
    const int boxExtent = ReactionChipStyle::iconBoxExtent(font());

    // Preserve the normal chat font size for Unicode emoji. Only swap in the
    // platform emoji family where older Qt versions need it.
    QFont reactionFont = EmojiFont::applySystemEmojiFamily(font());
    if (QFontMetricsF(reactionFont).height() < 16)
        reactionFont.setPixelSize(16);
    ui_->count->setAlignment(Qt::AlignCenter);
    ui_->emoji->setFont(reactionFont);
    ui_->emoji->setFixedSize(boxExtent, boxExtent);

    // Custom emoji is rich-text <img>. Size the image itself to the normal chat
    // line height, while the QLabel box above provides separate clipping room.
    QFont imageSizingFont = font();
    imageSizingFont.setPixelSize(extent);
    emojiValue_ = EmojiPresentation::normalizeHtml(
        emojiSource_, imageSizingFont, EmojiPresentation::Mode::Reaction,
        &registry_);
    ui_->emoji->setText(emojiValue_);
    const auto source = EmojiRegistry::presentationImagePath(Emoji{emojiName_, emojiSource_});
    const auto size = QSize(extent, extent);
    HoverEmoji::bind(this, source, size, [this](const QPixmap& frame) {
        if (frame.isNull())
            ui_->emoji->setText(emojiValue_);
        else
            ui_->emoji->setPixmap(frame);
    }, [this] { return ui_->emoji->geometry(); });

    ui_->count->setFont(ReactionChipStyle::countFont(font()));
    ui_->count->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    ReactionChipStyle::updateMetrics(this, ui_->horizontalLayout, font());
    updateToolTip();
    updateGeometry();
}

void PostReaction::updateToolTip()
{
    if (retired_) return;
    QStringList names;
    int unresolved = 0;
    for (const QString& value : reactionData_) {
        if (!looksLikeMattermostId(value)) {
            names.push_back(value);
            continue;
        }

        const BackendUser* user = storage_.getUserById(value);
        if (!user) {
            ++unresolved;
            continue;
        }

        QString name = user->getDisplayName().trimmed();
        if (name.isEmpty() && !user->username.isEmpty()) {
            name = QLatin1Char('@') + user->username;
        }
        if (!name.isEmpty()) {
            if (user->isLoginUser) {
                name += tr(" (you)");
            }
            names.push_back(name);
        } else {
            ++unresolved;
        }
    }

    QString tooltip = emojiName_ + QStringLiteral("  ") + emojiValue_;
    for (const QString& name : names) {
        tooltip += QLatin1Char('\n') + name;
    }
    if (unresolved > 0) {
        tooltip += QLatin1Char('\n');
        tooltip += profileLookupFinished_
            ? tr("Unknown user")
            : tr("Loading user names…");
        if (profileLookupFinished_ && unresolved > 1) {
            tooltip += QStringLiteral(" (%1)").arg(unresolved);
        }
    }
    const BackendUser* loginUser = storage_.loginUser;
    const QString loginUserId = loginUser ? loginUser->id : QString();
    const bool ownReaction = !loginUserId.isEmpty()
        && reactionData_.contains(loginUserId);
    tooltip += QLatin1Char('\n')
        + (ownReaction ? tr("Click to remove your reaction")
                       : tr("Click to add this reaction"));
    setToolTip(tooltip);
}

void PostReaction::mousePressEvent(QMouseEvent* event)
{
    if (!retired_ && event && event->button() == Qt::LeftButton) {
        emit clicked(emojiName_);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

} /* namespace Mattermost */
