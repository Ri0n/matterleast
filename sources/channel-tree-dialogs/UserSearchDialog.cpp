/**
 * @file UserSearchDialog.cpp
 * @brief Server-backed user search and DM/GM conversation picker.
 */

#include "backend/ActiveDirectory.h"
#include "ui/ThemeIconWidgets.h"
#include "UserSearchDialog.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QListWidget>
#include "DirectoryListWidgets.h"
#include <QToolButton>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "backend/types/BackendTeam.h"
#include "channel-tree/ChannelIcons.h"
#include "navigation/AppNavigationService.h"
#include "ui_FilterListDialog.h"
#include "ui/FlowLayout.h"

namespace Mattermost {

namespace {

constexpr int ExistingConversationRole = Qt::UserRole + 1;
constexpr int ParticipantIdsRole = Qt::UserRole + 2;

} // namespace

UserSearchDialog::UserSearchDialog(Backend& backend,
                                   const FilterListDialogConfig& cfg,
                                   UserSearchOptions options,
                                   const QSet<QString>& disabledUserIds,
                                   QWidget* parent,
                                   Mode mode, Account* account)
    : UserListDialog(parent)
    , backend(backend)
    , cfg(cfg)
    , discovery(backend, std::move(options), mode)
    , disabledUserIds(disabledUserIds)
    , mode(mode)
{
    // UserDiscovery owns filtering and asynchronous queries. The generic
    // FilterListDialog filter operates only on local list items.
    setClientSideFilteringEnabled(false);
    setProfileBackend(&backend, account);
    create(cfg, {}, {QStringLiteral("Full Name"), QStringLiteral("Status")});

    if (mode != Mode::UserSelection) {
        setupConversationUi();
        ui->filterLineEdit->setPlaceholderText(mode == Mode::ChannelMembers
            ? tr("Search people to add") : tr("Filter conversations or search users"));
    } else {
        ui->filterLineEdit->setPlaceholderText(
            QStringLiteral("Filter DMs or search users"));
    }

    connect(ui->filterLineEdit, &QLineEdit::textEdited, &discovery, &UserDiscovery::setSearchText);
    connect(&discovery, &UserDiscovery::resultsChanged, this, &UserSearchDialog::showUsers);
    connect(&discovery, &UserDiscovery::membersIdentified, this, [this](const QSet<QString>& ids) {
        this->disabledUserIds.unite(ids);
    });
    connect(&discovery, &UserDiscovery::groupParticipantsChanged, this, [this] {
        if (!selectedParticipantIds.isEmpty()) showUsers();
    }, Qt::QueuedConnection);
    connect(&discovery, &UserDiscovery::retired, this, [this] {
        setEnabled(false);
        reject();
    });
    connect(this, &QDialog::finished, this, [this] {
        // Generic selection callers may still read the accepted user until the
        // dialog is destroyed. Stop the query but keep the selection valid.
        if (this->mode == Mode::UserSelection) discovery.cancelSearch();
        else discovery.deactivate();
        memberBatch.reset();
    });
    showUsers();
}

UserSearchDialog* UserSearchDialog::showConversationPicker(Account& account, QWidget* parent)
{
    auto* backend = account.backend();
    if (!backend) return nullptr;
    FilterListDialogConfig config;
    config.title = tr("Start Conversation");
    config.description = tr(
        "Open an existing direct or group conversation, or choose participants "
        "for a new one.");
    config.filterLabelText = tr("Filter or search people");
    // Conversation mode owns its action buttons; FilterListDialog must not
    // replace them on every asynchronous list rebuild.
    config.buttons = QDialogButtonBox::NoButton;
    config.disabledItemTooltip = tr("This user cannot be selected");

    UserSearchOptions options;
    options.limit = 100;

    auto* dialog = new UserSearchDialog(
        *backend, config, options, {}, parent, Mode::ConversationPicker, &account);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    return dialog;
}

UserSearchDialog* UserSearchDialog::showChannelMemberPicker(
    Backend& backend, BackendChannel& channel, QWidget* parent, Account* account)
{
    FilterListDialogConfig config;
    config.title = tr("Add Channel Members");
    config.description = tr("Choose people to add to '%1'. Double-click a person to select them.")
        .arg(channel.display_name);
    config.filterLabelText = tr("Search people");
    config.buttons = QDialogButtonBox::NoButton;
    UserSearchOptions options;
    options.teamId = channel.team ? channel.team->id : QString();
    options.notInChannelId = channel.id;
    QSet<QString> existing;
    for (auto it = channel.members.cbegin(); it != channel.members.cend(); ++it) {
        existing.insert(it.key());
    }
    auto* dialog = new UserSearchDialog(
        backend, config, options, existing, parent, Mode::ChannelMembers, account);
    dialog->memberChannel = &channel;
    const auto revoke = [dialog] {
        dialog->discovery.deactivate();
        dialog->setEnabled(false);
        dialog->reject();
    };
    connect(&channel, &BackendChannel::onLeave, dialog, revoke);
    connect(&channel, &QObject::destroyed, dialog, revoke);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    return dialog;
}

void UserSearchDialog::setupConversationUi()
{
    participantHost = new QWidget(this);
    participantHost->setObjectName(QStringLiteral("conversationParticipants"));
    participantLayout = mode == Mode::ChannelMembers
        ? static_cast<QLayout*>(new FlowLayout(participantHost))
        : static_cast<QLayout*>(new QHBoxLayout(participantHost));
    participantLayout->setContentsMargins(0, 2, 0, 2);
    participantLayout->setSpacing(5);
    ui->verticalLayout->insertWidget(1, participantHost);

    // The .ui file starts with Ok/Cancel. Conversation mode deliberately uses
    // explicit state-dependent actions instead of a generic "OK".
    ui->buttonBox->setStandardButtons(QDialogButtonBox::Cancel);
    if (mode == Mode::ChannelMembers) {
        addMembersButton = ui->buttonBox->addButton(tr("Add"), QDialogButtonBox::ActionRole);
        addMembersButton->setObjectName(QStringLiteral("addSelectedMembersButton"));
        memberError = new QLabel(this);
        memberError->setObjectName(QStringLiteral("channelMemberError"));
        memberError->setTextFormat(Qt::PlainText);
        memberError->setWordWrap(true);
        memberError->hide();
        ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->buttonBox), memberError);
        connect(addMembersButton, &QPushButton::clicked,
                this, &UserSearchDialog::addSelectedChannelMembers);
    } else {
        openConversationButton = ui->buttonBox->addButton(
            tr("Open chat"), QDialogButtonBox::ActionRole);
        newConversationButton = ui->buttonBox->addButton(
            tr("New conversation"), QDialogButtonBox::ActionRole);
        openConversationButton->setObjectName(QStringLiteral("openConversationButton"));
        newConversationButton->setObjectName(QStringLiteral("newConversationButton"));

        connect(openConversationButton, &QPushButton::clicked,
                this, &UserSearchDialog::openSelectedConversation);
        connect(newConversationButton, &QPushButton::clicked,
                this, &UserSearchDialog::createConversation);
    }
    connect(itemList(), &QListWidget::itemActivated,
            this, [this](QListWidgetItem* item) { handleConversationDoubleClick(itemList()->row(item)); });
    connect(itemList(), &QListWidget::itemSelectionChanged,
            this, &UserSearchDialog::updateConversationActions);

    rebuildParticipantChips();
    updateConversationActions();
}

const BackendUser* UserSearchDialog::getSelectedUser()
{
    if (!discovery.active()) return nullptr;
    const BackendUser* user = UserListDialog::getSelectedUser();
    if (handledExistingConversation
        || (mode == Mode::ChannelMembers && user && disabledUserIds.contains(user->id))) {
        return nullptr;
    }
    return user;
}

void UserSearchDialog::setItemCountLabel(uint32_t count)
{
    ui->usersCountLabel->setText(QString::number(count)
        + (count == 1 ? QStringLiteral(" result") : QStringLiteral(" results")));
}

void UserSearchDialog::accept()
{
    if (!discovery.active()) return;
    if (mode == Mode::ChannelMembers) {
        addSelectedChannelMembers();
        return;
    }
    if (mode == Mode::ConversationPicker) {
        if (openConversationButton && openConversationButton->isVisible()
            && openConversationButton->isEnabled()) {
            openSelectedConversation();
        } else if (newConversationButton && newConversationButton->isVisible()
                   && newConversationButton->isEnabled()) {
            createConversation();
        }
        return;
    }

    handledExistingConversation = false;

    const auto selection = itemList()->selectedItems();
    if (!selection.isEmpty()) {
        QListWidgetItem* firstItem = selection.first();
        if (firstItem) {
            const QString channelId = firstItem->data(ExistingConversationRole).toString();
            if (!channelId.isEmpty()) {
                handledExistingConversation = true;
                if (profileAccount) profileAccount->navigation().openChannel(channelId);
                QDialog::accept();
                return;
            }
        }
    }

    const BackendUser* user = UserListDialog::getSelectedUser();
    if (user) {
        if (BackendChannel* channel = backend.getStorage().getDirectChannelByUserId(user->id)) {
            handledExistingConversation = true;
            if (profileAccount) profileAccount->navigation().openChannel(channel->id);
        }
    }
    QDialog::accept();
}

void UserSearchDialog::showUsers()
{
    if (!discovery.active()) return;

    const QSignalBlocker selectionBlocker(itemList());
    const auto* previous = itemList()->currentItem();
    const auto* previousUser = previous ? previous->data(Qt::UserRole).value<BackendUser*>() : nullptr;
    const QString selectedUserId = previousUser ? previousUser->id : QString();
    const QString selectedConversation =
        !preferredConversationId.isEmpty()
            ? preferredConversationId
            : conversationIdForRow(itemList()->currentRow());

    const auto projection = discovery.project(selectedParticipantIds, disabledUserIds);
    std::set<UserListEntry> entries;
    QHash<QString, QString> conversations;
    for (const auto& candidate : projection.users) {
        entries.emplace(candidate.user, candidate.disabled);
        if (!candidate.conversationId.isEmpty())
            conversations.insert(candidate.user->id, candidate.conversationId);
    }

    QStringList columns {tr("Full Name"), tr("Status")};
    if (mode == Mode::ChannelMembers) columns.append(tr("Channel membership"));
    create(cfg, entries, columns);

    // Give every person row an explicit participant identity. Existing DMs also
    // carry their channel id so the dynamic action area can distinguish "Open"
    // from "New conversation".
    for (int row = 0; row < itemList()->count(); ++row) {
        QListWidgetItem* item = itemList()->item(row);
        const BackendUser* user = item
            ? item->data(Qt::UserRole).value<BackendUser*>() : nullptr;
        if (!item || !user) {
            continue;
        }

#ifdef MATTERLEAST_HAS_DIRECTORY
        if (auto* directory = ActiveDirectory::get(&backend)) {
            const auto local = directory->name(directory->loginFor(*user));
            if (!local.isEmpty()) item->setText(local);
        }
#endif
        if (mode == Mode::ChannelMembers) {
            const bool member = disabledUserIds.contains(user->id);
            item->setData(DirectoryMetaRole, member ? tr("Already in channel") : tr("Not in channel"));
            if (member) {
                item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
                item->setToolTip(tr("Already in channel"));
            }
        }
        item->setData(ParticipantIdsRole, QStringList {user->id});
        const auto id = conversations.value(user->id);
        if (!id.isEmpty()) item->setData(ExistingConversationRole, id);
    }

    for (const auto& group : projection.groups) {
        auto* nameItem = new QListWidgetItem(
            ChannelIcons::groupConversation(), group.displayName, itemList());
        nameItem->setData(ExistingConversationRole, group.id);
        nameItem->setData(ParticipantIdsRole, group.participants);
        nameItem->setData(DirectoryMetaRole, tr("Group conversation"));
    }

    setItemCountLabel(static_cast<uint32_t>(itemList()->count()));

    for (int row = 0; row < itemList()->count(); ++row) {
        const auto* item = itemList()->item(row);
        if (!(item->flags() & Qt::ItemIsSelectable)) continue;
        const auto* user = item->data(Qt::UserRole).value<BackendUser*>();
        if ((!selectedConversation.isEmpty() && conversationIdForRow(row) == selectedConversation)
            || (selectedConversation.isEmpty() && !selectedUserId.isEmpty() && user && user->id == selectedUserId)) {
            itemList()->setCurrentRow(row);
            break;
        }
    }
    preferredConversationId.clear();
    updateConversationActions();
}

QString UserSearchDialog::conversationIdForRow(int row) const
{
    const auto* list = itemList();
    if (!list || row < 0 || row >= list->count()) {
        return {};
    }
    const auto* item = list->item(row);
    return item ? item->data(ExistingConversationRole).toString() : QString();
}

QStringList UserSearchDialog::participantIdsForRow(int row) const
{
    const auto* list = itemList();
    if (!list || row < 0 || row >= list->count()) {
        return {};
    }
    const auto* item = list->item(row);
    return item ? item->data(ParticipantIdsRole).toStringList() : QStringList();
}

void UserSearchDialog::handleConversationDoubleClick(int row)
{
    if (!discovery.active()) return;
    if (mode == Mode::UserSelection || addingMembers || row < 0) {
        return;
    }

    QListWidgetItem* item = itemList()->item(row);
    if (!item || !(item->flags() & Qt::ItemIsSelectable)) {
        return;
    }

    const QString conversationId = conversationIdForRow(row);
    if (BackendUser* user = item->data(Qt::UserRole).value<BackendUser*>()) {
        addParticipants(QStringList {user->id}, conversationId);
        return;
    }

    BackendChannel* channel = conversationId.isEmpty()
        ? nullptr : backend.getStorage().getChannelById(conversationId);
    if (!channel || channel->type != BackendChannel::groupChannel) {
        return;
    }

    QPointer<UserSearchDialog> guard(this);
    discovery.ensureGroupParticipants(*channel, [guard, conversationId] {
        if (!guard || !guard->discovery.active()) {
            return;
        }
        BackendChannel* current =
            guard->backend.getStorage().getChannelById(conversationId);
        if (current) {
            guard->addParticipants(
                guard->discovery.participantIdsForChannel(*current), conversationId);
        }
    });
}

void UserSearchDialog::addParticipants(
    const QStringList& userIds,
    const QString& preferredId)
{
    if (!discovery.active()) return;
    const QString selfId = backend.getLoginUser().id;
    bool changed = false;
    for (const QString& userId : userIds) {
        if (userId.isEmpty() || userId == selfId
            || disabledUserIds.contains(userId)
            || selectedParticipantIds.contains(userId)) {
            continue;
        }
        selectedParticipantIds.insert(userId);
        changed = true;
    }

    if (!preferredId.isEmpty()) {
        preferredConversationId = preferredId;
    }
    if (!changed && preferredId.isEmpty()) {
        return;
    }

    rebuildParticipantChips();
    showUsers();
}

void UserSearchDialog::removeParticipant(const QString& userId)
{
    if (!discovery.active()) return;
    if (!selectedParticipantIds.remove(userId)) {
        return;
    }
    preferredConversationId.clear();
    rebuildParticipantChips();
    showUsers();
}

void UserSearchDialog::rebuildParticipantChips()
{
    if (!discovery.active()) return;
    if (!participantLayout) {
        return;
    }

    while (QLayoutItem* item = participantLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }

    auto* title = new QLabel(tr("Participants:"), participantHost);
    title->setObjectName(QStringLiteral("participantsLabel"));
    participantLayout->addWidget(title);

    struct NamedId {
        QString name;
        QString id;
    };
    QVector<NamedId> participants;
    participants.reserve(selectedParticipantIds.size());
    for (const QString& id : selectedParticipantIds) {
        const BackendUser* user = backend.getStorage().getUserById(id);
        participants.push_back(
            {user ? user->getDisplayName() : id, id});
    }
    std::sort(participants.begin(), participants.end(),
              [](const NamedId& lhs, const NamedId& rhs) {
        return lhs.name.compare(rhs.name, Qt::CaseInsensitive) < 0;
    });

    for (const NamedId& participant : std::as_const(participants)) {
        auto* chip = new QFrame(participantHost);
        chip->setFrameShape(QFrame::StyledPanel);
        chip->setObjectName(QStringLiteral("participantChip"));
        auto* chipLayout = new QHBoxLayout(chip);
        chipLayout->setContentsMargins(6, 1, 2, 1);
        chipLayout->setSpacing(2);

        auto* label = new QLabel(participant.name, chip);
        chipLayout->addWidget(label);

        auto* remove = new ThemeToolButton(chip);
        remove->setText(QStringLiteral("×"));
        remove->setAutoRaise(true);
        remove->setFixedSize(18, 18);
        remove->setToolTip(tr("Remove %1").arg(participant.name));
        remove->setAccessibleName(remove->toolTip());
        connect(remove, &QToolButton::clicked, this,
                [this, id = participant.id] { removeParticipant(id); });
        chipLayout->addWidget(remove);

        participantLayout->addWidget(chip);
    }
    if (auto* row = dynamic_cast<QHBoxLayout*>(participantLayout)) row->addStretch(1);
}

void UserSearchDialog::updateConversationActions()
{
    if (!discovery.active()) return;
    if (mode == Mode::ChannelMembers) {
        addMembersButton->setEnabled(!addingMembers
            && (!selectedParticipantIds.isEmpty() || getSelectedUser()));
        return;
    }
    if (mode != Mode::ConversationPicker
        || !openConversationButton || !newConversationButton) {
        return;
    }

    const int row = itemList()->currentRow();
    const QString conversationId = conversationIdForRow(row);
    const QStringList rowParticipants = participantIdsForRow(row);
    const auto* item = itemList()->item(row);
    const auto* user = item ? item->data(Qt::UserRole).value<BackendUser*>() : nullptr;
    const auto actions = UserDiscovery::actions(selectedParticipantIds, conversationId,
        rowParticipants, user ? user->id : QString());
    openConversationButton->setVisible(actions.open);
    openConversationButton->setEnabled(actions.open);
    newConversationButton->setVisible(actions.create);
    newConversationButton->setEnabled(actions.canCreate);
    newConversationButton->setToolTip(actions.tooMany
        ? tr("A group conversation can contain at most 8 people including you.") : QString());
}

void UserSearchDialog::openSelectedConversation()
{
    if (!discovery.active()) return;
    const QString channelId =
        conversationIdForRow(itemList()->currentRow());
    if (channelId.isEmpty()) {
        return;
    }

    if (!profileAccount || profileAccount->backend() != &backend) return;
    QPointer<UserSearchDialog> guard(this);
    profileAccount->navigation().openChannel(channelId);
    if (guard) guard->QDialog::accept();
}

void UserSearchDialog::createConversation()
{
    if (!discovery.active() || !profileAccount || profileAccount->backend() != &backend) return;
    QStringList userIds;
    if (!selectedParticipantIds.isEmpty()) {
        userIds = selectedParticipantIds.values();
    } else {
        QListWidgetItem* item =
            itemList()->currentItem();
        const BackendUser* user = item
            ? item->data(Qt::UserRole).value<BackendUser*>() : nullptr;
        if (user) {
            userIds.push_back(user->id);
        }
    }

    QPointer<UserSearchDialog> guard(this);
    discovery.createConversation(std::move(userIds), [guard](const QString& id) {
        if (!guard || !guard->discovery.active() || !guard->profileAccount
            || guard->profileAccount->backend() != &guard->backend) return;
        guard->profileAccount->navigation().openChannel(id);
        if (guard) guard->QDialog::accept();
    });
}

void UserSearchDialog::setAddingMembers(bool adding)
{
    addingMembers = adding;
    ui->filterLineEdit->setEnabled(!adding);
    itemList()->setEnabled(!adding);
    participantHost->setEnabled(!adding);
    updateConversationActions();
}

void UserSearchDialog::addSelectedChannelMembers()
{
    if (!discovery.active()) return;
    if (addingMembers || !memberChannel) return;
    if (selectedParticipantIds.isEmpty()) {
        if (const BackendUser* user = getSelectedUser()) {
            selectedParticipantIds.insert(user->id);
        }
    }
    QStringList userIds = selectedParticipantIds.values();
    userIds.sort();
    if (userIds.isEmpty()) return;
    discovery.cancelSearch();
    memberError->hide();
    rebuildParticipantChips();
    setAddingMembers(true);
    memberBatch = std::make_unique<QObject>();
    QPointer<UserSearchDialog> guard(this);
    backend.addChannelMembers(*memberChannel, std::move(userIds), *memberBatch,
        [guard](const QString& userId) {
            if (!guard || !guard->discovery.active()) return;
            // Successful additions are never sent again after a partial failure.
            guard->disabledUserIds.insert(userId);
            guard->selectedParticipantIds.remove(userId);
            guard->rebuildParticipantChips();
            guard->showUsers();
        },
        [guard](bool success, const QString& error) {
            if (!guard || !guard->discovery.active()) return;
            guard->memberBatch.reset();
            if (success) {
                guard->QDialog::accept();
                return;
            }
            guard->memberError->setText(error);
            guard->memberError->show();
            guard->setAddingMembers(false);
        });
}

} // namespace Mattermost
