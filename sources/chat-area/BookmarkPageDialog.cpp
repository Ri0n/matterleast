// SPDX-License-Identifier: MIT
#include "BookmarkBar.h"
#include "backend/Account.h"
#include "ChannelHeaderTextLabel.h"
#include "post/MessageContentWidget.h"
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QScrollArea>
#include <QVBoxLayout>

namespace Mattermost {
void BookmarkBar::showPage()
{
    auto* page = model_.page();
    auto* dialog = new QDialog(parentWidget());
    editor_ = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(dialog);
    auto* title = new QLineEdit;
    title->setPlaceholderText(tr("Title"));
    layout->addWidget(title);
    auto* notice = new QLabel;
    notice->setTextFormat(Qt::PlainText);
    notice->setWordWrap(true);
    layout->addWidget(notice);
    auto* tabs = new QTabWidget;
    auto* preview = new QScrollArea;
    preview->setFrameShape(QFrame::NoFrame);
    preview->setWidgetResizable(true);
    preview->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new MessageContentWidget;
    body->setObjectName(QStringLiteral("bookmarkPagePreview"));
    auto* container = new QWidget;
    auto* column = new QVBoxLayout(container);
    column->setContentsMargins(12, 10, 12, 10);
    column->addWidget(body);
    column->addStretch();
    body->setEmojiRegistry(&account_.emojiRegistry());
    header_.bindMarkdownLinks(*body);
    preview->setWidget(container);
    auto* edit = new QPlainTextEdit;
    edit->setPlaceholderText(tr("Write in Markdown…"));
    tabs->addTab(preview, tr("Preview"));
    tabs->addTab(edit, tr("Edit"));
    layout->addWidget(tabs, 1);
    auto* history = new QComboBox;
    layout->addWidget(history);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Close);
    auto* discard = box->addButton(tr("Discard draft"), QDialogButtonBox::DestructiveRole);
    auto* exportPage = box->addButton(tr("Export…"), QDialogButtonBox::ActionRole);
    auto* save = box->button(QDialogButtonBox::Save);
    layout->addWidget(box);
    auto render = [body, edit] { body->setMessage(edit->toPlainText()); };
    connect(tabs, &QTabWidget::currentChanged, dialog, [render](int index) { if (!index) render(); });
    const auto content = [=](bool opening) {
        QSignalBlocker blocker(edit);
        dialog->setWindowTitle(page->creating() ? tr("Create page") : page->title());
        title->setVisible(page->creating());
        title->setText(page->title());
        if (edit->toPlainText() != page->text()) edit->setPlainText(page->text());
        // Recovered drafts open for reading too. A merge or history restore
        // inside an already open dialog should expose the editable source.
        const int index = page->creating() || (!opening && page->dirty()) ? 1 : 0;
        if (!index && !tabs->currentIndex()) render();
        tabs->setCurrentIndex(index);
        history->clear();
        history->addItem(tr("Local history"));
        history->addItems(page->history());
        history->setVisible(history->count() > 1);
    };
    auto state = [=] {
        notice->setText(page->notice());
        notice->setVisible(!page->notice().isEmpty());
        title->setReadOnly(page->busy());
        edit->setReadOnly(page->busy());
        history->setEnabled(!page->busy());
        box->button(QDialogButtonBox::Close)->setEnabled(!page->busy());
        discard->setVisible(page->dirty());
        discard->setEnabled(!page->busy());
        save->setEnabled(!page->busy() && (page->dirty() || !page->notice().isEmpty()));
        save->setText(page->dirty() ? tr("Save") : tr("Refresh"));
    };
    connect(page, &BookmarkPage::contentChanged, dialog, [content] { content(false); });
    connect(page, &BookmarkPage::stateChanged, dialog, state);
    connect(page, &BookmarkPage::closed, dialog, &QDialog::reject);
    connect(dialog, &QDialog::finished, page, [page, dialog] {
        QObject::disconnect(page, nullptr, dialog, nullptr);
        page->close();
    });
    connect(history, qOverload<int>(&QComboBox::activated), dialog, [page](int index) {
        if (index > 0) page->restore(index - 1);
    });
    auto changed = [=] { page->edit(title->text(), edit->toPlainText()); };
    connect(title, &QLineEdit::textEdited, dialog, changed);
    connect(edit, &QPlainTextEdit::textChanged, dialog, changed);
    connect(save, &QPushButton::clicked, page, &BookmarkPage::save);
    connect(box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(discard, &QPushButton::clicked, dialog, [=] {
        if (QMessageBox::question(dialog, tr("Discard draft"), tr("Discard your local changes?")) == QMessageBox::Yes)
            page->discard();
    });
    connect(exportPage, &QPushButton::clicked, dialog, [dialog, page] {
        auto* picker = new QFileDialog(dialog, tr("Export Markdown"));
        picker->setAttribute(Qt::WA_DeleteOnClose);
        picker->setAcceptMode(QFileDialog::AcceptSave);
        picker->setDefaultSuffix("md");
        picker->selectFile("page.md");
        connect(picker, &QFileDialog::urlSelected, page, &BookmarkPage::exportTo);
        picker->open();
    });
    content(true);
    state();
    dialog->resize(720, 540);
    dialog->open();
    if (page->creating()) title->setFocus();
}
}
