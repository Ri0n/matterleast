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

#include "ui/ShortcutBindings.h"
#include "ChatArea.h"

#include <algorithm>

#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QFont>
#include "ComposerMetrics.h"
#include <QApplication>
#include <QTextDocument>
#include "Settings.h"
#include "options/MLOptions.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QLayout>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QScrollArea>
#include <QPalette>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextEdit>
#include <QTimer>

#include "ChatLogWidget.h"
#include "FormattingToolbarOverlay.h"
#include "ui/ApplicationAppearance.h"
#include "ui/FocusColor.h"
#include "outgoing-post/ComposerPreviewMarkdown.h"
#include "post/MessageContentWidget.h"
#include "QuotedReplyController.h"
#include "outgoing-post/MentionAutocomplete.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "integrations/KTalkIntegration.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"
#include "ui_ChatArea.h"

namespace Mattermost {
namespace {

constexpr int LoadingIndicatorDelayMs = 150;
} // namespace

void ChatArea::setupComposerUi()
{
    ui->listWidget->installEventFilter(this);
    const auto bindTip = [](QWidget* button, Shortcuts::Command command) {
        auto refresh = [button, command] {
            const auto key = Shortcuts::sequence(command).toString(QKeySequence::NativeText);
            const auto label = Shortcuts::title(Shortcuts::commands[command].title);
            button->setToolTip(key.isEmpty() ? label : QStringLiteral("%1 (%2)").arg(label, key));
        };
        refresh();
        QObject::connect(Shortcuts::option(command), &MLOptionObject::changed, button, refresh);
    };
    bindTip(ui->formatLinkButton, Shortcuts::Link);
    bindTip(ui->formatBoldButton, Shortcuts::Bold);
    bindTip(ui->formatItalicButton, Shortcuts::Italic);
    bindTip(ui->formatStrikeButton, Shortcuts::Strike);
    bindTip(ui->formatInlineCodeButton, Shortcuts::InlineCode);
    bindTip(ui->formatCodeBlockButton, Shortcuts::CodeBlock);
    // A single panel switches between the floating overlay and the dock row
    // above the entire composer footer (including staged attachments).
    trackFormattingToolbar(ui->formattingToolbar);
    auto* formattingOverlay = new FormattingToolbarOverlay(
        *this, *ui->outgoingPostCreator, *ui->formattingToolbar,
        *ui->footerLayout);
    // The formatting panel is reparented when it floats above the footer.
    for (auto* panel : {ui->composerPanel, formattingOverlay->panel()}) {
        setButtonZone(panel, ButtonZone::Composer);
        panel->setAutoFillBackground(true);
        followApplicationAppearance(panel, [panel] {
            QPalette surface;
            const auto& colors = selectionColors();
            if (colors.composerBackground.isValid()) {
                // Quote cards and inline excerpts are siblings of the input.
                // Keep the editor's text selection brushes local to the input.
                surface.setColor(QPalette::Window, colors.composerBackground);
                surface.setColor(QPalette::Base, colors.composerBackground);
                surface.setColor(QPalette::WindowText, colors.composerText);
                surface.setColor(QPalette::Text, colors.composerText);
                surface.setColor(QPalette::PlaceholderText, colors.composerPlaceholder);
            }
            panel->setPalette(surface);
        });
    }
    connect(ui->outgoingPostCreator, &OutgoingPostCreator::composerHiddenByPermission,
            this, [this, formattingOverlay](bool hidden) {
        if (hidden) formattingOverlay->setExpanded(false);
        ui->composerPanel->setHidden(hidden);
    });
    connect(ui->outgoingPostCreator,
            &MessageTextEditWidget::formattingToolbarVisibilityChanged,
            formattingOverlay, &FormattingToolbarOverlay::setExpanded);

    // Keep the formatting actions in their existing FlowLayout; the eye is a
    // separately aligned last control so wrapping cannot push it off the edge.
    auto* previewToggle = new ThemeIconButton(formattingOverlay->panel());
    previewToggle->setObjectName(QStringLiteral("composerMarkdownPreviewToggle"));
    previewToggle->setProperty(
        ThemeIconResourceProperty, QStringLiteral(":/icons/eye"));
    previewToggle->setCheckable(true);
    previewToggle->setFlat(true);
    previewToggle->setFocusPolicy(Qt::NoFocus);
    sizeInterfaceAction(previewToggle, 19, {30, 30});
    previewToggle->setToolTip(tr("Show Markdown preview"));
    previewToggle->setAccessibleName(tr("Toggle Markdown preview"));

    auto* previewScroll = new QScrollArea(formattingOverlay->panel());
    previewScroll->setObjectName(QStringLiteral("composerMarkdownPreview"));
    previewScroll->setFrameShape(QFrame::NoFrame);
    previewScroll->setWidgetResizable(true);
    previewScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    previewScroll->setFocusPolicy(Qt::NoFocus);
    previewScroll->setBackgroundRole(QPalette::Window);
    previewScroll->setAutoFillBackground(true);
    previewScroll->viewport()->setBackgroundRole(QPalette::Window);
    previewScroll->viewport()->setAutoFillBackground(true);
    previewScroll->verticalScrollBar()->setFocusPolicy(Qt::NoFocus);
    auto* previewContent = new MessageContentWidget;
    previewContent->setObjectName(QStringLiteral("composerMarkdownPreviewContent"));
    // Insets belong to the scrolled CONTENT, not to the outer panel or
    // QScrollArea: the preview background remains flush with the toolbar,
    // while text, code blocks and inline images have breathing room.
    previewContent->layout()->setContentsMargins(10, 8, 10, 8);
    previewContent->setEmojiRegistry(&emojiRegistry());
    previewScroll->setWidget(previewContent);
    formattingOverlay->installPreview(*previewScroll, *previewToggle);

    auto* pinToggle = new ThemeIconButton(formattingOverlay->panel());
    pinToggle->setObjectName(QStringLiteral("composerFormattingToolbarPin"));
    pinToggle->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/pin"));
    pinToggle->setCheckable(true);
    pinToggle->setFlat(true);
    pinToggle->setFocusPolicy(Qt::NoFocus);
    sizeInterfaceAction(pinToggle, 19, {30, 30});
    pinToggle->setToolTip(tr("Pin toolbar"));
    pinToggle->setAccessibleName(tr("Pin toolbar"));
    formattingOverlay->installPin(*pinToggle, *ui->composerPanelLayout);

    auto* visibleOption = MLOptions::instance()->optionObject<bool>(
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE, COMPOSER_FORMATTING_TOOLBAR_VISIBLE_DEFAULT);
    auto* pinnedOption = MLOptions::instance()->optionObject<bool>(
        COMPOSER_FORMATTING_TOOLBAR_PINNED, COMPOSER_FORMATTING_TOOLBAR_PINNED_DEFAULT);
    connect(visibleOption, &MLOptionObject::changed, formattingOverlay,
            [formattingOverlay](const QVariant& value) {
        formattingOverlay->setPreferredVisible(value.toBool());
    });
    connect(pinnedOption, &MLOptionObject::changed, formattingOverlay,
            [formattingOverlay, pinToggle](const QVariant& value) {
        pinToggle->setChecked(value.toBool());
        formattingOverlay->setPinned(value.toBool());
    });
    connect(pinToggle, &QPushButton::toggled, formattingOverlay,
            [pinnedOption](bool checked) { pinnedOption->setValue(checked); });
    formattingOverlay->setPreferredVisible(visibleOption->value().toBool());
    pinToggle->setChecked(pinnedOption->value().toBool());
    formattingOverlay->setPinned(pinnedOption->value().toBool());

    // Only render while the preview is open. The debounce prevents rebuilding
    // nested quote/code widgets and decoding images on every keystroke.
    auto* previewTimer = new QTimer(formattingOverlay);
    previewTimer->setSingleShot(true);
    previewTimer->setInterval(120);
    auto* previewEditor = ui->outgoingPostCreator;
    connect(previewTimer, &QTimer::timeout, this,
            [previewEditor, previewContent, formattingOverlay] {
        const auto prepared = ComposerPreviewMarkdown::prepare(
            previewEditor->toPlainText(), previewEditor->previewAttachments());
        if (prepared.markdown.trimmed().isEmpty()) {
            formattingOverlay->setPreviewVisible(false);
            previewContent->clear();
            return;
        }
        QSet<QString> imageIds;
        for (auto it = prepared.imagePaths.cbegin();
             it != prepared.imagePaths.cend(); ++it) {
            imageIds.insert(it.key());
        }
        previewContent->clear();
        previewContent->setInlineAttachmentContext(
            imageIds,
            [paths = prepared.imagePaths](
                const QString& fileId, bool,
                MessageContentWidget::InlineImageDataCallback callback) {
                QFile file(paths.value(fileId));
                callback(file.open(QIODevice::ReadOnly)
                    ? file.readAll() : QByteArray{});
            });
        previewContent->setMessage(prepared.markdown);
        formattingOverlay->setPreviewVisible(true);
        // Browsing/scrolling the preview must not steal editor focus and
        // immediately dismiss the entire mouse-only formatting overlay.
        for (QTextEdit* edit : previewContent->findChildren<QTextEdit*>()) {
            edit->setFocusPolicy(Qt::NoFocus);
        }
        for (QPlainTextEdit* edit :
             previewContent->findChildren<QPlainTextEdit*>()) {
            edit->setFocusPolicy(Qt::NoFocus);
        }
    });
    const auto schedulePreview = [previewTimer, previewToggle] {
        if (previewToggle->isChecked()) {
            previewTimer->start();
        }
    };
    connect(previewEditor, &QTextEdit::textChanged,
            previewTimer, schedulePreview);
    connect(previewEditor, &OutgoingPostCreator::previewAttachmentsChanged,
            previewTimer, schedulePreview);
    connect(previewToggle, &QPushButton::toggled, this,
            [formattingOverlay, previewTimer, previewToggle](bool visible) {
        previewToggle->setToolTip(
            visible ? tr("Hide Markdown preview") : tr("Show Markdown preview"));
        if (visible) {
            previewTimer->start(0);
        } else {
            previewTimer->stop();
            formattingOverlay->setPreviewVisible(false);
        }
    });

    auto configureActionButton = [](QPushButton& button) {
        sizeInterfaceAction(&button, 24, {ComposerMetrics::ActionSize, ComposerMetrics::ActionSize});
        button.setCursor(Qt::PointingHandCursor);
    };

    ui->addEmojiButton->setText(QString());
    configureActionButton(*ui->addEmojiButton);

    ui->attachButton->setText(QString());
    ui->attachButton->setToolTip(tr("Add"));
    ui->attachButton->setAccessibleName(tr("Add"));
    configureActionButton(*ui->attachButton);
    ui->attachButton->setProperty(ThemeIconToolbarProperty, true);

    // Keep the composer surface compact: the paperclip is the single entry
    // point for things added to a message. QPushButton::setMenu() opens the
    // menu from the button's pressed path using QMenu::popup(), so this does not
    // introduce a nested event loop.
    auto* attachMenu = new QMenu(ui->attachButton);
    attachMenu->setObjectName(QStringLiteral("composerAttachMenu"));
    QAction* fileAction = attachMenu->addAction(tr("File…"));
    fileAction->setObjectName(QStringLiteral("composerAttachFileAction"));
    IconUtils::setMenuActionIcon(*fileAction,
                                 QStringLiteral(":/icons/menu-file"));
    QAction* pollAction = attachMenu->addAction(tr("Poll…"));
    pollAction->setObjectName(QStringLiteral("composerAttachPollAction"));
    IconUtils::setMenuActionIcon(*pollAction,
                                 QStringLiteral(":/icons/menu-poll"));
    connect(fileAction, &QAction::triggered,
            ui->outgoingPostCreator, &OutgoingPostCreator::onAttachButtonClick);
    connect(pollAction, &QAction::triggered,
            ui->outgoingPostCreator, &OutgoingPostCreator::createPoll);

    // KTalk is server-provided, so keep the action hidden until discovery says
    // this login exposes a compatible plugin. The same composer setup is used
    // for channels and thread windows; a thread passes its root id so the
    // meeting post appears in the context from which it was started.
    composerKTalkAction_ = attachMenu->addAction(tr("KTalk Meeting…"));
    composerKTalkAction_->setObjectName(QStringLiteral("composerKTalkAction"));
    composerKTalkAction_->setVisible(false);
    connect(composerKTalkAction_, &QAction::triggered, this, [this] {
        if (auto* transport = session())
            KTalkIntegration::instance(*transport).startMeeting(
                this, channel.id, isThread ? root_id : QString());
    });

    ui->attachButton->setMenu(attachMenu);

    configureActionButton(*ui->sendButton);
    followInterfaceFont(ui->sendButton, [this](QFont font) {
        if (font.pointSizeF() > 0)
            font.setPointSizeF(font.pointSizeF() + 2);
        else if (font.pixelSize() > 0)
            font.setPixelSize(font.pixelSize() + 3);
        ui->sendButton->setFont(font);
    });

    // No textual status belongs to the left of the input: it changes the
    // editor's horizontal geometry. Transient send and history-loading state
    // share the fixed attach-action slot, and persistent edit/reply state lives
    // above the editor as a compact context preview.
    ui->composerStatusLabel->hide();

    // The action buttons are owner-drawn by ThemeIconButton. Do not attach a
    // stylesheet merely to suppress Breeze's hover frame: QStyleSheetStyle was
    // also the source of stale inherited palette roles during theme changes.

    // Incoming post text and the composer share CHAT_FONT. Do not rely on
    // the designer's fixed editor font or on the application-wide default.
    auto* chatFontOption = MLOptions::instance()->optionObject<QString>(
        CHAT_FONT, QApplication::font().toString());
    const auto applyEditorFont = [this](const QString& serialized) {
        QFont selected;
        if (serialized.isEmpty() || !selected.fromString(serialized))
            selected = QApplication::font();
        ui->outgoingPostCreator->setFont(selected);
        ui->outgoingPostCreator->document()->setDefaultFont(selected);
        const int padding = ComposerMetrics::padding(selected);
        ui->composerLayout->setContentsMargins(3, padding, 0, padding);
        ui->composerInputLayout->setSpacing(padding);
        ui->outgoingPostCreator->updateGeometry();
    };
    applyEditorFont(chatFontOption->value().toString());
    connect(chatFontOption, &MLOptionObject::changed, this,
            [applyEditorFont](const QVariant& value) {
        applyEditorFont(value.toString());
    });

    // The editor is the only vertically growing child. The other controls are
    // bottom-aligned in ChatArea.ui, so new lines grow upward from the action row.
    auto* editor = ui->outgoingPostCreator;
    auto* autocomplete = new ComposerAutocomplete(account_, channel, teamContextId(), isThread ? root_id : QString(),
        [editor] { editor->refreshCompletions(); }, editor);
    connect(this, &ChatArea::teamContextChanged, autocomplete, &ComposerAutocomplete::setTeamContext);
    QVector<InteractiveTextEdit::CompletionRule> rules;
    for (const auto& trigger : {QStringLiteral("@"), QStringLiteral("~"), QStringLiteral(":")}) {
        InteractiveTextEdit::CompletionRule rule;
        rule.prefix = trigger;
        if (trigger == QLatin1String(":"))
            rule.appendSpace = false;
        rule.queryChanged = [autocomplete, trigger](const QString& query) {
            autocomplete->setQuery(trigger, query);
        };
        rule.provider = [autocomplete, trigger] {
            QVector<InteractiveTextEdit::CompletionCandidate> result;
            for (const auto& candidate : autocomplete->candidates(trigger)) {
                result.append({candidate.displayText, candidate.insertText,
                               candidate.detailText, candidate.filterKeys});
            }
            return result;
        };
        rules.append(std::move(rule));
    }
    editor->setCompletionRules(std::move(rules));

    // Install the context controller eagerly so it also observes edit mode,
    // which can be entered without first using quoted replies.
    QuotedReplyController::instance(*this);

    loadingDelayTimer = new QTimer(this);
    loadingDelayTimer->setSingleShot(true);
    loadingDelayTimer->setInterval(LoadingIndicatorDelayMs);
    connect(loadingDelayTimer, &QTimer::timeout, this, [this] {
        if (ui && ui->listWidget->hasPendingRequests() && ui->attachButton) {
            ui->attachButton->setProperty(ComposerMessageLoadingProperty, true);
        }
    });

    connect(ui->listWidget, &LongListWidget::pendingRequestsChanged,
            this, &ChatArea::updateMessageLoading);
    updateMessageLoading();
}

void ChatArea::focusComposer()
{
    if (ui && ui->outgoingPostCreator) {
        ui->outgoingPostCreator->setFocus(Qt::OtherFocusReason);
    }
}

void ChatArea::updateMessageLoading()
{
    if (!ui || !ui->attachButton || !loadingDelayTimer)
        return;
    if (ui->listWidget->hasPendingRequests()) {
        if (!loadingDelayTimer->isActive()
            && !ui->attachButton->property(ComposerMessageLoadingProperty).toBool())
            loadingDelayTimer->start();
        return;
    }
    loadingDelayTimer->stop();
    ui->attachButton->setProperty(ComposerMessageLoadingProperty, false);
}

void ChatArea::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!event) {
        return;
    }

    if (event->type() == QEvent::FontChange && ui)
        updateHeaderTitleFont();
    if (event->type() == QEvent::StyleChange && ui)
        updateHeaderActionHeight();

    // Detached threads are independent top-level windows. The main-window
    // activation handler intentionally does not inspect them.
    if (event->type() == QEvent::ActivationChange
        && isWindow() && isActiveWindow()) {
        onMainWindowActivate();
    }

    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::ApplicationPaletteChange
        || event->type() == QEvent::StyleChange) {
        if (ui) {
            refreshThreadColors();
            ui->addEmojiButton->update();
            ui->attachButton->update();
            ui->sendButton->update();
            refreshHeaderAppearance();
        }
    }
}

void ChatArea::bindComposerSession(QObject& context)
{
    auto* transport = session();
    if (!transport) return;
    auto& ktalk = KTalkIntegration::instance(*transport);
    if (composerKTalkAction_) {
        composerKTalkAction_->setIcon(ktalk.icon());
        composerKTalkAction_->setVisible(ktalk.isAvailable());
        connect(&ktalk, &KTalkIntegration::availabilityChanged, &context, [this](bool available) {
            composerKTalkAction_->setVisible(available);
        });
        connect(&ktalk, &KTalkIntegration::iconChanged, &context, [this, &ktalk] {
            composerKTalkAction_->setIcon(ktalk.icon());
        });
    }


}

} // namespace Mattermost
