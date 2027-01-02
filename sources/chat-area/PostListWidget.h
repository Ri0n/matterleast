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

#pragma once

#include <QColor>
#include <QPointer>
#include <QPixmap>
#include <QMetaObject>

#include "widgets/LongListWidget.h"

class QFrame;
class QGraphicsOpacityEffect;
class QPropertyAnimation;
class QPushButton;
class QTimer;
class QEvent;

namespace Mattermost {
class Backend;
class PostWidget;

/**
 * Shared presentation policy for virtualized lists whose rows contain posts.
 *
 * LongListWidget deliberately owns only generic virtualization and scrolling.
 * PostListWidget adds the visual/list tuning common to chat timelines and
 * Saved/Search/Pinned post collections so those views cannot drift apart.
 */
class PostListWidget : public LongListWidget
{
public:
    explicit PostListWidget(QWidget* parent = nullptr);
    ~PostListWidget() override;
    QColor chatBackgroundColor() const
    {
        return chatBackground_.isValid() ? chatBackground_ : viewport()->palette().color(QPalette::Base);
    }
    static QColor postHoverOverlay(const QPalette& palette);

    // One floating action frame is owned by each list, never by its rows.
    void showPostHoverActions(PostWidget& post, bool visible, bool immediate);
    void positionPostHoverActions(const PostWidget& post);
    static void styleHoverActions(QWidget& toolbar, const QColor& background, const QColor& outline);
    void updatePostHoverActionsPalette(const PostWidget& post);
    void noteMouseActivity(QWidget* receiver, const QPoint& local, bool moving);
    void clearTextSelections(const QWidget* receiver = nullptr);

protected:
    bool animateWheelSteps() const override { return true; }
    void destroyItemWidget(int index, QWidget* widget) override;
    /** All post-based LongLists use the semantic post ID as their stable row key. */
    QString itemIdentity(const QWidget* widget) const override;
    QColor hoverHighlightOverlayColor() const override;
    QRect hoverHighlightRect(const QWidget* row) const override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void refreshChatWallpaper();
    void activateHoverPost(QWidget* row, PostWidget* current);
    void clearActiveHover(bool immediate = false);
    void ensureHoverActions();
    void setToolbarTarget(PostWidget* post);
    void animateToolbar(bool visible, bool immediate = false);
    void bindToolbarSession();
    void updateToolbarActions();
    void hideToolbar(bool immediate = false);
    bool cursorOverActivePost() const;

    QPointer<PostWidget> toolbarPost_;
    QFrame* toolbar_ = nullptr;
    QWidget* quickBarSlot_ = nullptr;
    QPushButton* reactionButton_ = nullptr;
    QPushButton* threadButton_ = nullptr;
    QPushButton* replyButton_ = nullptr;
    QPushButton* followButton_ = nullptr;
    QPushButton* saveButton_ = nullptr;
    QPushButton* moreButton_ = nullptr;
    QPushButton* unpinButton_ = nullptr;
    QPushButton* deleteDraftButton_ = nullptr;
    QGraphicsOpacityEffect* toolbarOpacity_ = nullptr;
    QPropertyAnimation* toolbarAnimation_ = nullptr;
    QTimer* toolbarHideTimer_ = nullptr;
    QTimer* toolbarIdleTimer_ = nullptr;
    QMetaObject::Connection toolbarPostDestroyed_;
    QMetaObject::Connection toolbarFlaggedChanged_;
    QPointer<Backend> toolbarPinSession_;
    QMetaObject::Connection toolbarPinChanged_;
    bool toolbarWanted_ = false;

    bool bubbleTheme_ = false;
    QColor chatBackground_;
    QPixmap chatWallpaper_;
    bool customWallpaper_ = false;
    QPointer<QWidget> activeHoverPost_;
    bool hoverSessionHasPost_ = false;
    bool hoverIdleExpired_ = false;
};

} // namespace Mattermost
