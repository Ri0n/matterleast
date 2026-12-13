#include "UserGroupEditorDialog.h"

#include <QDialogButtonBox>
#include <QAction>
#include <QPointer>
#include <QMessageBox>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QPushButton>
#include <QVBoxLayout>

#include "application/UserGroupsModel.h"
#include "DirectoryListWidgets.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendUser.h"
#include "graphics/AvatarImage.h"
#include "info-dialogs/UserProfileDialog.h"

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

    auto* members = new DirectoryItemList(this);
    memberList = members;
    members->setObjectName(QStringLiteral("groupMembersList"));
    members->profileRequested = [this](QListWidgetItem& item) {
        showProfile(item.data(Qt::UserRole).toString());
    };
    members->removeRequested = [this](QListWidgetItem& item) {
        const auto id = item.data(Qt::UserRole).toString();
        if (model.canEdit() && !model.busy()) model.toggleMember(id);
    };
    layout->addWidget(memberList, 1);
    removeMemberAction = new QAction(tr("Remove"), memberList);
    removeMemberAction->setShortcut(QKeySequence(Qt::Key_Delete));
    removeMemberAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    memberList->addAction(removeMemberAction);
    connect(removeMemberAction, &QAction::triggered, this, &UserGroupEditorDialog::removeSelectedMember);
    connect(memberList, &QListWidget::itemSelectionChanged, this, &UserGroupEditorDialog::updateSelection);

    auto* addLabel = new QLabel(tr("Add people"), this);
    QFont addFont = addLabel->font();
    addFont.setBold(true);
    addLabel->setFont(addFont);
    layout->addWidget(addLabel);

    userSearchEdit = new QLineEdit(this);
    userSearchEdit->setPlaceholderText(tr("Search people"));
    layout->addWidget(userSearchEdit);

    auto* candidates = new DirectoryItemList(this);
    userSearchResults = candidates;
    candidates->profileRequested = [this](QListWidgetItem& item) {
        showProfile(item.data(Qt::UserRole).toString());
    };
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

    const QSignalBlocker membersBlock(memberList), candidatesBlock(userSearchResults);
    const auto* selected = memberList->currentItem();
    const auto selectedId = selected ? selected->data(Qt::UserRole).toString() : QString();
    const auto* candidate = userSearchResults->currentItem();
    const auto candidateId = candidate ? candidate->data(Qt::UserRole).toString() : QString();
    const auto members = model.members();
    const auto append = [this](QListWidget* list, const QVariantMap& row) {
        const auto id = row.value("id").toString();
        const auto label = row.value("label").toString();
        const auto* account = model.account();
        const auto* user = account ? account->storage()->getUserById(id) : nullptr;
        auto* item = new QListWidgetItem(directoryAvatarIcon(
            user ? avatarPixmap(user->avatar) : QPixmap(), label,
            user ? user->status : QString(), list->palette()), label, list);
        item->setData(Qt::UserRole, id);
        item->setData(DirectoryProfileRole, !id.isEmpty());
        item->setData(DirectoryMetaRole, QStringLiteral("@") + row.value("username").toString());
        return item;
    };
    memberList->clear();
    for (const auto& value : members) {
        auto* item = append(memberList, value.toMap());
        if (editable) item->setData(DirectoryRemoveRole, tr("Remove"));
        if (item->data(Qt::UserRole).toString() == selectedId) memberList->setCurrentItem(item);
    }
    memberCountLabel->setText(!model.membersReady() && model.busy() ? tr("Loading…")
        : tr("%n member(s)", nullptr, members.size()));

    userSearchResults->clear();
    for (const auto& value : model.candidates()) {
        auto* item = append(userSearchResults, value.toMap());
        if (item->data(Qt::UserRole).toString() == candidateId)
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
    removeMemberAction->setEnabled(editable && memberList->currentItem());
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
    const auto* item = memberList->currentItem();
    if (item)
        model.toggleMember(item->data(Qt::UserRole).toString());
}

void UserGroupEditorDialog::showProfile(const QString& id)
{
    auto* owner = model.account();
    if (!owner || !owner->backend() || id.isEmpty()) return;
    const QPointer<UserGroupEditorDialog> guard(this);
    const QPointer<Account> account(owner);
    const QPointer<Backend> session(owner->backend());
    UserProfileService::instance(*session).ensureUser(id, [guard, account, session](const BackendUser* user) {
        if (!guard || !account || !session || guard->model.account() != account.data()
            || account->backend() != session.data() || !guard->model.editing()) return;
        if (user) UserProfileDialog::showTransient(*account, *user, guard);
        else QMessageBox::warning(guard, guard->tr("View profile"), guard->tr("Could not load the user profile."));
    });
}

void UserGroupEditorDialog::reject()
{
    if (!model.saving())
        QDialog::reject();
}

} // namespace Mattermost
