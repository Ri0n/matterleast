/**
 * Copyright 2026 Sergei Ilinykh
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

#include <functional>

#include <QLabel>
#include <QPointer>
#include <QRect>
#include <QTimer>
#include <QUrl>

class QPropertyAnimation;
class QScrollArea;
class QTextDocument;

namespace Mattermost {

class Backend;
class EmojiRegistry;
class MessageContentWidget;

/**
 * Compact channel-header text with Mattermost-like Markdown hover expansion.
 *
 * The collapsed label remains one line high. Overflowing/multiline text is
 * shown in an overlay using the same renderer as ordinary messages, so code
 * blocks and other Markdown stay visually consistent without changing the chat
 * layout or moving the currently visible posts.
 */
class ChannelHeaderTextLabel final: public QLabel
{
    Q_OBJECT
public:
    using LinkHandler = std::function<void(const QUrl&)>;

    explicit ChannelHeaderTextLabel(QWidget* parent = nullptr);

    // QLabel::setText() is not virtual, but ui_ChatArea stores this concrete
    // type, so ChatArea's existing calls resolve to this formatting wrapper.
    void setText(const QString& text);
    void refreshPalette();
    int previewWidth() const;
    void setInlineTitle(QLabel* title);
    void setLinkHandler(LinkHandler handler);
    void bindMarkdownLinks(MessageContentWidget& content);
    // The same team slug used to resolve ~channel references in chat posts.
    void setLinkTeamName(const QString& teamName);
    void setPresenceRoutingEnabled(bool enabled) { presenceRoutingEnabled = enabled; }

    // Rich-text QLabel uses its unwrapped document width as a minimum hint.
    // A topic must never dictate a thread-window or chat-pane width.
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    // Slots so the hover state transitions can be exercised directly in GUI
    // tests without synthesizing platform mouse events under the offscreen QPA.
    void showPopover();
    void hidePopover();
    void schedulePopoverShow();
    void cancelPopoverShow();

private:
    void displayTopic(int position = -1);
    void mouseMoveEvent(QMouseEvent*) override;
    int _hoveredStart = -1;
    bool isOverflowing() const;
    void ensurePopover();
    void updatePopoverGeometry(bool animate);
    QRect targetPopoverGeometry() const;
    int popoverTop(QWidget* host) const;
    void updatePopoverMargins();
    void configureMarkdownLinks(MessageContentWidget& content);
    void animatePopoverTo(const QRect& target, bool hideAfterAnimation);
    void schedulePopoverHide();
    void hidePopoverSoon();
    void hidePopoverImmediately();
    const QPalette& topicPalette() const;
    void updateCollapsedHeight();
    void openLink(const QUrl& url);
    void ensureEmojiRegistry();
    Backend* linkBackend() const;

    QPointer<QLabel> inlineTitle;
    QString sourceText;
    QPointer<QTextDocument> _collapsedDocument;
    QString _linkTeamName;
    QString formattedText;
    QString popoverSourceText;
    QString _hoveredLinkHref;
    bool _pointerOverLabel = false;
    bool paletteRefreshPending = false;
    QPointer<QScrollArea> popover;
    QPointer<QWidget> popoverContainer;
    QPointer<MessageContentWidget> popoverContent;
    QPointer<QPropertyAnimation> popoverAnimation;
    QTimer _showTimer;
    QTimer hideTimer;
    LinkHandler linkHandler;
    bool presenceRoutingEnabled = true;
    bool hideAfterAnimation = false;
    EmojiRegistry* _emojiRegistry = nullptr;
    QMetaObject::Connection _emojiAddedConnection;
};

} // namespace Mattermost
