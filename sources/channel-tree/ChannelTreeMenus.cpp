#include "ChannelTree.h"

#include <QAction>
#include <QMenu>
#include <QPointer>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "channel-tree-dialogs/TeamChannelsListDialog.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "channel-tree-dialogs/ViewTeamMembersListDialog.h"
#include "ui/ConversationActionsMenu.h"
#include "ui/IconUtils.h"

namespace Mattermost {

void ChannelTree::showConversationContextMenu(const SidebarTreeNode& row, const QPoint& globalPos)
{
    auto* session = backendForRow(&row);
    auto* account = session ? accountForId(accountIdForBackend(session)) : nullptr;
    if (!account || account->backend() != session)
        return;
    const auto root = row.data(SidebarItem::ThreadIdRole).toString();
    const QString channelId = row.data(root.isEmpty() ? SidebarItem::IdRole : SidebarItem::ChannelIdRole).toString();
    const auto* channel = account->storage()->getChannelById(channelId);
    if (!channel)
        return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("conversationActionsMenu"));
    ConversationActionsMenu::populate(menu, *account, channelId,
        teamContextFor(*channel, row.data(ItemTeamIdRole).toString()), this, root);
    if (root.isEmpty() && threadMode_ && channel != account->storage()->sidebarPersonalChannel() && !account->inlineThreads(channelId)) {
        const bool disabled = threadTreeDisabled(account->id(), channelId);
        auto* action = new QAction(disabled ? tr("Enable thread tree") : tr("Disable thread tree"), &menu);
        action->setObjectName(QStringLiteral("toggleThreadTree"));
        IconUtils::setMenuActionIcon(*action, QStringLiteral(":/icons/thread-tree"));
        menu.insertAction(menu.findChild<QAction*>("threadMode"), action);
        connect(action, &QAction::triggered, this, [this, id = account->id(), channelId, disabled] {
            setThreadTreeEnabled(id, channelId, disabled);
        });
    }
    menu.exec(globalPos);
}

void ChannelTree::showTeamContextMenu(const SidebarTreeNode& row, const QPoint& globalPos)
{
    auto* session = backendForRow(&row);
    const QPointer<Account> account(session ? accountForId(accountIdForBackend(session)) : nullptr);
    const QString teamId = row.data(ItemTeamIdRole).toString();
    if (!account || account->backend() != session || !account->storage()->getTeamById(teamId))
        return;
    const QPointer<Backend> sessionGuard(session);
    const QPointer<ChannelTree> view(this);
    const auto activeSession = [account, sessionGuard, view]() -> Backend* {
        return account && sessionGuard && view && account->backend() == sessionGuard.data()
            ? sessionGuard.data() : nullptr;
    };
    const auto activeTeam = [activeSession, teamId]() -> BackendTeam* {
        auto* backend = activeSession();
        return backend ? backend->getStorage().getTeamById(teamId) : nullptr;
    };

    // Menu callbacks resolve semantic identity again, not a potentially removed row.
    QMenu menu;
    menu.addAction("View Team Members", [activeSession, activeTeam, account, view] {
        if (auto* team = activeTeam()) {
            auto* dialog = new ViewTeamMembersListDialog(*activeSession(), *team, view.data(), account.data());
            dialog->show();
        }
    });
    menu.addAction("Start conversation", [activeSession, account, view] {
        if (activeSession())
            UserSearchDialog::showConversationPicker(*account, view.data());
    });
    menu.addAction("Add user to the team", [activeSession, activeTeam, account, view] {
        auto* team = activeTeam();
        auto* backend = activeSession();
        if (!team || !backend)
            return;
        FilterListDialogConfig config {
            "Add user to team - Mattermost",
            "Search for a user to add to the '" + team->display_name + "' team:",
            "Search users by name:",
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
            ""
        };
        UserSearchOptions options;
        options.notInTeamId = team->id;
        auto* dialog = new UserSearchDialog(*backend, config, options, {}, view.data(),
                                             UserSearchDialog::Mode::UserSelection, account.data());
        const QPointer<BackendTeam> teamGuard(team);
        QObject::connect(dialog, &UserSearchDialog::accepted, dialog,
            [activeSession, teamGuard, dialog] {
                if (auto* live = activeSession(); live && teamGuard)
                    if (const auto* user = dialog->getSelectedUser())
                        live->addUserToTeam(*teamGuard, user->id);
            });
        dialog->show();
    });
    menu.addAction("View Public Channels", [activeTeam, account, view] {
        if (auto* team = activeTeam())
            TeamChannelsListDialog::showForTeam(*account, *team, view.data());
    });
    menu.exec(globalPos);
}

} // namespace Mattermost
