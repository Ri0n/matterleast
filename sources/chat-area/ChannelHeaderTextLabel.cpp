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

#include "ChannelHeaderTextLabel.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QAbstractAnimation>
#include <QApplication>
#include <QAbstractTextDocumentLayout>
#include "LinkHover.h"
#include <QDesktopServices>
#include <QEasingCurve>
#include <QEvent>
#include <QPalette>
#include <QPropertyAnimation>
#include "ui/OverlayScrollBarManager.h"
#include <QScrollArea>
#include <QStyle>
#include <memory>
#include <QSizePolicy>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QVector>
#include <QTimer>
#include <QVBoxLayout>

#include "ChatArea.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/emoji/EmojiRegistry.h"
#include "navigation/AppNavigationService.h"
#include "post/MessageContentWidget.h"
#include "post/MessageFormatter.h"
#include "post/UserMentionLinkifier.h"
#include "backend/UserProfileService.h"
#include "info-dialogs/UserProfileDialog.h"
#include "ui/EmojiPresentation.h"
#include "ui/PresenceAvatarLabel.h"

namespace Mattermost {
namespace {

constexpr int PopoverAnimationDurationMs = 180;
constexpr int PopoverHorizontalMargin = 16;
constexpr int PopoverBottomMargin = 8;

void applyCollapsedColors(QTextDocument& document, const QPalette& palette)
{
    // QLabel caches exported HTML. Explicitly resolve the foreground roles
    // against the current header palette, rather than relying on the HTML
    // importer's default text color or the previous application scheme.
    struct Span { int position; int length; bool link; };
    QVector<Span> spans;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (fragment.isValid() && !fragment.charFormat().isImageFormat())
                spans.push_back({fragment.position(), fragment.length(),
                                 fragment.charFormat().isAnchor()});
        }
    }
    for (const auto& span : spans) {
        QTextCursor cursor(&document);
        cursor.setPosition(span.position);
        cursor.setPosition(span.position + span.length, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        if (span.link) format.setFontUnderline(false);
        format.setForeground(palette.color(span.link ? QPalette::Link : QPalette::WindowText));
        cursor.mergeCharFormat(format);
    }
}

QString formatCollapsedTopic(QTextDocument& document, const QString& text,
                             const QFont& font, EmojiRegistry* registry,
                             const QString& teamName, const QPalette& palette)
{
    const QString html = EmojiPresentation::normalizeHtml(
        MessageFormatter::formatMessageText(text, registry),
        font,
        EmojiPresentation::Mode::Inline,
        registry);

    document.setDefaultFont(font);
    document.setDocumentMargin(0);
    document.setHtml(html);
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    // Reset heading metrics only in the collapsed copy, preserving links and emphasis.
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        auto format = block.blockFormat();
        if (!format.headingLevel()) continue;
        QTextCursor cursor(block);
        format.setHeadingLevel(0);
        format.setTopMargin(0);
        format.setBottomMargin(0);
        cursor.setBlockFormat(format);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        QTextCharFormat compact;
        compact.setProperty(QTextFormat::FontSizeAdjustment, 0);
        if (font.pointSizeF() > 0)
            compact.setFontPointSize(font.pointSizeF());
        else if (font.pixelSize() > 0)
            compact.setProperty(QTextFormat::FontPixelSize, font.pixelSize());
        cursor.mergeCharFormat(compact);
    }
#endif

    EmojiPresentation::applyUnicode(document, EmojiPresentation::Mode::Inline);

    // Use the same ~channel/@user linkification rules as post messages,
    // after the rich-text/emoji document has been constructed.
    UserMentionLinkifier::linkify(document, {}, teamName);
    applyCollapsedColors(document, palette);
    return MessageFormatter::htmlWithLinkToolTips(document.toHtml());
}

} // namespace

ChannelHeaderTextLabel::ChannelHeaderTextLabel(QWidget* parent)
    : QLabel(parent)
{
    setTextFormat(Qt::RichText);
    setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::TextSelectableByMouse);
    setOpenExternalLinks(false);
    setWordWrap(false);
    setMinimumWidth(0);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    installEventFilter(this);
    // A styled label can keep a resolved palette even when its parent
    // changes. Observe the actual surface containing the topic.
    if (parent)
        parent->installEventFilter(this);

    connect(this, &QLabel::linkActivated, this, [this](const QString& href) {
        openLink(QUrl(href));
    });
    // Unlike QTextBrowser, QLabel does not forward rich-text title/toolTip
    // attributes to QWidget's tooltip system. Its text control already knows
    // which anchor is under the mouse and exposes it through linkHovered.
    // Reuse that hit testing rather than re-parsing HTML or tracking pixels.
    connect(this, &QLabel::linkHovered, this, [this](const QString& href) {
        // QLabel may suppress a repeated linkHovered for the same href after
        // leave/re-enter. Cache the href independently from the QWidget
        // tooltip, which Qt may clear during Leave processing.
        // A linkHovered("") event during Leave must not forget the link.
        if (!href.isEmpty() || _pointerOverLabel)
            _hoveredLinkHref = href;
        setToolTip(href);
    });
    _showTimer.setSingleShot(true);
    _showTimer.setInterval(std::clamp(
        style()->styleHint(QStyle::SH_ToolTip_WakeUpDelay, nullptr, this),
        250, 700));
    connect(&_showTimer, &QTimer::timeout, this,
            &ChannelHeaderTextLabel::showPopover);

    hideTimer.setSingleShot(true);
    hideTimer.setInterval(120);
    connect(&hideTimer, &QTimer::timeout, this, &ChannelHeaderTextLabel::hidePopover);

    _collapsedDocument = new QTextDocument(this);
    updateCollapsedHeight();
}

void ChannelHeaderTextLabel::displayTopic(int position)
{
    if (formattedText.isEmpty()) return;
    _hoveredStart = position;
    QString html = formattedText;
    if (position >= 0) {
        // Export only this occurrence with an underline. Keep the source
        // document intact for asynchronous display-name resolution.
        std::unique_ptr<QTextDocument> copy(_collapsedDocument->clone());
        QTextCursor cursor(copy.get());
        cursor.setPosition(position + 1);
        cursor = hoveredAnchor(copy.get(), position, cursor.charFormat().anchorHref());
        QTextCharFormat underline;
        underline.setFontUnderline(true);
        cursor.mergeCharFormat(underline);
        html = MessageFormatter::htmlWithLinkToolTips(copy->toHtml());
    }
    html.replace(QStringLiteral("<a href="), QStringLiteral("<a style=\"text-decoration:none\" href="));
    QLabel::setText(html);
}

void ChannelHeaderTextLabel::mouseMoveEvent(QMouseEvent* event)
{
    QLabel::mouseMoveEvent(event);
    if (hasSelectedText() || formattedText.isEmpty() || event->buttons()) return;
    int start = -1;
    if (!_hoveredLinkHref.isEmpty()) {
        const QPointF local = event->pos() - contentsRect().topLeft();
        const QPointF point(local.x(), local.y() - (contentsRect().height() - _collapsedDocument->size().height()) / 2);
        const int pos = _collapsedDocument->documentLayout()->hitTest(point, Qt::ExactHit);
        const auto cursor = hoveredAnchor(_collapsedDocument, pos, _hoveredLinkHref);
        if (!cursor.isNull()) start = cursor.selectionStart();
    }
    if (start != _hoveredStart) displayTopic(start);
}

const QPalette& ChannelHeaderTextLabel::topicPalette() const
{
    return parentWidget() ? parentWidget()->palette() : palette();
}

void ChannelHeaderTextLabel::setText(const QString& text)
{
    // Do not keep the URL tooltip from a previously hovered link after the
    // content changes (e.g. the user switches to another channel).
    _hoveredLinkHref.clear();
    setToolTip(QString());
    ensureEmojiRegistry();
    // A direct-message presence is presentation state, not channel header text.
    // Route it to the avatar badge so we use the same AvatarUtils visual as the
    // timeline and never depend on rich-text foreground palette propagation.
    if (presenceRoutingEnabled && PresenceAvatarLabel::isPresenceStatus(text)) {
        sourceText.clear();
        formattedText.clear();
        popoverSourceText.clear();
        if (_collapsedDocument) {
            _collapsedDocument->clear();
        }
        QLabel::clear();
        hidePopoverImmediately();
        if (popoverContent) {
            popoverContent->clear();
            popoverContent->setMinimumHeight(0);
        }
        if (QWidget* host = parentWidget()) {
            if (auto* avatar = host->findChild<PresenceAvatarLabel*>(
                    QStringLiteral("userAvatar"))) {
                avatar->setStatus(text);
            }
        }
        hide();
        return;
    }

    sourceText = text;

    // QTextDocument::toHtml() returns a complete HTML document even for an
    // empty Markdown source. Keep QLabel::text() genuinely empty here because
    // ChatArea uses text().isEmpty() to decide whether a DM presence value still
    // needs to be installed.
    if (text.isEmpty()) {
        formattedText.clear();
        popoverSourceText.clear();
        if (_collapsedDocument) {
            _collapsedDocument->clear();
        }
        QLabel::setText(QString());
        updateCollapsedHeight();
        hidePopoverImmediately();
        if (popoverContent) {
            popoverContent->clear();
            popoverContent->setMinimumHeight(0);
        }
        hide();
        return;
    }

    show();
    // Measure and linkify only the preview. The popover renders sourceText
    // unchanged, including heading sizes and subsequent lines.
    const QString firstLine = text.section(QLatin1Char('\n'), 0, 0).trimmed();
    formattedText = formatCollapsedTopic(
        *_collapsedDocument, firstLine.isEmpty() ? text : firstLine,
        font(), _emojiRegistry, _linkTeamName, topicPalette());
    displayTopic();
    updateCollapsedHeight();

    // Unlike a post, the collapsed QLabel holds exported HTML rather than a
    // live QTextBrowser document. Keep its QTextDocument alive so the same
    // resolver can fill in human-readable channel names asynchronously, then
    // export the new HTML without reconstructing the topic widget.
    if (Backend* backend = linkBackend()) {
        UserMentionLinkifier::resolveChannelDisplayNames(
            *_collapsedDocument, *backend, _linkTeamName, this, [this] {
                if (sourceText.isEmpty() || !_collapsedDocument) {
                    return;
                }
                applyCollapsedColors(*_collapsedDocument, topicPalette());
                formattedText = MessageFormatter::htmlWithLinkToolTips(
                    _collapsedDocument->toHtml());
                displayTopic();
                updateCollapsedHeight();
            });
    }

    if (popoverContent && popoverSourceText != sourceText) {
        popoverContent->setMinimumHeight(0);
        popoverContent->setMessage(sourceText);
        popoverSourceText = sourceText;
    }

    if (popover && popover->isVisible()) {
        if (isOverflowing()) {
            QTimer::singleShot(0, this, [this] {
                if (popover && popover->isVisible()) {
                    updatePopoverGeometry(true);
                }
            });
        } else {
            hidePopover();
        }
    }
}

void ChannelHeaderTextLabel::refreshPalette()
{
    if (paletteRefreshPending)
        return;
    paletteRefreshPending = true;
    QTimer::singleShot(0, this, [this] {
        paletteRefreshPending = false;
        if (_collapsedDocument && !sourceText.isEmpty()) {
            applyCollapsedColors(*_collapsedDocument, topicPalette());
            const QString html = MessageFormatter::htmlWithLinkToolTips(_collapsedDocument->toHtml());
            if (formattedText != html) {
                formattedText = html;
                displayTopic();
                updateCollapsedHeight();
            }
        }
        if (popover) {
            QPalette panelPalette = QApplication::palette();
            panelPalette.setColor(QPalette::Base, panelPalette.color(QPalette::Window));
            if (popover->palette() != panelPalette)
                popover->setPalette(panelPalette);
            if (popover->isVisible())
                updatePopoverGeometry(false);
        }
    });
}

void ChannelHeaderTextLabel::setLinkHandler(LinkHandler handler)
{
    linkHandler = std::move(handler);
}

void ChannelHeaderTextLabel::setLinkTeamName(const QString& teamName)
{
    if (_linkTeamName == teamName) {
        return;
    }
    _linkTeamName = teamName;
    // The source Markdown may be unchanged while its ~channel destinations
    // change with the team. Invalidate the expanded topic's render cache too.
    popoverSourceText.clear();
    if (!sourceText.isEmpty()) {
        setText(sourceText);
    }
}

QSize ChannelHeaderTextLabel::sizeHint() const
{
    return QSize(0, std::max(1, fontMetrics().lineSpacing() + 6));
}

QSize ChannelHeaderTextLabel::minimumSizeHint() const
{
    return QSize(0, std::max(1, fontMetrics().lineSpacing() + 6));
}

void ChannelHeaderTextLabel::updateCollapsedHeight()
{
    const int height = std::max(1, fontMetrics().lineSpacing() + 6);
    setMinimumHeight(height);
    setMaximumHeight(height);
}

int ChannelHeaderTextLabel::previewWidth() const
{
    return sourceText.isEmpty() || sourceText.startsWith(QLatin1Char('\n'))
        || !_collapsedDocument || _collapsedDocument->isEmpty()
        ? 0 : QLabel::sizeHint().width() + 4;
}

void ChannelHeaderTextLabel::setInlineTitle(QLabel* title)
{
    inlineTitle = title;
    if (popover && popover->isVisible())
        QTimer::singleShot(0, this, [this] {
            if (popover && popover->isVisible()) updatePopoverGeometry(false);
        });
}

bool ChannelHeaderTextLabel::isOverflowing() const
{
    if (sourceText.isEmpty() || width() <= 0) {
        return false;
    }

    if (QStringView(sourceText).trimmed().contains(QLatin1Char('\n'))) {
        return true;
    }

    // QLabel already owns the parsed rich-text document and measures its
    // unwrapped natural width in QLabel::sizeHint(). Our override deliberately
    // reports zero width to the parent layout, so call the base class here.
    // Keep the existing small overflow tolerance for clipped glyph edges.
    return QLabel::sizeHint().width() > std::max(1, width() - 4);
}

void ChannelHeaderTextLabel::ensurePopover()
{
    QWidget* host = nullptr;
    for (QWidget* candidate = this; candidate; candidate = candidate->parentWidget()) {
        if (qobject_cast<ChatArea*>(candidate)) {
            host = candidate;
            break;
        }
    }
    if (!host) {
        host = window();
    }
    if (!host) {
        return;
    }

    if (popover && popover->parentWidget() == host) {
        return;
    }

    if (popoverAnimation) {
        popoverAnimation->stop();
    }
    if (popover) {
        popover->deleteLater();
    }
    popoverSourceText.clear();
    popoverContent.clear();
    popoverContainer.clear();
    popoverAnimation.clear();

    auto* scrollArea = new QScrollArea(host);
    scrollArea->setObjectName(QStringLiteral("channelHeaderTextPopover"));
    OverlayScrollBarManager::useNativeScrollBars(*scrollArea);
    scrollArea->viewport()->installEventFilter(this);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setAutoFillBackground(true);
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // Install the panel palette before any message children are rendered.
    // Animation/layout updates must not trigger a palette-driven rebuild.
    QPalette panelPalette = QApplication::palette();
    panelPalette.setColor(QPalette::Base, panelPalette.color(QPalette::Window));
    scrollArea->setPalette(panelPalette);

    auto* container = new QWidget;
    container->setObjectName(QStringLiteral("channelHeaderTextPopoverContainer"));
    auto* layout = new QVBoxLayout(container);
    layout->setSpacing(0);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* content = new MessageContentWidget;
    content->setEmojiRegistry(_emojiRegistry);
    content->setObjectName(QStringLiteral("channelHeaderTextPopoverContent"));
    content->setMinimumWidth(0);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    layout->addWidget(content);
    scrollArea->setWidget(container);

    // MessageContentWidget replaces its QTextBrowser children after every
    // message/emoji/palette refresh. Re-linkify the new documents each time.
    bindMarkdownLinks(*content);
    connect(content, &MessageContentWidget::dimensionsChanged, this, [this] {
        if (!popover || !popover->isVisible()) {
            return;
        }
        QTimer::singleShot(0, this, [this] {
            if (popover && popover->isVisible()) {
                updatePopoverGeometry(true);
            }
        });
    });

    scrollArea->hide();
    // The popup owns hover as one region. Listening to Leave on its viewport,
    // container and content causes false exits while the pointer merely moves
    // between nested children, which can start a hide
    // while the user is still inside the popup.
    scrollArea->installEventFilter(this);

    popover = scrollArea;
    popoverContainer = container;
    popoverContent = content;

    auto* animation = new QPropertyAnimation(scrollArea, "geometry", this);
    animation->setObjectName(QStringLiteral("channelHeaderTextPopoverAnimation"));
    animation->setDuration(PopoverAnimationDurationMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation, &QPropertyAnimation::finished,
            this, &ChannelHeaderTextLabel::schedulePopoverHide);
    popoverAnimation = animation;
}

void ChannelHeaderTextLabel::updatePopoverMargins()
{
    if (!popover || !popoverContainer || !popoverContainer->layout()) {
        return;
    }

    QWidget* host = popover->parentWidget();
    if (!host) {
        return;
    }

    // The QScrollArea itself cannot provide content padding: its contents
    // margins do not inset the viewport. Put the spacing on the scrollable
    // container layout so it affects the actual rendered message and scroll
    // extent. Keep the first line at the exact same x as the collapsed topic.
    //
    // QLabel rich text is not painted directly at contentsRect().left().
    // QLabelPrivate::documentRect() additionally applies QLabel::margin()
    // and the effective indent. Mirror that public part of the calculation
    // here so hover expansion targets the actual collapsed text origin.
    QRect collapsedDocumentRect = contentsRect();
    const int labelMargin = margin();
    collapsedDocumentRect.adjust(
        labelMargin, labelMargin, -labelMargin, -labelMargin);

    int effectiveIndent = indent();
    if (effectiveIndent < 0 && frameWidth()) {
        effectiveIndent = fontMetrics().horizontalAdvance(QLatin1Char('x')) / 2
            - labelMargin;
    }
    if (effectiveIndent > 0 && (alignment() & Qt::AlignLeft)) {
        collapsedDocumentRect.setLeft(
            collapsedDocumentRect.left() + effectiveIndent);
    }

    const int textLeft = inlineTitle
        ? inlineTitle->mapTo(host, QPoint()).x()
        : mapTo(host, QPoint(collapsedDocumentRect.left(), 0)).x();

    // MessageContentWidget itself has zero layout margins, but QTextBrowser's
    // actual text origin can still be inset by the active QStyle/viewport and
    // document layout. Compensate that runtime inset instead of baking in a
    // theme-specific pixel adjustment.
    int renderedTextInset = 0;
    if (popoverContent) {
        if (auto* browser = popoverContent->findChild<QTextBrowser*>(
                QStringLiteral("messageRichText"))) {
            renderedTextInset = browser->viewport()
                                    ->mapTo(popoverContent, QPoint(0, 0))
                                    .x();
            const QTextBlock firstBlock = browser->document()->firstBlock();
            if (firstBlock.isValid() && browser->document()->documentLayout()) {
                renderedTextInset += static_cast<int>(std::lround(
                    browser->document()->documentLayout()
                        ->blockBoundingRect(firstBlock)
                        .left()));
            }
        }
    }

    const int leftMargin = std::max(0, textLeft - renderedTextInset);
    popoverContainer->layout()->setContentsMargins(
        leftMargin, 0, PopoverHorizontalMargin, PopoverBottomMargin);
    popoverContainer->updateGeometry();
}

void ChannelHeaderTextLabel::bindMarkdownLinks(MessageContentWidget& content)
{
    connect(&content, &MessageContentWidget::contentRebuilt, this,
            [this, &content] { configureMarkdownLinks(content); });
}

void ChannelHeaderTextLabel::configureMarkdownLinks(MessageContentWidget& content)
{
    const auto browsers = content.findChildren<QTextBrowser*>();
    for (QTextBrowser* browser : browsers) {
        // Match PostWidget: do not let QTextBrowser follow URLs itself.
        // Every click, including absolute HTTP(S) links to Mattermost chats,
        // must reach openLink() and AppNavigationService.
        browser->setOpenLinks(false);
        browser->setOpenExternalLinks(false);
        // Every contentRebuilt reuses the post linkifier and channel display
        // resolver. Reconnect anchorClicked only once per QTextBrowser.
        UserMentionLinkifier::linkify(*browser->document(), {}, _linkTeamName);
        if (Backend* backend = linkBackend()) {
            QPointer<QTextBrowser> guard(browser);
            UserMentionLinkifier::resolveChannelDisplayNames(
                *browser->document(), *backend, _linkTeamName, this,
                [this, guard, inPopover = &content == popoverContent.data()] {
                    if (guard && inPopover && popover && popover->isVisible()) {
                        updatePopoverGeometry(true);
                    }
                });
        }
        if (browser->property("channelHeaderLinkConfigured").toBool()) {
            continue;
        }
        browser->setProperty("channelHeaderLinkConfigured", true);
        connect(browser, &QTextBrowser::anchorClicked, this,
                [this](const QUrl& url) { openLink(url); });
    }
}

int ChannelHeaderTextLabel::popoverTop(QWidget* host) const
{
    // Leave the channel name and its controls accessible while expanded.
    return qMax(0, mapTo(host, QPoint(0, inlineTitle ? height() : 0)).y());
}

QRect ChannelHeaderTextLabel::targetPopoverGeometry() const
{
    if (!popover || !popoverContent) {
        return QRect();
    }

    QWidget* host = popover->parentWidget();
    if (!host) {
        return QRect();
    }

    const int top = popoverTop(host);
    const int popupWidth = std::max(1, host->width());
    const int availableHeight = std::max(1, host->height() - top);
    const int halfChatHeight = std::max(height(), host->height() / 2);
    const int maximumHeight = std::min(availableHeight, halfChatHeight);
    const int contentHeight = std::max(height(), popoverContent->sizeHint().height());
    const QMargins margins = popoverContainer && popoverContainer->layout()
        ? popoverContainer->layout()->contentsMargins()
        : QMargins();
    const int naturalHeight = contentHeight + margins.top() + margins.bottom();
    const int popupHeight = std::min(naturalHeight, maximumHeight);

    return QRect(0, top, popupWidth, std::max(1, popupHeight));
}

void ChannelHeaderTextLabel::updatePopoverGeometry(bool animate)
{
    // Only explicit re-entry may reverse a collapse, including the deferred hide.
    if (hideAfterAnimation || !popover || !popoverContent) {
        return;
    }

    QWidget* host = popover->parentWidget();
    if (!host) {
        return;
    }

    updatePopoverMargins();

    const int contentHeight = std::max(height(), popoverContent->sizeHint().height());
    popoverContent->setMinimumHeight(contentHeight);

    const QRect target = targetPopoverGeometry();
    if (!target.isValid()) {
        return;
    }

    if (animate && popover->isVisible()) {
        animatePopoverTo(target, false);
    } else {
        if (popoverAnimation) {
            popoverAnimation->stop();
        }
        popover->setGeometry(target);
    }
    popover->raise();
    if (auto* frame = host->findChild<QWidget*>(QStringLiteral("vimZone"), Qt::FindDirectChildrenOnly))
        popover->stackUnder(frame);
}

void ChannelHeaderTextLabel::animatePopoverTo(const QRect& target, bool hideAfter)
{
    if (!popover || !popoverAnimation || !target.isValid()) {
        return;
    }

    popoverAnimation->stop();
    hideAfterAnimation = hideAfter;

    if (popover->geometry() == target) {
        if (hideAfterAnimation) {
            schedulePopoverHide();
        }
        return;
    }

    popoverAnimation->setStartValue(popover->geometry());
    popoverAnimation->setEndValue(target);
    popoverAnimation->start();
}

void ChannelHeaderTextLabel::schedulePopoverHide()
{
    if (!hideAfterAnimation) {
        return;
    }

    // Never hide a QWidget synchronously from the animation callback. A mouse
    // event may still be dispatching through one of the popup's descendants.
    // Defer the visibility change one turn; showPopover() cancels it simply by
    // clearing hideAfterAnimation when the pointer comes back meanwhile.
    QTimer::singleShot(0, this, [this] {
        if (!hideAfterAnimation) {
            return;
        }
        if (popover) {
            popover->hide();
        }
        hideAfterAnimation = false;
    });
}

void ChannelHeaderTextLabel::showPopover()
{
    _showTimer.stop();
    hideTimer.stop();
    if (!isOverflowing()) {
        return;
    }

    ensurePopover();
    if (!popover || !popoverContent) {
        return;
    }

    if (popoverAnimation) {
        popoverAnimation->stop();
    }
    hideAfterAnimation = false;

    // Re-entering while the panel is collapsing must only reverse the animation.
    // Rebuilding MessageContentWidget here destroys QTextBrowser children that
    // may still be the current QApplication mouse target, which can leave Qt
    // dereferencing a dead QWidget later in sendMouseEvent/mapFromGlobal.
    if (popoverSourceText != sourceText) {
        popoverContent->setMinimumHeight(0);
        popoverContent->setMessage(sourceText);
        popoverSourceText = sourceText;
    }
    updatePopoverMargins();

    QWidget* host = popover->parentWidget();
    if (!host) {
        return;
    }
    const QRect collapsed(0, popoverTop(host),
                          std::max(1, host->width()), std::max(1, height()));

    if (!popover->isVisible()) {
        popover->setGeometry(collapsed);
        popover->show();
    }
    popover->raise();

    // The message renderer finalizes wrapped text heights on the next event-loop
    // turn. Start with whatever is already known, then smoothly retarget once the
    // final dimensions arrive instead of flashing a full-size panel immediately.
    updatePopoverGeometry(true);
    QTimer::singleShot(0, this, [this] {
        if (popover && popover->isVisible()) {
            updatePopoverGeometry(true);
        }
    });
}

void ChannelHeaderTextLabel::schedulePopoverShow()
{
    if (isOverflowing()) {
        _showTimer.start();
    }
}

void ChannelHeaderTextLabel::cancelPopoverShow()
{
    _showTimer.stop();
}

void ChannelHeaderTextLabel::hidePopoverSoon()
{
    hideTimer.start();
}

void ChannelHeaderTextLabel::hidePopover()
{
    hideTimer.stop();
    if (!popover || !popover->isVisible()) {
        return;
    }

    QRect collapsed = popover->geometry();
    collapsed.setHeight(std::max(1, height()));
    animatePopoverTo(collapsed, true);
}

void ChannelHeaderTextLabel::hidePopoverImmediately()
{
    _showTimer.stop();
    hideTimer.stop();
    hideAfterAnimation = false;
    if (popoverAnimation) {
        popoverAnimation->stop();
    }
    if (popover) {
        popover->hide();
    }
}

void ChannelHeaderTextLabel::ensureEmojiRegistry()
{
    if (_emojiRegistry) {
        return;
    }

    for (QWidget* host = parentWidget(); host; host = host->parentWidget()) {
        auto* area = qobject_cast<ChatArea*>(host);
        if (!area) {
            continue;
        }

        auto* account = area->account();
        if (!account)
            return;
        _emojiRegistry = &account->emojiRegistry();
        _emojiAddedConnection = connect(
            _emojiRegistry, &EmojiRegistry::customEmojiAdded,
            this, [this](const QString& name) {
                const QString token =
                    QLatin1Char(':') + name + QLatin1Char(':');
                if (sourceText.contains(token)) {
                    setText(sourceText);
                }
            });
        if (popoverContent) {
            popoverContent->setEmojiRegistry(_emojiRegistry);
        }
        return;
    }
}

Backend* ChannelHeaderTextLabel::linkBackend() const
{
    for (QWidget* host = parentWidget(); host; host = host->parentWidget()) {
        if (auto* area = qobject_cast<ChatArea*>(host)) {
            return area->session();
        }
    }
    return nullptr;
}

void ChannelHeaderTextLabel::openLink(const QUrl& url)
{
    if (!url.isValid()) {
        return;
    }
    if (linkHandler) {
        linkHandler(url);
        return;
    }

    // Route semantic links just like PostWidget, but through the parent
    // ChatArea instead of opening an internal mention URL in a web browser.
    for (QWidget* host = parentWidget(); host; host = host->parentWidget()) {
        if (auto* area = qobject_cast<ChatArea*>(host)) {
            if (url.scheme() == QStringLiteral("mattermost-user")) {
                const QString username = url.path().mid(1);
                if (auto* session = area->session(); session && !username.isEmpty()) {
                    QPointer<ChatArea> guard(area);
                    QPointer<Backend> sessionGuard(session);
                    UserProfileService::instance(*session)
                        .ensureUserByUsername(username,
                            [guard, sessionGuard](const BackendUser* user) {
                        if (guard && sessionGuard && guard->session() == sessionGuard.data() && user) {
                            UserProfileDialog::showTransient(
                                *guard->account(), *user, guard);
                        }
                    });
                }
                return;
            }
            if (auto* account = area->account())
                account->navigation().openUrl(url);
            return;
        }
    }
    QDesktopServices::openUrl(url);
}

bool ChannelHeaderTextLabel::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Wheel && popover
        && (watched == popover || watched == popover->viewport())) {
        event->accept();
        return true;
    }
    if (watched == parentWidget() && event->type() == QEvent::PaletteChange)
        refreshPalette();
    const bool isLabel = watched == this;
    const bool isPopover = popover && watched == popover.data();

    if (isLabel || isPopover) {
        switch (event->type()) {
        case QEvent::Enter:
            hideTimer.stop();
            if (isLabel) {
                _pointerOverLabel = true;
                // Re-entry over the same link need not emit linkHovered anew.
                // The next mouse move over plain text clears it normally.
                if (!_hoveredLinkHref.isEmpty())
                    setToolTip(_hoveredLinkHref);
                if (popover && popover->isVisible()) {
                    // Returning while collapsing should revive it immediately.
                    showPopover();
                } else {
                    schedulePopoverShow();
                }
            } else if (isPopover && hideAfterAnimation) {
                showPopover();
            }
            break;
        case QEvent::Leave:
            if (isLabel) {
                _pointerOverLabel = false;
                if (!hasSelectedText()) displayTopic();
                cancelPopoverShow();
                setToolTip(QString());
            }
            hidePopoverSoon();
            break;
        case QEvent::Resize:
            if (isLabel && popover && popover->isVisible()) {
                if (isOverflowing()) {
                    updatePopoverGeometry(true);
                } else {
                    hidePopover();
                }
            }
            break;
        case QEvent::Hide:
            if (isLabel) {
                hidePopoverImmediately();
            }
            break;
        case QEvent::FontChange:
            if (isLabel) {
                updateCollapsedHeight();
                if (!sourceText.isEmpty()) {
                    setText(sourceText);
                }
            }
            break;
        case QEvent::PaletteChange:
        case QEvent::ApplicationPaletteChange:
            if (isLabel)
                refreshPalette();
            break;
        default:
            break;
        }
    }

    return QLabel::eventFilter(watched, event);
}

} // namespace Mattermost
