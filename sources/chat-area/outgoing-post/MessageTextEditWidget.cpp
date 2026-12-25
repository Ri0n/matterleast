/**
 * @file MessageTextEditWidget.cpp
 * @brief Plain-Markdown message composer with formatting helpers.
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ui/ShortcutBindings.h"
#include "MessageTextEditWidget.h"
#include "ComposerMarkdown.h"
#include "chat-area/ComposerMetrics.h"
#include "backend/emoji/ClassicSmiley.h"
#include "backend/emoji/EmojiInfo.h"
#include <QTextFragment>

#include <algorithm>
#include <array>
#include <cmath>

#include <QAbstractTextDocumentLayout>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFocusEvent>
#include <QEvent>
#include <QFormLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QStringList>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "Settings.h"
#include "options/MLOptions.h"
#include "spellcheck/SpellChecker.h"

namespace Mattermost {
namespace {

constexpr int ClassicSmileyNameProperty = QTextFormat::UserProperty + 271;
using ComposerMarkdown::MarkdownLinkMatch;
using ComposerMarkdown::markdownLinkAt;
using ComposerMarkdown::escapedMarkdownLinkLabel;

enum class ComposerShortcut {
    None, ShowToolbar, HideToolbar, Bold, Italic, Strike,
    InlineCode, CodeBlock, Link
};

ComposerShortcut composerShortcut(const QKeyEvent& event, bool completionVisible, bool selected)
{
    if (!(event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        && (event.key() < Qt::Key_F1 || event.key() > Qt::Key_F35))
        return ComposerShortcut::None;
    // Cache parsed bindings once for all editors, including hidden tabs.
    struct Bindings {
        std::array<QKeySequence, Shortcuts::Count> keys;
        Bindings()
        {
            for (auto command : {Shortcuts::ShowToolbar, Shortcuts::HideToolbar, Shortcuts::Switch,
                                 Shortcuts::Bold, Shortcuts::Italic, Shortcuts::InlineCode,
                                 Shortcuts::CodeBlock, Shortcuts::Strike, Shortcuts::Link}) {
                auto* option = Shortcuts::option(command);
                keys[command] = Shortcuts::sequence(command);
                QObject::connect(option, &MLOptionObject::changed, option, [this, command] {
                    keys[command] = Shortcuts::sequence(command);
                });
            }
        }
    };
    static Bindings bindings;
    const QKeySequence key(int(event.modifiers()) | event.key());
    const auto matches = [&](Shortcuts::Command command) { return key == bindings.keys[command]; };
    if (matches(Shortcuts::ShowToolbar)) return ComposerShortcut::ShowToolbar;
    if (matches(Shortcuts::HideToolbar)) return ComposerShortcut::HideToolbar;
    if (completionVisible) return ComposerShortcut::None;
    if (matches(Shortcuts::Bold)) return ComposerShortcut::Bold;
    if (matches(Shortcuts::Italic)) return ComposerShortcut::Italic;
    if (matches(Shortcuts::InlineCode)) return ComposerShortcut::InlineCode;
    if (matches(Shortcuts::CodeBlock)) return ComposerShortcut::CodeBlock;
    if (matches(Shortcuts::Strike)) return ComposerShortcut::Strike;
    if (matches(Shortcuts::Link) || (selected && matches(Shortcuts::Switch)))
        return ComposerShortcut::Link;
    return ComposerShortcut::None;
}

QString normalizedHttpUrl(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()
        || QRegularExpression(QStringLiteral("\\s")).match(trimmed).hasMatch()) {
        return {};
    }

    const QUrl url(trimmed, QUrl::StrictMode);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid()
        || (scheme != QStringLiteral("http")
            && scheme != QStringLiteral("https"))) {
        return {};
    }
    return url.toString(QUrl::FullyEncoded);
}

QString httpUrlFromMimeData(const QMimeData* source)
{
    if (!source) {
        return {};
    }

    if (source->hasUrls()) {
        const QList<QUrl> urls = source->urls();
        if (urls.size() == 1 && !urls.first().isLocalFile()) {
            const QString url = normalizedHttpUrl(urls.first().toString());
            if (!url.isEmpty()) {
                return url;
            }
        }
    }
    if (source->hasText()) {
        return normalizedHttpUrl(source->text());
    }
    return {};
}

QString markdownQuotePrefixAt(const QString& text, int position)
{
    const int textSize = static_cast<int>(text.size());
    const int clampedPosition = std::min(std::max(position, 0), textSize);

    int lineStart = 0;
    if (clampedPosition > 0) {
        const int previousNewline = text.lastIndexOf(
            QLatin1Char('\n'), clampedPosition - 1);
        if (previousNewline >= 0) {
            lineStart = previousNewline + 1;
        }
    }

    int lineEnd = text.indexOf(QLatin1Char('\n'), clampedPosition);
    if (lineEnd < 0) {
        lineEnd = textSize;
    }

    const QString line = text.mid(lineStart, lineEnd - lineStart);
    static const QRegularExpression quotePrefix(
        QStringLiteral("^([ \\t]*(?:>[ \\t]*)+)"));
    const QRegularExpressionMatch match = quotePrefix.match(line);
    return match.hasMatch() ? match.captured(1) : QString();
}

QString quoteMultilinePaste(QString text, const QString& quotePrefix)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    if (quotePrefix.isEmpty() || !text.contains(QLatin1Char('\n'))) {
        return {};
    }

    text.replace(QStringLiteral("\n"),
                 QStringLiteral("\n") + quotePrefix);
    return text;
}

} // namespace

MessageTextEditWidget::MessageTextEditWidget(QWidget* parent)
    : InteractiveTextEdit(parent)
{
    setSubmitOnEnter(true);
    setAcceptRichText(false);
    setContextMenuPolicy(Qt::DefaultContextMenu);

    auto* sendWithCtrlEnter = MLOptions::instance()->optionObject<bool>(
        COMPOSER_SEND_WITH_CTRL_ENTER,
        COMPOSER_SEND_WITH_CTRL_ENTER_DEFAULT);
    setSubmitOnCtrlEnter(sendWithCtrlEnter->value().toBool());
    connect(sendWithCtrlEnter, &MLOptionObject::changed, this,
            [this](const QVariant& value) {
        setSubmitOnCtrlEnter(value.toBool());
    });

    auto* toolbarVisible = MLOptions::instance()->optionObject<bool>(
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE,
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE_DEFAULT);
    connect(toolbarVisible, &MLOptionObject::changed, this,
            [this](const QVariant& value) {
        if (hasFocus()) {
            setFormattingToolbarVisible(value.toBool());
        }
    });

    setSubmitHandler([this] { emit enterPressed(); });

    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setBackgroundRole(QPalette::Window);
    setAutoFillBackground(true);
    viewport()->setBackgroundRole(QPalette::Window);
    viewport()->setAutoFillBackground(true);
    document()->setDocumentMargin(ComposerMetrics::DocumentMargin);
    auto* spellHighlighter = new SpellHighlighter(document());
    auto* spellEnabled = MLOptions::instance()->optionObject<bool>(
        SPELLCHECK_ENABLED, SPELLCHECK_ENABLED_DEFAULT);
    connect(spellEnabled, &MLOptionObject::changed, this,
            [spellHighlighter](const QVariant&) { spellHighlighter->rehighlight(); });

    connect(MLOptions::instance()->optionObject<int>(COMPOSER_MINIMUM_HEIGHT, COMPOSER_MINIMUM_HEIGHT_DEFAULT),
            &MLOptionObject::changed, this, [this] { updateHeightToContents(); });
    connect(this, &QTextEdit::textChanged, this, [this] {
        updateHeightToContents();
        QTimer::singleShot(0, this, &MessageTextEditWidget::updateHeightToContents);
    });
    connect(document(), &QTextDocument::blockCountChanged, this,
            [this](int) { updateHeightToContents(); });
    connect(document()->documentLayout(),
            &QAbstractTextDocumentLayout::documentSizeChanged,
            this, [this](const QSizeF&) { updateHeightToContents(); });

    QTimer::singleShot(0, this, [this] {
        updateHeightToContents();
    });
}

MessageTextEditWidget::~MessageTextEditWidget() = default;

bool MessageTextEditWidget::formattingToolbarPreferredVisible() const
{
    return MLOptions::instance()->optionObject<bool>(
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE,
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE_DEFAULT)->value().toBool();
}

void MessageTextEditWidget::setFormattingToolbarVisible(bool visible)
{
    if (formattingToolbarVisible_ == visible) {
        return;
    }
    formattingToolbarVisible_ = visible;
    // ChatArea owns the floating toolbar geometry and its animation.
    // No child of the composer layout changes height on a focus transition.
    emit formattingToolbarVisibilityChanged(visible);
}

void MessageTextEditWidget::setFormattingToolbarPreferredVisible(bool visible)
{
    MLOptions::instance()->optionObject<bool>(
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE,
        COMPOSER_FORMATTING_TOOLBAR_VISIBLE_DEFAULT)->setValue(visible);
    setFormattingToolbarVisible(hasFocus() && visible);
}

void MessageTextEditWidget::wrapMarkdownSelection(const QString& before,
                                                   const QString& after,
                                                   bool trimWhitespace)
{
    QTextCursor cursor = textCursor();
    const auto edit = ComposerMarkdown::wrap(toPlainText(), cursor.selectionStart(),
        cursor.selectionEnd(), before, after, trimWhitespace);
    if (!edit.valid())
        return;
    // Insert delimiters without replacing the selected document fragments:
    // automatic emoji keep their canonical shortcode metadata.
    cursor.beginEditBlock();
    cursor.setPosition(edit.end);
    cursor.insertText(after, QTextCharFormat());
    cursor.setPosition(edit.start);
    cursor.insertText(before, QTextCharFormat());
    cursor.endEditBlock();
    cursor.setPosition(edit.selectionStart);
    cursor.setPosition(edit.selectionEnd, QTextCursor::KeepAnchor);
    setTextCursor(cursor);
}

void MessageTextEditWidget::prefixMarkdownLines(const QString& prefix,
                                                bool numbered)
{
    QTextCursor cursor = textCursor();
    const auto edit = ComposerMarkdown::prefixLines(toPlainText(), cursor.selectionStart(),
        cursor.selectionEnd(), prefix, numbered);
    if (!edit.valid())
        return;
    // Prefix lines in reverse document order, retaining inline metadata.
    QVector<int> lines;
    auto block = document()->findBlock(edit.start);
    while (block.isValid() && block.position() <= edit.end) {
        lines.append(block.position());
        block = block.next();
    }
    cursor.beginEditBlock();
    for (int i = int(lines.size()) - 1; i >= 0; --i) {
        cursor.setPosition(lines.at(i));
        cursor.insertText(numbered ? QString::number(i + 1) + QStringLiteral(". ") : prefix,
                          QTextCharFormat());
    }
    cursor.endEditBlock();
    cursor.setPosition(edit.selectionEnd);
    setTextCursor(cursor);
}

void MessageTextEditWidget::toggleBold()
{
    wrapMarkdownSelection(QStringLiteral("**"), QStringLiteral("**"), true);
}

void MessageTextEditWidget::toggleItalic()
{
    wrapMarkdownSelection(ComposerMarkdown::italicMarker(), ComposerMarkdown::italicMarker(), true);
}

void MessageTextEditWidget::toggleStrikeOut()
{
    wrapMarkdownSelection(QStringLiteral("~~"), QStringLiteral("~~"), true);
}

void MessageTextEditWidget::toggleInlineCode()
{
    wrapMarkdownSelection(QStringLiteral("`"), QStringLiteral("`"));
}

void MessageTextEditWidget::toggleCodeBlock()
{
    wrapMarkdownSelection(QStringLiteral("```\n"), QStringLiteral("\n```"));
}

void MessageTextEditWidget::toggleQuote()
{
    prefixMarkdownLines(QStringLiteral("> "));
}

void MessageTextEditWidget::toggleBulletList()
{
    prefixMarkdownLines(QStringLiteral("- "));
}

void MessageTextEditWidget::toggleNumberedList()
{
    prefixMarkdownLines(QString(), true);
}

bool MessageTextEditWidget::promptLink(QString& label, QString& url,
                                       bool editing)
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("composerLinkDialog"));
    dialog.setWindowTitle(editing ? tr("Edit link") : tr("Insert link"));
    dialog.setMinimumWidth(560);
    dialog.setSizeGripEnabled(true);

    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto* textEdit = new QLineEdit(&dialog);
    textEdit->setObjectName(QStringLiteral("composerLinkText"));
    textEdit->setText(label);
    auto* urlEdit = new QLineEdit(&dialog);
    urlEdit->setObjectName(QStringLiteral("composerLinkUrl"));
    urlEdit->setText(url);
    urlEdit->setPlaceholderText(tr("https://example.com/..."));
    form->addRow(tr("Text:"), textEdit);
    form->addRow(tr("URL:"), urlEdit);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted,
            &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected,
            &dialog, &QDialog::reject);

    // Keep the existing behavior: a URL is required, while blank link text
    // falls back to the URL itself. Do not alter the document on Cancel.
    auto* acceptButton = buttons->button(QDialogButtonBox::Ok);
    connect(urlEdit, &QLineEdit::textChanged, acceptButton,
            [acceptButton](const QString& value) {
        acceptButton->setEnabled(!value.trimmed().isEmpty());
    });
    acceptButton->setEnabled(!url.trimmed().isEmpty());
    dialog.resize(620, dialog.sizeHint().height());

    if (editing || !label.isEmpty()) {
        urlEdit->setFocus();
        urlEdit->selectAll();
    } else {
        textEdit->setFocus();
    }
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }

    url = urlEdit->text().trimmed();
    label = textEdit->text();
    if (label.isEmpty()) {
        label = url;
    }
    return true;
}

bool MessageTextEditWidget::editLinkAtCursor()
{
    const QTextCursor current = textCursor();
    const MarkdownLinkMatch link = markdownLinkAt(
        toPlainText(), current.selectionStart(), current.selectionEnd());
    if (!link.isValid()) {
        return false;
    }

    QString label = link.label;
    QString url = link.url;
    if (!promptLink(label, url, true)) {
        return true;
    }

    QTextCursor replacement(document());
    replacement.setPosition(link.start);
    replacement.setPosition(link.end, QTextCursor::KeepAnchor);
    replacement.insertText(QStringLiteral("[%1](%2)")
                               .arg(escapedMarkdownLinkLabel(label), url));
    setTextCursor(replacement);
    return true;
}

bool MessageTextEditWidget::removeLinkAtCursor()
{
    const QTextCursor current = textCursor();
    const MarkdownLinkMatch link = markdownLinkAt(
        toPlainText(), current.selectionStart(), current.selectionEnd());
    if (!link.isValid()) {
        return false;
    }

    QTextCursor replacement(document());
    replacement.setPosition(link.start);
    replacement.setPosition(link.end, QTextCursor::KeepAnchor);
    replacement.insertText(link.label);
    setTextCursor(replacement);
    return true;
}

bool MessageTextEditWidget::selectionContainsLink() const
{
    const QTextCursor current = textCursor();
    return current.hasSelection()
        && markdownLinkAt(
            toPlainText(), current.selectionStart(), current.selectionEnd())
               .isValid();
}

void MessageTextEditWidget::insertLink()
{
    if (editLinkAtCursor()) {
        return;
    }

    QTextCursor cursor = textCursor();
    QString label = cursor.selectedText();
    label.replace(QChar::ParagraphSeparator, QLatin1Char(' '));
    QString url;
    if (!promptLink(label, url, false)) {
        return;
    }

    cursor.insertText(QStringLiteral("[%1](%2)")
                          .arg(escapedMarkdownLinkLabel(label), url));
    setTextCursor(cursor);
}

void MessageTextEditWidget::insertFromMimeData(const QMimeData* source)
{
    QTextCursor cursor = textCursor();
    const QString url = httpUrlFromMimeData(source);
    if (!url.isEmpty() && cursor.hasSelection() && !selectionContainsLink()) {
        QString label = cursor.selectedText();
        label.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        if (!label.contains(QLatin1Char('\n'))) {
            cursor.insertText(QStringLiteral("[%1](%2)")
                                  .arg(escapedMarkdownLinkLabel(label), url));
            setTextCursor(cursor);
            return;
        }
    }

    if (source && source->hasText()) {
        QString selected = cursor.selectedText();
        selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        const bool replacesMultipleLines = selected.contains(QLatin1Char('\n'));
        const QString quotePrefix = replacesMultipleLines
            ? QString()
            : markdownQuotePrefixAt(toPlainText(), cursor.selectionStart());
        const QString quotedText = quoteMultilinePaste(source->text(), quotePrefix);
        if (!quotedText.isEmpty()) {
            cursor.insertText(quotedText);
            setTextCursor(cursor);
            return;
        }
    }

    if (source) {
        InteractiveTextEdit::insertFromMimeData(source);
    }
}

void MessageTextEditWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (!event) {
        return;
    }

    QMenu* menu = createStandardContextMenu();
    if (!menu) {
        return;
    }

    auto* spellEnabled = MLOptions::instance()->optionObject<bool>(
        SPELLCHECK_ENABLED, SPELLCHECK_ENABLED_DEFAULT);
    SpellChecker& checker = SpellChecker::instance();
    const QTextCursor pointed = cursorForPosition(event->pos());
    const QTextBlock block = pointed.block();
    const SpellingWord word = (block.isValid() && block.userState() != 1)
        ? spellingWordAt(block.text(), pointed.position() - block.position())
        : SpellingWord{};
    if (spellEnabled->value().toBool() && checker.available()
        && !word.text.isEmpty() && !checker.correct(word.text)) {
        const int begin = block.position() + word.start;
        const QString original = word.text;
        const QStringList suggestions = checker.suggestions(original);
        for (const QString& suggestion : suggestions) {
            QAction* action = menu->addAction(suggestion);
            connect(action, &QAction::triggered, this, [this, begin, original, suggestion] {
                QTextCursor cursor(document());
                cursor.setPosition(begin);
                cursor.setPosition(begin + original.size(), QTextCursor::KeepAnchor);
                if (cursor.selectedText() == original) {
                    cursor.insertText(suggestion);
                    setTextCursor(cursor);
                }
            });
        }
        if (suggestions.isEmpty())
            menu->addAction(tr("No spelling suggestions"))->setEnabled(false);
        menu->addSeparator();
        menu->addAction(tr("Ignore word"), this, [original] {
            SpellChecker::instance().ignore(original);
        });
        menu->addAction(tr("Add to MatterLeast dictionary"), this, [original] {
            SpellChecker::instance().addToDictionary(original);
        });
        menu->addSeparator();
    }
    QAction* spellAction = menu->addAction(tr("Check spelling"));
    spellAction->setCheckable(true);
    spellAction->setChecked(spellEnabled->value().toBool());
    spellAction->setEnabled(checker.available());
    connect(spellAction, &QAction::toggled, this,
            [spellEnabled](bool enabled) { spellEnabled->setValue(enabled); });
    const QStringList languages = checker.languages();
    if (!languages.isEmpty()) {
        QMenu* languageMenu = menu->addMenu(tr("Spelling languages"));
        for (const QString& language : languages) {
            QAction* action = languageMenu->addAction(language);
            action->setCheckable(true);
            const QStringList selected = checker.selectedLanguages();
            const bool checked = selected.contains(language, Qt::CaseInsensitive);
            action->setChecked(checked);
            action->setEnabled(!checked || selected.size() > 1);
            connect(action, &QAction::toggled, this, [language](bool checked) {
                SpellChecker& spell = SpellChecker::instance();
                QStringList selected = spell.selectedLanguages();
                if (checked && !selected.contains(language, Qt::CaseInsensitive))
                    selected.append(language);
                if (!checked)
                    selected.removeAll(language);
                spell.setSelectedLanguages(selected);
            });
        }
    }
    menu->addSeparator();

    const QTextCursor current = textCursor();
    const MarkdownLinkMatch link = markdownLinkAt(
        toPlainText(), current.selectionStart(), current.selectionEnd());
    if (link.isValid()) {
        menu->addSeparator();
        QAction* editLinkAction = menu->addAction(tr("Edit link…"));
        connect(editLinkAction, &QAction::triggered,
                this, [this] { editLinkAtCursor(); });
        QAction* removeLinkAction = menu->addAction(tr("Remove link"));
        connect(removeLinkAction, &QAction::triggered,
                this, [this] { removeLinkAtCursor(); });
    }

    const bool toolbarPreferred = formattingToolbarPreferredVisible();
    menu->addSeparator();
    QAction* toolbarAction = menu->addAction(
        toolbarPreferred
            ? tr("Hide formatting toolbar")
            : tr("Show formatting toolbar"));
    connect(toolbarAction, &QAction::triggered,
            this, [this, toolbarPreferred] {
        setFormattingToolbarPreferredVisible(!toolbarPreferred);
    });

    menu->exec(event->globalPos());
    delete menu;
}

void MessageTextEditWidget::focusInEvent(QFocusEvent* event)
{
    InteractiveTextEdit::focusInEvent(event);
    setFormattingToolbarVisible(formattingToolbarPreferredVisible());
}

void MessageTextEditWidget::focusOutEvent(QFocusEvent* event)
{
    setFormattingToolbarVisible(false);
    InteractiveTextEdit::focusOutEvent(event);
}

bool MessageTextEditWidget::event(QEvent* event)
{
    if (event && event->type() == QEvent::ShortcutOverride) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (composerShortcut(*key, completionPopupVisible(), textCursor().hasSelection()) != ComposerShortcut::None) {
            // Reserve only composer-owned chords while this editor has focus.
            // The actual edit is performed exactly once in keyPressEvent.
            event->accept();
            return true;
        }
    }
    return InteractiveTextEdit::event(event);
}

QString MessageTextEditWidget::serializedRange(int start, int end) const
{
    // Preserve paragraph boundaries and only rewrite glyphs explicitly
    // tagged by our conversion. Native Unicode stays as originally typed.
    QString result;
    const QString visible = toPlainText();
    int copied = start;
    for (auto block = document()->findBlock(start); block.isValid() && block.position() < end;
         block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid())
                continue;
            const QString name = fragment.charFormat().stringProperty(ClassicSmileyNameProperty);
            if (name.isEmpty() || fragment.position() < start
                || fragment.position() + fragment.length() > end)
                continue;
            const auto emoji = EmojiInfo::resolveBuiltInByName(name);
            if (!emoji || emoji->unicodeString.isEmpty())
                continue;
            // Adjacent conversions with the same format may be coalesced by
            // QTextDocument. Serialize each exact grapheme, not the fragment.
            const auto glyph = emoji->unicodeString;
            const auto fragmentText = fragment.text();
            for (int offset = 0; offset + glyph.size() <= fragmentText.size();) {
                const int position = fragment.position() + offset;
                if (fragmentText.mid(offset, glyph.size()) == glyph
                    && !ClassicSmiley::protectedContext(visible, position)) {
                    result += visible.mid(copied, position - copied);
                    result += QStringLiteral(":%1:").arg(name);
                    copied = position + int(glyph.size());
                    offset += int(glyph.size());
                } else {
                    ++offset;
                }
            }
        }
    }
    result += visible.mid(copied, end - copied);
    return result;
}

QString MessageTextEditWidget::messageText() const
{
    return serializedRange(0, int(toPlainText().size()));
}

void MessageTextEditWidget::setMessageText(const QString& markdown)
{
    lastClassicEnd_ = -1;
    const bool undoEnabled = document()->isUndoRedoEnabled();
    document()->setUndoRedoEnabled(false);
    setPlainText(markdown);
    if (MLOptions::instance()->value<bool>(
            EMOJI_CONVERT_CLASSIC, EMOJI_CONVERT_CLASSIC_DEFAULT)) {
        const auto matches = ClassicSmiley::shortcodes(markdown);
        QTextCursor cursor(document());
        for (auto it = matches.crbegin(); it != matches.crend(); ++it) {
            const auto emoji = EmojiInfo::resolveBuiltInByName(it->name);
            if (!emoji || emoji->unicodeString.isEmpty()
                || emoji->unicodeString.contains(QLatin1String("<img")))
                continue;
            QTextCharFormat format;
            format.setProperty(ClassicSmileyNameProperty, it->name);
            cursor.setPosition(it->start);
            cursor.setPosition(it->start + it->length, QTextCursor::KeepAnchor);
            cursor.insertText(emoji->unicodeString, format);
        }
        cursor.movePosition(QTextCursor::Start);
        setTextCursor(cursor);
        setCurrentCharFormat(QTextCharFormat());
    }
    document()->setUndoRedoEnabled(undoEnabled);
}

QMimeData* MessageTextEditWidget::createMimeDataFromSelection() const
{
    auto* mime = new QMimeData;
    const auto cursor = textCursor();
    mime->setText(serializedRange(cursor.selectionStart(), cursor.selectionEnd()));
    return mime;
}

void MessageTextEditWidget::convertClassicSmiley(int previousPosition, QChar typed)
{
    auto cursor = textCursor();
    if (cursor.hasSelection() || cursor.position() != previousPosition + 1)
        return;
    const auto visible = toPlainText();
    const auto match = ClassicSmiley::typed(visible, cursor.position(), typed);
    if (!match.valid())
        return;
    const auto emoji = EmojiInfo::resolveBuiltInByName(match.name);
    if (!emoji || emoji->unicodeString.isEmpty()
        || emoji->unicodeString.contains(QLatin1String("<img")))
        return;

    lastClassicAlias_ = visible.mid(match.start, match.length);
    lastClassicGlyph_ = emoji->unicodeString;
    const bool space = typed == QLatin1Char(' ');
    if (space) {
        lastClassicAlias_ += typed;
        lastClassicGlyph_ += typed;
    }
    QTextCharFormat format;
    format.setProperty(ClassicSmileyNameProperty, match.name);
    cursor.beginEditBlock();
    cursor.setPosition(match.start);
    cursor.setPosition(match.start + match.length, QTextCursor::KeepAnchor);
    cursor.insertText(emoji->unicodeString, format);
    if (space)
        cursor.movePosition(QTextCursor::Right);
    cursor.endEditBlock();
    setTextCursor(cursor);
    setCurrentCharFormat(QTextCharFormat());
    lastClassicEnd_ = cursor.position();
    lastClassicRevision_ = document()->revision();
}

bool MessageTextEditWidget::restoreClassicSmiley()
{
    auto cursor = textCursor();
    if (lastClassicEnd_ < 0 || lastClassicRevision_ != document()->revision()
        || cursor.hasSelection() || cursor.position() != lastClassicEnd_)
        return false;
    cursor.setPosition(lastClassicEnd_ - int(lastClassicGlyph_.size()), QTextCursor::KeepAnchor);
    if (cursor.selectedText() != lastClassicGlyph_)
        return false;
    cursor.insertText(lastClassicAlias_, QTextCharFormat());
    setTextCursor(cursor);
    setCurrentCharFormat(QTextCharFormat());
    lastClassicEnd_ = -1;
    return true;
}

void MessageTextEditWidget::keyPressEvent(QKeyEvent* event)
{
    if (!event)
        return;
    // Holding Escape must not cancel a local operation and then also leave
    // the composer or close the thread.
    if (event->key() == Qt::Key_Escape && event->isAutoRepeat()) {
        event->accept();
        return;
    }

    const bool autoConvert = MLOptions::instance()->optionObject<bool>(
        EMOJI_CONVERT_CLASSIC, EMOJI_CONVERT_CLASSIC_DEFAULT)->value().toBool();
    if (autoConvert && event->key() == Qt::Key_Backspace
        && event->modifiers() == Qt::NoModifier && restoreClassicSmiley()) {
        event->accept();
        return;
    }
    lastClassicEnd_ = -1;
    const bool typed = autoConvert && !isReadOnly() && !textCursor().hasSelection()
        && event->text().size() == 1
        && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    const int previousPosition = typed ? textCursor().position() : -1;
    if (typed && currentCharFormat().hasProperty(ClassicSmileyNameProperty))
        setCurrentCharFormat(QTextCharFormat());
    const bool completionVisible = completionPopupVisible();
    switch (composerShortcut(*event, completionVisible, textCursor().hasSelection())) {
    case ComposerShortcut::ShowToolbar: setFormattingToolbarPreferredVisible(true); break;
    case ComposerShortcut::HideToolbar: setFormattingToolbarPreferredVisible(false); break;
    case ComposerShortcut::Bold: toggleBold(); break;
    case ComposerShortcut::Italic: toggleItalic(); break;
    case ComposerShortcut::Strike: toggleStrikeOut(); break;
    case ComposerShortcut::InlineCode: toggleInlineCode(); break;
    case ComposerShortcut::CodeBlock: toggleCodeBlock(); break;
    case ComposerShortcut::Link: insertLink(); break;
    case ComposerShortcut::None:
        if (!completionVisible) {
            switch (event->key()) {
            case Qt::Key_Up:
                emit upArrowPressed();
                break;
            case Qt::Key_Escape:
                emit escapePressed();
                InteractiveTextEdit::keyPressEvent(event);
                // Do not propagate the same Escape after canceling an editor action.
                event->accept();
                return;
            default:
                break;
            }
        }
        InteractiveTextEdit::keyPressEvent(event);
        if (typed)
            convertClassicSmiley(previousPosition, event->text().at(0));
        return;
    }
    event->accept();
}

void MessageTextEditWidget::resizeEvent(QResizeEvent* event)
{
    QTextEdit::resizeEvent(event);
    updateHeightToContents();
}

void MessageTextEditWidget::updateHeightToContents()
{
    if (!document() || !document()->documentLayout()) {
        return;
    }

    const QMargins margins = contentsMargins();
    const int chromeHeight = margins.top() + margins.bottom() + 2 * frameWidth();
    const int documentMargins =
        static_cast<int>(std::ceil(document()->documentMargin() * 2.0));
    const int lineHeight = fontMetrics().lineSpacing();
    const int oneLineHeight = lineHeight + documentMargins + chromeHeight;
    const int laidOutHeight = static_cast<int>(std::ceil(
        document()->documentLayout()->documentSize().height())) + chromeHeight;
    const int explicitLineHeight = std::max(1, document()->blockCount()) * lineHeight
        + documentMargins + chromeHeight;
    const int preferredMinimum = MLOptions::instance()->value<int>(COMPOSER_MINIMUM_HEIGHT,
        COMPOSER_MINIMUM_HEIGHT_DEFAULT);
    const int minimumHeight = std::max(oneLineHeight, std::clamp(preferredMinimum, 0, COMPOSER_MAXIMUM_HEIGHT));
    const int wantedHeight = std::clamp(
        std::max(laidOutHeight, explicitLineHeight), minimumHeight,
        std::max(minimumHeight, COMPOSER_MAXIMUM_HEIGHT));

    if (height() != wantedHeight) {
        setFixedHeight(wantedHeight);
        updateGeometry();
    }
}

bool MessageTextEditWidget::hasNonEmptyText()
{
    return document()->characterCount() > 1;
}

} // namespace Mattermost
