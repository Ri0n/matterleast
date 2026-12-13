#include "UserGroupsDialog.h"

#include <QDialogButtonBox>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QPushButton>
#include <QListWidget>
#include <QVBoxLayout>

#include "UserGroupEditorDialog.h"
#include "DirectoryListWidgets.h"
#include "channel-tree/ChannelIcons.h"
#include "backend/Account.h"

namespace Mattermost {


UserGroupsDialog::UserGroupsDialog(Account& account, QWidget* parent)
    : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("User groups"));
    resize(620, 620);

    auto* layout = new QVBoxLayout(this);

    statusLabel = new QLabel(this);
    statusLabel->setTextFormat(Qt::PlainText);
    statusLabel->setWordWrap(true);
    layout->addWidget(statusLabel);

    list = new QListWidget(this);
    list->setItemDelegate(new DirectoryItemDelegate(list));
    list->setUniformItemSizes(true);
    list->setMouseTracking(true);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(list, 1);

    searchEdit = new QLineEdit(this);
    searchEdit->setPlaceholderText(tr("Search groups"));
    searchEdit->setClearButtonEnabled(true);
    layout->addWidget(searchEdit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    createButton = buttons->addButton(tr("Create group…"), QDialogButtonBox::ActionRole);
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
    connect(list, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { openSelectedGroup(); });
    connect(list, &QListWidget::itemSelectionChanged, this, &UserGroupsDialog::updateSelection);
    connect(&model, &UserGroupsModel::changed, this, &UserGroupsDialog::refresh);
    model.open(account);
}

void UserGroupsDialog::refresh()
{
    if (model.editing())
        return;
    const auto* selected = list->currentItem();
    const auto selectedId = selected ? selected->data(Qt::UserRole).toString() : QString();
    const auto rows = model.groups();
    const QSignalBlocker block(list);
    list->clear();
    int selectedRow = -1;
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toMap();
        const auto id = row.value("id").toString();
        QString label = row.value("label").toString();
        if (row.value("archived").toBool())
            label += tr(" (archived)");
        auto* item = new QListWidgetItem(ChannelIcons::groupConversation(), label, list);
        item->setData(Qt::UserRole, id);
        item->setData(Qt::UserRole + 1, row.value("editable"));
        if (!row.value("editable").toBool())
            item->setToolTip(tr("Read-only group"));
        item->setData(DirectoryMetaRole, QStringLiteral("@") + row.value("name").toString()
            + QStringLiteral(" · ") + tr("%1 members").arg(row.value("count").toInt()));
        if (id == selectedId)
            selectedRow = i;
    }
    if (!rows.isEmpty())
        list->setCurrentRow(selectedRow < 0 ? 0 : selectedRow);
    searchEdit->setEnabled(model.active());
    createButton->setEnabled(model.active() && !model.saving());
    statusLabel->setText(!model.error().isEmpty() ? model.error()
        : model.busy() ? tr("Loading…") : !model.active() ? tr("Server is disconnected.") : QString());
    statusLabel->setVisible(!statusLabel->text().isEmpty());
    updateSelection();
}

void UserGroupsDialog::updateSelection()
{
    const auto* item = list->currentItem();
    openButton->setEnabled(item && model.active() && !model.busy() && !model.editing());
    openButton->setText(item && item->data(Qt::UserRole + 1).toBool() ? tr("Edit") : tr("View"));
}

void UserGroupsDialog::openSelectedGroup()
{
    const auto* item = list->currentItem();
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
