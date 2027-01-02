/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ui/FocusColor.h"
#include "ui/ContextMenus.h"
#include "options/MLOptions.h"
#include "PostListWidget.h"

#include <algorithm>

#include <QApplication>
#include <QCursor>
#include <QEvent>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPalette>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QSizePolicy>
#include <QTimer>
#include <QVariant>
#include <QWindow>

#include "backend/Backend.h"
#include "Settings.h"
#include "graphics/AppearancePalette.h"
#include "options/AppearanceScheme.h"
#include "ui/ApplicationAppearance.h"
#include "ui/ChatWallpaper.h"
#include "options/MLOptions.h"
#include <QPainter>
#include "chat-area/ChatArea.h"
#include "choose-emoji-dialog/ChooseEmojiDialog.h"
#include "post/PostWidget.h"
#include "ui/OverlayScrollBarManager.h"

namespace Mattermost {

PostListWidget::PostListWidget(QWidget* parent)
    : LongListWidget(parent)
{
    setFrameShape(QFrame::NoFrame);
    setLineWidth(0);
    setMidLineWidth(0);
    setViewportMargins(0, 0, 0, 0);
    viewport()->setBackgroundRole(QPalette::Base);
    setButtonZone(viewport(), ButtonZone::Chat);
    followApplicationAppearance(this, [this] { viewport()->update(); });

    setMaterializationLimit(200);
    setRequestBlockSize(10);
    setPrefetchScreens(0);
    setSeekDebounceMs(100);

    // Row Enter/Leave events are not sufficient to identify a semantic hover
    // handoff: the pointer may cross a few pixels of layout gap between posts.
    // Track the viewport lifetime as the enclosing hover session instead.
    viewport()->setAttribute(Qt::WA_Hover);
    viewport()->setMouseTracking(true);
    viewport()->installEventFilter(this);
    auto* theme = MLOptions::instance()->optionObject<QString>(CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
    connect(theme, &MLOptionObject::changed, this, [this] { refreshChatWallpaper(); });
    auto* smooth = MLOptions::instance()->optionObject<bool>(CHAT_SMOOTH_SCROLL, true);
    const auto applyScrolling = [this] {
        setSmoothScrollingEnabled(MLOptions::instance()->value<bool>(CHAT_SMOOTH_SCROLL, true));
    };
    connect(smooth, &MLOptionObject::changed, this, applyScrolling);
    applyScrolling();
    for (auto* option : {MLOptions::instance()->optionObject<QString>(CHAT_MODERN_WALLPAPER_MODE, QStringLiteral("solid")),
                         MLOptions::instance()->optionObject<QString>(CHAT_MODERN_WALLPAPER_FILE)})
        connect(option, &MLOptionObject::changed, this, [this] { refreshChatWallpaper(); });
    auto* wallpaperMode = MLOptions::instance()->optionObject<QString>(
        CHAT_BUBBLE_WALLPAPER_MODE, QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE_DEFAULT));
    auto* wallpaperFile = MLOptions::instance()->optionObject<QString>(CHAT_BUBBLE_WALLPAPER_FILE);
    connect(wallpaperMode, &MLOptionObject::changed, this, [this] { refreshChatWallpaper(); });
    connect(wallpaperFile, &MLOptionObject::changed, this, [this] { refreshChatWallpaper(); });
    for (const auto* key : {APPEARANCE_DESKTOP_MODE, APPEARANCE_SYSTEM_LIGHT_SCHEME,
                            APPEARANCE_SYSTEM_DARK_SCHEME}) {
        auto* scheme = MLOptions::instance()->optionObject<QString>(key, QStringLiteral("default"));
        connect(scheme, &MLOptionObject::changed, this, [this] { refreshChatWallpaper(); });
    }
    auto* customSchemes = MLOptions::instance()->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
    connect(customSchemes, &MLOptionObject::changed, this, [this] { refreshChatWallpaper(); });
    refreshChatWallpaper();

    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this] {
        auto* active = qobject_cast<PostWidget*>(activeHoverPost_.data());
        if (active && active->window() && !active->window()->isActiveWindow()) {
            clearActiveHover(true);
        }
        if (toolbarPost_ && toolbarPost_->window()
            && !toolbarPost_->window()->isActiveWindow()) {
            hideToolbar(true);
        }
    });

    connect(this, &LongListWidget::hoveredItemChanged, this,
            [this](int, int currentIndex) {
        QWidget* row = currentIndex >= 0 ? itemWidget(currentIndex) : nullptr;
        auto* current = qobject_cast<PostWidget*>(row);
        if (!current && row) {
            // Saved/search/pinned collections materialize a wrapper row whose
            // child is the actual PostWidget. Their hover target is still that
            // post, not the extra layout container.
            current = row->findChild<PostWidget*>(QString(),
                                                  Qt::FindDirectChildrenOnly);
        }

        if (!current || hoverIdleExpired_) {
            // A null row while the pointer is still inside the viewport is only
            // a gap between materialized posts or the floating toolbar itself.
            // Keep both the toolbar and row highlight attached to the previous
            // semantic post.
            return;
        }

        activateHoverPost(row, current);
    });

}

void PostListWidget::activateHoverPost(QWidget* row, PostWidget* current)
{
    setHoverHighlightOverride(row);
    const bool handoff = hoverSessionHasPost_
        && activeHoverPost_.data() != current;
    if (auto* previous = qobject_cast<PostWidget*>(activeHoverPost_.data())) {
        if (previous != current)
            previous->setHovered(false, true);
    }
    // The semantic row may still be marked hovered after its toolbar
    // completed a normal Leave fade. Reopen the chrome even in that case.
    if (current->hovered_ && (!toolbarWanted_ || toolbarPost_ != current))
        current->animateHoverActions(true, handoff);
    else
        current->setHovered(true, handoff);
    activeHoverPost_ = current;
    hoverSessionHasPost_ = true;
}

void PostListWidget::clearTextSelections(const QWidget* receiver)
{
    // Only materialized posts have text cursors. Never touch the logical
    // history or whole-message checkbox selection.
    for (int index : materializedIndices()) {
        auto* row = itemWidget(index);
        if (auto* post = qobject_cast<PostWidget*>(row)) {
            post->clearTextSelection(receiver);
        } else if (row) {
            for (auto* child : row->findChildren<PostWidget*>())
                child->clearTextSelection(receiver);
        }
    }
}

void PostListWidget::noteMouseActivity(QWidget* receiver, const QPoint& local, bool moving)
{
    if (!viewport()->isVisible() || !receiver
        || (receiver != viewport() && !viewport()->isAncestorOf(receiver)))
        return;
    const QPoint position = receiver->mapTo(viewport(), local);
    if (!viewport()->rect().contains(position))
        return;

    if (toolbarWanted_ && toolbarIdleTimer_)
        toolbarIdleTimer_->start();

    // Recover from both an expired idle session and a missed row Enter after
    // a normal hide. Do not consume recovery on motion over an empty gap.
    if (!moving || (!hoverIdleExpired_ && toolbarWanted_
                    && !toolbarHideTimer_->isActive()))
        return;

    PostWidget* post = nullptr;
    QWidget* row = nullptr;
    // Prefer the actual receiver's ancestry. HoverMove may also be delivered
    // to the viewport, in which case hit-test the current local position.
    auto* hit = receiver == viewport() ? viewport()->childAt(position) : receiver;
    for (auto* item = hit; item && item != viewport(); item = item->parentWidget()) {
        if (OverlayScrollBarManager::isEdgeNavigationExclusion(item))
            return;
        if (item == toolbar_) {
            // A movement over the fading toolbar is still activity for its
            // owner. Resume rather than losing the first recovery event.
            post = toolbarPost_.data();
            row = post;
            while (row && row->parentWidget() != viewport())
                row = row->parentWidget();
            break;
        }
        if (!post)
            post = qobject_cast<PostWidget*>(item);
        row = item;
    }
    if (!post || !row || !post->isVisible() || !post->presentationActive()
        || !post->supportsHoverActions()
        || post->post.isDeleted || post->wholeMessageSelectionMode())
        return;

    hoverIdleExpired_ = false;
    if (toolbarWanted_ && toolbarPost_ == post) {
        // Cancel a pending Leave grace timer when motion returns to its owner.
        toolbarHideTimer_->stop();
        return;
    }
    activateHoverPost(row, post);
}

QRect PostListWidget::hoverHighlightRect(const QWidget* row) const
{
    QRect area = LongListWidget::hoverHighlightRect(row);
    const auto* post = qobject_cast<const PostWidget*>(row);
    if (selectionColors().message.isValid()) {
        const auto* target = post ? post : row->findChild<PostWidget*>(QString(), Qt::FindDirectChildrenOnly);
        if (target && target->hasMessageHighlight()) return {};
    }
    if (post) {
        area.setTop(area.top() + post->presentationHeaderHeight());
    }
    return area;
}

QColor PostListWidget::hoverHighlightOverlayColor() const
{
    if (bubbleTheme_)
        return Qt::transparent;
    return postHoverOverlay(palette());
}

QColor PostListWidget::postHoverOverlay(const QPalette& palette)
{
    const auto hover = selectionColors().messageHover;
    if (hover.isValid()) return hover;
    QColor highlight = palette.color(QPalette::Highlight);
    // Keep the theme's selection hue, but use a slightly stronger overlay
    // than ordinary LongList rows without changing message text colors.
    highlight.setAlpha(40);
    return highlight;
}

PostListWidget::~PostListWidget()
{
    // Unbind borrowed toolbar pointers and retire rows before losing the
    // derived destruction hook. This must not reset the logical list.
    setToolbarTarget(nullptr);
    destroyMaterializedWidgets();
    if (toolbarAnimation_) {
        toolbarAnimation_->stop();
    }
    delete toolbar_;
    toolbar_ = nullptr;
}

void PostListWidget::destroyItemWidget(int index, QWidget* widget)
{
    if (widget && toolbarPost_
        && (widget == toolbarPost_.data() || widget->isAncestorOf(toolbarPost_.data()))) {
        hideToolbar(true);
        setToolbarTarget(nullptr);
    }
    if (auto* post = qobject_cast<PostWidget*>(widget)) {
        post->retirePresentation();
    } else if (widget) {
        for (auto* row : widget->findChildren<PostWidget*>())
            row->retirePresentation();
    }
    LongListWidget::destroyItemWidget(index, widget);
}

void PostListWidget::changeEvent(QEvent* event)
{
    LongListWidget::changeEvent(event);
    if (!event) {
        return;
    }
    const auto type = event->type();
    if (type == QEvent::PaletteChange
        || type == QEvent::ApplicationPaletteChange
        || type == QEvent::StyleChange) {
        refreshChatWallpaper();
        if (toolbarPost_) {
            updatePostHoverActionsPalette(*toolbarPost_);
        }
    }
}

void PostListWidget::refreshChatWallpaper()
{
    chatWallpaper_ = {};
    customWallpaper_ = false;
    // Do not disable LongList hover tracking: the action toolbar needs it.
    // Disable only the paint overlay, for every row of the Bubble theme.
    bubbleTheme_ = MLOptions::instance()->value<QString>(
        CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT)) == QLatin1String("bubble");
    const QString scheme = effectiveApplicationColorScheme();
    const bool manual = AppearanceScheme::isManualScheme(scheme);
    const auto colors = AppearancePalette::forScheme(scheme);
    chatBackground_ = desktopChatBackground(scheme, colors);
    viewport()->setPalette(colors.chatWidgetPalette());
    {
        const auto mode = bubbleTheme_
            ? MLOptions::instance()->value<QString>(CHAT_BUBBLE_WALLPAPER_MODE,
                                                    QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE_DEFAULT))
            : MLOptions::instance()->value<QString>(CHAT_MODERN_WALLPAPER_MODE, QStringLiteral("solid"));
        if (mode == QLatin1String("image")) {
            chatWallpaper_ = customChatWallpaper(MLOptions::instance()->value<QString>(bubbleTheme_ ? CHAT_BUBBLE_WALLPAPER_FILE : CHAT_MODERN_WALLPAPER_FILE));
            customWallpaper_ = !chatWallpaper_.isNull();
        }
        if (mode != QLatin1String("solid") && !customWallpaper_) {
            const QColor tint = manual ? (colors.advancedSelection ? colors.selection.messageText : colors.text)
                                       : palette().color(QPalette::Text);
            const int opacity = manual ? qRound(colors.chat.patternOpacity * 255) : 46;
            chatWallpaper_ = chatWallpaperTile(tint, opacity);
        }
    }
    viewport()->update();
}

void PostListWidget::paintEvent(QPaintEvent* event)
{
    if (chatBackground_.isValid() || !chatWallpaper_.isNull()) {
        QPainter painter(viewport());
        if (chatBackground_.isValid())
            painter.fillRect(viewport()->rect(), chatBackground_);
        if (customWallpaper_)
            paintCustomChatWallpaper(painter, viewport()->rect(), chatWallpaper_);
        else if (!chatWallpaper_.isNull())
            painter.drawTiledPixmap(viewport()->rect(), chatWallpaper_);
    }
    LongListWidget::paintEvent(event);
}

void PostListWidget::ensureHoverActions()
{
    if (toolbar_) {
        return;
    }

    toolbar_ = new QFrame(viewport());
    toolbar_->setObjectName(QStringLiteral("postHoverActions"));
    toolbar_->setProperty("matterleastSharedPostHoverActions", true);
    toolbar_->setFrameShape(QFrame::NoFrame);
    toolbar_->setAttribute(Qt::WA_Hover);
    toolbar_->setMouseTracking(true);
    toolbar_->setAutoFillBackground(false);
    toolbar_->hide();
    toolbar_->installEventFilter(this);
    connect(ContextMenus::preferences(), &MLOptionObject::changed, toolbar_, [this] {
        if (toolbarPost_ && toolbarPost_->hoverActionsWanted_) animateToolbar(true, true);
    });

    auto* actionsLayout = new QHBoxLayout(toolbar_);
    actionsLayout->setContentsMargins(3, 2, 3, 2);
    actionsLayout->setSpacing(1);

    const auto makeButton = [this, actionsLayout](
        const QString& iconPath, const QString& tooltip) {
        auto* button = PostWidget::createHoverButton(toolbar_, iconPath, tooltip);
        button->installEventFilter(this);
        actionsLayout->addWidget(button);
        return button;
    };

    reactionButton_ = PostWidget::createReactionGroup(actionsLayout, quickBarSlot_);
    reactionButton_->installEventFilter(this);
    threadButton_ = makeButton(QStringLiteral(":/icons/message-balloon"), tr("Open thread"));
    replyButton_ = makeButton(QStringLiteral(":/icons/reply"), PostWidget::tr("Reply"));
    replyButton_->setObjectName(QStringLiteral("postReplyButton"));
    followButton_ = PostWidget::createThreadFollowButton(toolbar_);
    followButton_->installEventFilter(this);
    actionsLayout->addWidget(followButton_);
    saveButton_ = makeButton(QStringLiteral(":/icons/bookmark"), tr("Save message"));
    saveButton_->setObjectName(QStringLiteral("postSaveButton"));
    moreButton_ = makeButton(QStringLiteral(":/icons/more-horizontal"), tr("More actions"));

    connect(reactionButton_, &QPushButton::clicked, this, [this] {
        QPointer<PostWidget> target = toolbarPost_;
        if (!target || target->post.isDeleted || !target->session()) {
            return;
        }
        ChooseEmojiDialog::showFor(target->emojiRegistry(), target->session(), *target, [target](Emoji emoji) {
            if (target && !target->post.isDeleted && target->session()) {
                target->session()->addPostReaction(target->post.id, emoji.name);
            }
        });
    });
    connect(threadButton_, &QPushButton::clicked, this, [this] {
        if (toolbarPost_ && !toolbarPost_->post.isDeleted) {
            auto area = toolbarPost_->parentChatArea;
            const auto& post = toolbarPost_->post;
            if (area && area->inlineThreads())
                area->replyInline(post.root_id.isEmpty() ? post.id : post.root_id);
            else
                toolbarPost_->openThreadWindow();
        }
    });
    connect(replyButton_, &QPushButton::clicked, this, [this] {
        if (toolbarPost_)
            toolbarPost_->beginQuotedReply();
    });
    connect(followButton_, &QPushButton::clicked, this, [this] {
        if (toolbarPost_)
            toolbarPost_->toggleThreadFollowing();
    });
    connect(saveButton_, &QPushButton::clicked, this, [this] {
        if (!toolbarPost_ || toolbarPost_->post.isDeleted || !toolbarPost_->session()) {
            return;
        }
        PostWidget& post = *toolbarPost_;
        post.session()->setPostSaved(post.post.id, !post.isSavedMessage());
    });
    connect(moreButton_, &QPushButton::clicked, this, [this] {
        if (toolbarPost_ && !toolbarPost_->post.isDeleted) {
            toolbarPost_->showPostContextMenu(moreButton_->mapToGlobal(
                QPoint(0, moreButton_->height())));
        }
    });

    toolbarOpacity_ = new QGraphicsOpacityEffect(toolbar_);
    toolbarOpacity_->setOpacity(0.0);
    toolbar_->setGraphicsEffect(toolbarOpacity_);
    toolbarAnimation_ = new QPropertyAnimation(toolbarOpacity_, "opacity", this);
    toolbarAnimation_->setDuration(120);
    connect(toolbarAnimation_, &QPropertyAnimation::finished, this, [this] {
        if (toolbar_ && !toolbarWanted_) {
            toolbar_->hide();
        }
    });

    // Leave may be lost and QCursor::pos() may be stale outside Wayland
    // windows. Expire on absence of delivered mouse activity instead.
    toolbarIdleTimer_ = new QTimer(this);
    toolbarIdleTimer_->setSingleShot(true);
    toolbarIdleTimer_->setInterval(3000);
    toolbarIdleTimer_->setTimerType(Qt::PreciseTimer);
    connect(toolbarIdleTimer_, &QTimer::timeout, this, [this] {
        hoverIdleExpired_ = true;
        clearActiveHover();
        // Expiry is authoritative: skip the Leave grace period and its
        // unreliable global-cursor check, but retain the normal opacity fade.
        toolbarHideTimer_->stop();
        animateToolbar(false);
    });

    toolbarHideTimer_ = new QTimer(this);
    toolbarHideTimer_->setSingleShot(true);
    toolbarHideTimer_->setInterval(160);
    connect(toolbarHideTimer_, &QTimer::timeout, this, [this] {
        // underMouse() can remain stale when a Leave is lost. Recheck the
        // real pointer position against the current toolbar geometry instead.
        const bool insideToolbar = toolbar_ && toolbar_->isVisible()
            && toolbar_->rect().contains(toolbar_->mapFromGlobal(QCursor::pos()));
        // A toolbar Leave does not end the post hover session. Moving downward
        // from the reaction button into the same post may not produce a new
        // row Enter, so keeping the panel depends on its actual row geometry.
        if (!insideToolbar && !cursorOverActivePost()) {
            animateToolbar(false);
        }
    });
}

void PostListWidget::setToolbarTarget(PostWidget* post)
{
    if (post && toolbarPost_ == post) {
        return;
    }

    if (toolbar_) {
        // Hiding the old surface also collapses its ranked reaction expansion
        // before the same physical controls are assigned to another post.
        toolbar_->hide();
    }
    disconnect(toolbarPostDestroyed_);
    disconnect(toolbarFlaggedChanged_);
    disconnect(toolbarPinChanged_);
    toolbarPinSession_.clear();

    if (auto* old = toolbarPost_.data()) {
        old->hoverActions_ = nullptr;
        old->reactionQuickBarSlot_ = nullptr;
        old->reactionAffordance_ = nullptr;
        old->threadAffordance_ = nullptr;
        old->replyAffordance_ = nullptr;
        old->bindFollowAffordance(nullptr);
        old->saveAffordance_ = nullptr;
        old->unpinAffordance_ = nullptr;
        old->moreAffordance_ = nullptr;
    }
    toolbarPost_ = post;
    if (!toolbar_) {
        return;
    }
    reactionButton_->setProperty("matterleastPostOwner",
        QVariant::fromValue(static_cast<QObject*>(post)));
    if (!post) {
        return;
    }

    if (post->collection_ == PostWidget::Collection::Pinned && !unpinButton_) {
        unpinButton_ = PostWidget::createHoverButton(toolbar_, QStringLiteral(":/icons/pin"),
                                                     PostWidget::tr("Unpin message"));
        unpinButton_->setObjectName(QStringLiteral("postUnpinButton"));
        unpinButton_->installEventFilter(this);
        toolbar_->layout()->addWidget(unpinButton_);
        connect(unpinButton_, &QPushButton::clicked, this, [this] {
            if (toolbarPost_ && toolbarPost_->collection_ == PostWidget::Collection::Pinned)
                toolbarPost_->requestPin(false);
        });
    }
    post->unpinAffordance_ = unpinButton_;
    if (post->deleteDraft_ && !deleteDraftButton_) {
        deleteDraftButton_ = PostWidget::createHoverButton(toolbar_, QStringLiteral(":/icons/trash"),
            QCoreApplication::translate("ContextMenus", "Delete draft"));
        deleteDraftButton_->setObjectName(QStringLiteral("deleteDraftButton"));
        deleteDraftButton_->installEventFilter(this);
        toolbar_->layout()->addWidget(deleteDraftButton_);
        connect(deleteDraftButton_, &QPushButton::clicked, this, [this] {
            if (toolbarPost_ && toolbarPost_->deleteDraft_ && toolbarPost_->presentationActive())
                toolbarPost_->deleteDraft_();
        });
    }
    if (deleteDraftButton_) deleteDraftButton_->setVisible(bool(post->deleteDraft_));
    post->hoverActions_ = toolbar_;
    post->reactionQuickBarSlot_ = quickBarSlot_;
    post->reactionAffordance_ = reactionButton_;
    post->threadAffordance_ = threadButton_;
    post->replyAffordance_ = replyButton_;
    post->bindFollowAffordance(followButton_);
    post->saveAffordance_ = saveButton_;
    post->moreAffordance_ = moreButton_;
    bindToolbarSession();
    updatePostHoverActionsPalette(*post);

    toolbarPostDestroyed_ = connect(post, &QObject::destroyed, this, [this] {
        // A virtualized post can disappear while the pointer is over chrome.
        // Never retain an action target after the row has been destroyed.
        toolbarPost_.clear();
        reactionButton_->setProperty("matterleastPostOwner",
            QVariant::fromValue(static_cast<QObject*>(nullptr)));
        hideToolbar(true);
    });
    toolbarFlaggedChanged_ = connect(post, &PostWidget::networkActionsChanged, this,
                                     &PostListWidget::bindToolbarSession);
}

void PostListWidget::bindToolbarSession()
{
    auto* session = toolbarPost_ && toolbarPost_->collection_ == PostWidget::Collection::Pinned
        ? toolbarPost_->session() : nullptr;
    if (toolbarPinSession_ != session) {
        disconnect(toolbarPinChanged_);
        toolbarPinSession_ = session;
        if (session) {
            toolbarPinChanged_ = connect(session, &Backend::pinPendingChanged, this, [this](const QString& id) {
                if (toolbarPost_ && toolbarPost_->post.id == id) updateToolbarActions();
            });
        }
    }
    updateToolbarActions();
}

void PostListWidget::updateToolbarActions()
{
    if (!toolbarPost_) {
        return;
    }
    PostWidget& post = *toolbarPost_;
    const bool mixed = post.parentChatArea && post.parentChatArea->inlineThreads();
    threadButton_->setToolTip(mixed ? tr("Reply in thread") : tr("Open thread"));
    threadButton_->setAccessibleName(threadButton_->toolTip());
    if (unpinButton_)
        unpinButton_->setEnabled(toolbarPinSession_ && !toolbarPinSession_->pinChangePending(post.post.id));
    reactionButton_->setEnabled(post.session() != nullptr);
    post.refreshSaveAffordance();
}

void PostListWidget::animateToolbar(bool visible, bool immediate)
{
    toolbarWanted_ = visible && toolbarPost_ && !toolbarPost_->post.isDeleted
        && toolbarPost_->refreshHoverVisibility();
    if (!toolbar_ || !toolbarOpacity_ || !toolbarAnimation_) {
        return;
    }
    toolbarAnimation_->stop();
    if (toolbarWanted_) {
        if (!toolbarIdleTimer_->isActive())
            toolbarIdleTimer_->start();
        positionPostHoverActions(*toolbarPost_);
        toolbar_->show();
        toolbar_->raise();
    } else {
        toolbarIdleTimer_->stop();
    }
    if (immediate) {
        toolbarOpacity_->setOpacity(toolbarWanted_ ? 1.0 : 0.0);
        if (!toolbarWanted_) {
            toolbar_->hide();
        }
        return;
    }
    toolbarAnimation_->setStartValue(toolbarOpacity_->opacity());
    toolbarAnimation_->setEndValue(toolbarWanted_ ? 1.0 : 0.0);
    toolbarAnimation_->start();
}

bool PostListWidget::cursorOverActivePost() const
{
    const auto* post = toolbarPost_.data();
    if (!post || !post->isVisible() || !viewport()->isVisible()) {
        return false;
    }
    const QPoint global = QCursor::pos();
    return viewport()->rect().contains(viewport()->mapFromGlobal(global))
        && post->rect().contains(post->mapFromGlobal(global));
}

void PostListWidget::hideToolbar(bool immediate)
{
    if (toolbarHideTimer_) {
        toolbarHideTimer_->stop();
    }
    if (!immediate && !toolbarWanted_)
        return;
    if (!immediate && toolbarHideTimer_) {
        toolbarHideTimer_->start();
        return;
    }
    animateToolbar(false, true);
}

void PostListWidget::showPostHoverActions(PostWidget& post, bool visible,
                                          bool immediate)
{
    if (!visible) {
        if (toolbarPost_ == &post) {
            hideToolbar(immediate);
        }
        return;
    }

    if (hoverIdleExpired_)
        return;
    ensureHoverActions();
    if (toolbarHideTimer_) {
        toolbarHideTimer_->stop();
    }
    if (toolbarPost_ != &post) {
        setToolbarTarget(&post);
        immediate = true;
    }
    updateToolbarActions();
    animateToolbar(true, immediate);
}

void PostListWidget::positionPostHoverActions(const PostWidget& post)
{
    if (!toolbar_ || toolbarPost_ != &post) {
        return;
    }

    toolbar_->adjustSize();
    const int contentTop = post.presentationHeaderHeight();
    const QPoint origin = post.mapTo(viewport(), QPoint(0, 0));
    const int maxX = std::max(0, viewport()->width() - toolbar_->width() - 4);
    const int maxY = std::max(0, viewport()->height() - toolbar_->height());
    toolbar_->move(
        std::max(0, std::min(origin.x() + post.hoverAnchorRight() - toolbar_->width() - 8, maxX)),
        std::max(0, std::min(origin.y() + contentTop - toolbar_->height() / 2, maxY)));
}

void PostListWidget::updatePostHoverActionsPalette(const PostWidget& post)
{
    if (!toolbar_ || toolbarPost_ != &post) {
        return;
    }
    styleHoverActions(*toolbar_, viewport()->palette().color(viewport()->backgroundRole()),
                      post.palette().color(QPalette::Mid));
}

void PostListWidget::styleHoverActions(QWidget& toolbar, const QColor& base, const QColor& divider)
{
    const auto& roles = selectionColors();
    const bool custom = roles.menuBackground.isValid();
    const QColor background = custom ? roles.menuBackground : base;
    const QColor outline = custom ? roles.menuSeparator() : divider;
    QPalette barPalette;
    barPalette.setColor(QPalette::Window, background);
    barPalette.setColor(QPalette::Button, background);
    toolbar.setPalette(barPalette);

    const auto rgba = [](const QColor& c) {
        return QStringLiteral("rgba(%1,%2,%3,%4)")
            .arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
    };
    toolbar.setStyleSheet(QStringLiteral(
        "QFrame#postHoverActions { background-color: %1;"
        " border: 1px solid %2; border-radius: 5px; }")
        .arg(rgba(background), rgba(outline)));
}

void PostListWidget::clearActiveHover(bool immediate)
{
    clearItemHover();
    if (auto* active = qobject_cast<PostWidget*>(activeHoverPost_.data())) {
        active->setHovered(false, immediate);
    }
    if (toolbarPost_ && toolbarPost_.data() != activeHoverPost_.data())
        toolbarPost_->setHovered(false, immediate);
    activeHoverPost_.clear();
    hoverSessionHasPost_ = false;
    // A missed row Leave may already have cleared the semantic hover owner.
    // Clearing the viewport/chrome hover must still dismiss its last toolbar.
    hideToolbar(immediate);
}

bool PostListWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == threadButton_ && event && event->type() == QEvent::MouseButtonRelease
        && static_cast<QMouseEvent*>(event)->button() == Qt::MiddleButton) {
        if (toolbarPost_) toolbarPost_->handleThreadMiddleClick();
        return true;
    }
    if (event && event->type() == QEvent::Enter
        && OverlayScrollBarManager::isEdgeNavigationExclusion(watched)) {
        // The guards around scroll-to-edge controls are direct scroll-area
        // children. End the semantic hover immediately, preventing the one
        // shared panel from capturing a navigation click.
        clearActiveHover(true);
    }

    if (event && toolbar_) {
        const auto type = event->type();
        if (watched == toolbar_ && type == QEvent::Enter && toolbarHideTimer_) {
            toolbarHideTimer_->stop();
        } else if (watched == toolbar_ && type == QEvent::Leave) {
            hideToolbar();
        } else if (watched == toolbar_ && type == QEvent::Hide
                   && toolbarHideTimer_) {
            toolbarHideTimer_->stop();
        } else if (type == QEvent::Enter
                   && (watched == reactionButton_ || watched == threadButton_
                       || watched == saveButton_ || watched == moreButton_ || watched == unpinButton_ || watched == deleteDraftButton_)
                   && toolbarHideTimer_) {
            toolbarHideTimer_->stop();
        }
    }

    if (watched == viewport() && event) {
        if (event->type() == QEvent::Hide) {
            clearActiveHover(true);
            hideToolbar(true);
        } else if (event->type() == QEvent::Enter) {
            // Enter on the viewport may be a return from the floating toolbar
            // into the same post. There is no guaranteed subsequent row Enter
            // to restore hover, so don't clear a still-physically-hovered post.
            if (!cursorOverActivePost()) {
                clearActiveHover(true);
            }
        } else if (event->type() == QEvent::Leave) {
            clearActiveHover();
        } else if (event->type() == QEvent::Wheel) {
            clearActiveHover(true);
            hideToolbar(true);
        }
    }

    return LongListWidget::eventFilter(watched, event);
}

QString PostListWidget::itemIdentity(const QWidget* widget) const
{
    const auto* postWidget = qobject_cast<const PostWidget*>(widget);
    return postWidget ? postWidget->post.id : QString();
}

} // namespace Mattermost
