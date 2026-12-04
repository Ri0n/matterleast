#include "UserGroupEditorDialog.h"

#include <QDialogButtonBox>
#include <QFont>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "application/UserGroupsModel.h"

namespace Mattermost {

UserGroupEditorDialog::UserGroupEditorDialog(UserGroupsModel& source, QWidget* parent)
    : QDialog(parent), model(source)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(model.newGroup() ? tr("Create user group") : tr("Edit user group"));
    resize(560, 620);
    buildUi();
    if (!model.newGroup()) {
        const auto group = model.group();
        displayNameEdit->setText(group.value("displayName").toString());
        mentionEdit->setText(QStringLiteral("@") + group.value("name").toString());
        mentionEditedManually = true;
    }
    connect(&model, &UserGroupsModel::changed, this, &UserGroupEditorDialog::refresh);
    connect(&model, &UserGroupsModel::saved, this, &QDialog::accept);
    refresh();
}

void UserGroupEditorDialog::buildUi()
{
    auto* layout = new QVBoxLayout(this);

    auto* form = new QFormLayout;
    displayNameEdit = new QLineEdit(this);
    displayNameEdit->setMaxLength(64);
    displayNameEdit->setPlaceholderText(tr("Name"));
    form->addRow(tr("Name:"), displayNameEdit);

    mentionEdit = new QLineEdit(this);
    mentionEdit->setMaxLength(65);
    mentionEdit->setPlaceholderText(tr("@mention"));
    form->addRow(tr("Mention:"), mentionEdit);
    layout->addLayout(form);

    connect(displayNameEdit, &QLineEdit::textChanged, this,
            [this](const QString& text) {
        if (model.newGroup() && !mentionEditedManually) {
            const QString suggested = model.suggestMention(text);
            mentionEdit->setText(
                suggested.isEmpty() ? QString() : QStringLiteral("@") + suggested);
        }
    });
    connect(mentionEdit, &QLineEdit::textEdited, this,
            [this] { mentionEditedManually = true; });

    auto* membersHeader = new QHBoxLayout;
    auto* membersTitle = new QLabel(tr("Members"), this);
    QFont titleFont = membersTitle->font();
    titleFont.setBold(true);
    membersTitle->setFont(titleFont);
    memberCountLabel = new QLabel(this);
    membersHeader->addWidget(membersTitle);
    membersHeader->addStretch(1);
    membersHeader->addWidget(memberCountLabel);
    layout->addLayout(membersHeader);

    memberTable = new QTableWidget(this);
    memberTable->setColumnCount(2);
    memberTable->setHorizontalHeaderLabels({tr("Person"), tr("Mention")});
    memberTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    memberTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    memberTable->verticalHeader()->hide();
    memberTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    memberTable->setSelectionMode(QAbstractItemView::SingleSelection);
    memberTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(memberTable, 1);

    removeMemberButton = new QPushButton(tr("Remove selected"), this);
    layout->addWidget(removeMemberButton, 0, Qt::AlignRight);
    connect(removeMemberButton, &QPushButton::clicked,
            this, &UserGroupEditorDialog::removeSelectedMember);
    connect(memberTable, &QTableWidget::itemSelectionChanged, this, &UserGroupEditorDialog::updateSelection);

    auto* addLabel = new QLabel(tr("Add people"), this);
    QFont addFont = addLabel->font();
    addFont.setBold(true);
    addLabel->setFont(addFont);
    layout->addWidget(addLabel);

    userSearchEdit = new QLineEdit(this);
    userSearchEdit->setPlaceholderText(tr("Search people"));
    layout->addWidget(userSearchEdit);

    userSearchResults = new QListWidget(this);
    userSearchResults->setMaximumHeight(150);
    userSearchResults->hide();
    layout->addWidget(userSearchResults);

    addPersonButton = new QPushButton(tr("Add selected person"), this);
    addPersonButton->setEnabled(false);
    addPersonButton->hide();
    layout->addWidget(addPersonButton, 0, Qt::AlignRight);

    connect(userSearchEdit, &QLineEdit::textChanged, &model, &UserGroupsModel::searchUsers);
    connect(userSearchResults, &QListWidget::itemSelectionChanged, this, &UserGroupEditorDialog::updateSelection);
    connect(userSearchResults, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { addSelectedPerson(); });
    connect(addPersonButton, &QPushButton::clicked, this, &UserGroupEditorDialog::addSelectedPerson);

    statusLabel = new QLabel(this);
    statusLabel->setTextFormat(Qt::PlainText);
    statusLabel->setWordWrap(true);
    layout->addWidget(statusLabel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    closeButton = buttons->button(QDialogButtonBox::Cancel);
    retryButton = buttons->addButton(tr("Retry members"), QDialogButtonBox::ActionRole);
    saveButton = buttons->addButton(model.newGroup() ? tr("Create group") : tr("Save"),
        QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);
    connect(retryButton, &QPushButton::clicked, &model, &UserGroupsModel::loadMembers);
    connect(saveButton, &QPushButton::clicked, this, [this] {
        model.save(displayNameEdit->text(), mentionEdit->text());
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &UserGroupEditorDialog::reject);
}

void UserGroupEditorDialog::refresh()
{
    if (!model.active()) {
        reject();
        return;
    }
    // A successful save returns the model to its directory before emitting saved().
    if (!model.editing())
        return;

    const bool editable = model.canEdit() && !model.busy();
    const auto group = model.group();
    const bool writableGroup = model.newGroup() || group.value("editable").toBool();
    displayNameEdit->setReadOnly(!editable);
    mentionEdit->setReadOnly(!editable);
    userSearchEdit->setEnabled(editable);
    userSearchResults->setEnabled(editable);
    saveButton->setVisible(writableGroup);
    saveButton->setEnabled(editable);
    closeButton->setEnabled(!model.saving());
    closeButton->setText(writableGroup ? tr("Cancel") : tr("Close"));
    retryButton->setVisible(!model.newGroup() && !model.membersReady());
    retryButton->setEnabled(!model.busy());
    statusLabel->setText(!model.error().isEmpty() ? model.error()
        : !writableGroup ? tr("Directory-backed or archived groups are read-only.") : QString());
    statusLabel->setVisible(!statusLabel->text().isEmpty());

    const QSignalBlocker membersBlock(memberTable), candidatesBlock(userSearchResults);
    const auto* selected = memberTable->item(memberTable->currentRow(), 0);
    const auto selectedId = selected ? selected->data(Qt::UserRole).toString() : QString();
    const auto* candidate = userSearchResults->currentItem();
    const auto candidateId = candidate ? candidate->data(Qt::UserRole).toString() : QString();
    const auto members = model.members();
    memberTable->clearContents();
    memberTable->setRowCount(members.size());
    for (int i = 0; i < members.size(); ++i) {
        const auto row = members.at(i).toMap();
        auto* item = new QTableWidgetItem(row.value("label").toString());
        item->setData(Qt::UserRole, row.value("id"));
        memberTable->setItem(i, 0, item);
        memberTable->setItem(i, 1, new QTableWidgetItem(QStringLiteral("@") + row.value("username").toString()));
        if (row.value("id").toString() == selectedId)
            memberTable->selectRow(i);
    }
    memberCountLabel->setText(!model.membersReady() && model.busy() ? tr("Loading…")
        : tr("%n member(s)", nullptr, members.size()));

    userSearchResults->clear();
    for (const auto& value : model.candidates()) {
        const auto row = value.toMap();
        auto* item = new QListWidgetItem(row.value("label").toString() + QStringLiteral("  @")
            + row.value("username").toString(), userSearchResults);
        item->setData(Qt::UserRole, row.value("id"));
        if (row.value("id").toString() == candidateId)
            userSearchResults->setCurrentItem(item);
    }
    const bool hasCandidates = userSearchResults->count() > 0;
    userSearchResults->setVisible(hasCandidates);
    addPersonButton->setVisible(hasCandidates);
    updateSelection();
}

void UserGroupEditorDialog::updateSelection()
{
    const bool editable = model.canEdit() && !model.busy();
    removeMemberButton->setEnabled(editable && memberTable->item(memberTable->currentRow(), 0));
    addPersonButton->setEnabled(editable && userSearchResults->currentItem());
}

void UserGroupEditorDialog::addSelectedPerson()
{
    const auto* item = userSearchResults->currentItem();
    if (item)
        model.toggleMember(item->data(Qt::UserRole).toString());
}

void UserGroupEditorDialog::removeSelectedMember()
{
    const auto* item = memberTable->item(memberTable->currentRow(), 0);
    if (item)
        model.toggleMember(item->data(Qt::UserRole).toString());
}

void UserGroupEditorDialog::reject()
{
    if (!model.saving())
        QDialog::reject();
}

} // namespace Mattermost
