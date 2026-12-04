#include "UserGroupsDialog.h"

#include <QDialogButtonBox>
#include <QFont>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "UserGroupEditorDialog.h"
#include "backend/Account.h"

namespace Mattermost {

UserGroupsDialog::UserGroupsDialog(Account& account, QWidget* parent)
    : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("User groups"));
    resize(620, 620);

    auto* layout = new QVBoxLayout(this);

    auto* header = new QHBoxLayout;
    auto* title = new QLabel(tr("User groups"), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    if (titleFont.pointSizeF() > 0.0) {
        titleFont.setPointSizeF(titleFont.pointSizeF() + 2.0);
    } else if (titleFont.pixelSize() > 0) {
        titleFont.setPixelSize(titleFont.pixelSize() + 3);
    }
    title->setFont(titleFont);

    createButton = new QPushButton(tr("Create group"), this);
    header->addWidget(title);
    header->addStretch(1);
    header->addWidget(createButton);
    layout->addLayout(header);

    searchEdit = new QLineEdit(this);
    searchEdit->setPlaceholderText(tr("Search groups"));
    searchEdit->setClearButtonEnabled(true);
    layout->addWidget(searchEdit);
    statusLabel = new QLabel(this);
    statusLabel->setTextFormat(Qt::PlainText);
    statusLabel->setWordWrap(true);
    layout->addWidget(statusLabel);

    table = new QTableWidget(this);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels(
        {tr("Group"), tr("Mention"), tr("Members")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(
        2, QHeaderView::ResizeToContents);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    layout->addWidget(table, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    openButton = buttons->addButton(tr("Open"), QDialogButtonBox::ActionRole);
    openButton->setEnabled(false);
    layout->addWidget(buttons);

    connect(searchEdit, &QLineEdit::textChanged, &model, &UserGroupsModel::searchGroups);
    connect(createButton, &QPushButton::clicked, this, [this] {
        if (model.createGroup())
            openEditor();
    });
    connect(openButton, &QPushButton::clicked, this, &UserGroupsDialog::openSelectedGroup);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(table, &QTableWidget::cellDoubleClicked, this, [this](int, int) { openSelectedGroup(); });
    connect(table, &QTableWidget::itemSelectionChanged, this, &UserGroupsDialog::updateSelection);
    connect(&model, &UserGroupsModel::changed, this, &UserGroupsDialog::refresh);
    model.open(account);
}

void UserGroupsDialog::refresh()
{
    if (model.editing())
        return;
    const auto* selected = table->currentRow() < 0 ? nullptr : table->item(table->currentRow(), 0);
    const auto selectedId = selected ? selected->data(Qt::UserRole).toString() : QString();
    const auto rows = model.groups();
    const QSignalBlocker block(table);
    table->clearContents();
    table->setRowCount(rows.size());
    int selectedRow = -1;
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toMap();
        const auto id = row.value("id").toString();
        QString label = row.value("label").toString();
        if (row.value("archived").toBool())
            label += tr(" (archived)");
        auto* item = new QTableWidgetItem(label);
        item->setData(Qt::UserRole, id);
        item->setData(Qt::UserRole + 1, row.value("editable"));
        if (!row.value("editable").toBool())
            item->setToolTip(tr("Read-only group"));
        table->setItem(i, 0, item);
        table->setItem(i, 1, new QTableWidgetItem(QStringLiteral("@") + row.value("name").toString()));
        table->setItem(i, 2, new QTableWidgetItem(row.value("count").toString()));
        if (id == selectedId)
            selectedRow = i;
    }
    if (!rows.isEmpty())
        table->selectRow(selectedRow < 0 ? 0 : selectedRow);
    searchEdit->setEnabled(model.active());
    createButton->setEnabled(model.active() && !model.saving());
    statusLabel->setText(!model.error().isEmpty() ? model.error()
        : model.busy() ? tr("Loading…") : !model.active() ? tr("Server is disconnected.") : QString());
    statusLabel->setVisible(!statusLabel->text().isEmpty());
    updateSelection();
}

void UserGroupsDialog::updateSelection()
{
    const auto* item = table->item(table->currentRow(), 0);
    openButton->setEnabled(item && model.active() && !model.busy() && !model.editing());
    openButton->setText(item && item->data(Qt::UserRole + 1).toBool() ? tr("Edit") : tr("View"));
}

void UserGroupsDialog::openSelectedGroup()
{
    const auto* item = table->item(table->currentRow(), 0);
    if (item && model.openGroup(item->data(Qt::UserRole).toString()))
        openEditor();
}

void UserGroupsDialog::openEditor()
{
    auto* editor = new UserGroupEditorDialog(model, this);
    editor->setWindowModality(Qt::WindowModal);
    connect(editor, &QDialog::finished, this, [this] { model.back(); });
    editor->show();
}

} // namespace Mattermost
