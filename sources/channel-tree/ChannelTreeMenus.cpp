#include "ChannelTree.h"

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

namespace Mattermost {

void ChannelTree::showConversationContextMenu(const SidebarTreeRow& row, const QPoint& globalPos)
{
    auto* session = backendForRow(&row);
    auto* account = session ? accountForId(accountIdForBackend(session)) : nullptr;
    if (!account || account->backend() != session)
        return;
    const QString channelId = row.data(0, ItemIdRole).toString();
    const auto* channel = account->storage()->getChannelById(channelId);
    if (!channel)
        return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("conversationActionsMenu"));
    ConversationActionsMenu::populate(menu, *account, channelId,
        teamContextFor(*channel, row.data(0, ItemTeamIdRole).toString()), this);
    menu.exec(globalPos);
}

void ChannelTree::showTeamContextMenu(const SidebarTreeRow& row, const QPoint& globalPos)
{
    auto* session = backendForRow(&row);
    const QPointer<Account> account(session ? accountForId(accountIdForBackend(session)) : nullptr);
    const QString teamId = row.data(0, ItemTeamIdRole).toString();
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
        if (auto* backend = activeSession())
            UserSearchDialog::showConversationPicker(*backend, view.data(), account.data());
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
    menu.addAction("View Public Channels", [activeSession, activeTeam, view] {
        if (auto* team = activeTeam())
            TeamChannelsListDialog::showForTeam(*activeSession(), *team, view.data());
    });
    menu.exec(globalPos);
}

} // namespace Mattermost
