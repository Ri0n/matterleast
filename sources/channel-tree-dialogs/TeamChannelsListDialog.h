/**
 * @file TeamChannelsListDialog.h
 * @brief Lazily loaded public-channel directory for one Mattermost team.
 */

#pragma once
#include <QPointer>

#include "FilterListDialog.h"
#include "backend/PublicChannelDirectory.h"

namespace Mattermost {

class BackendTeam;
class Account;
class LongListWidget;

class TeamChannelsListDialog final : public FilterListDialog
{
public:
    TeamChannelsListDialog(Backend& backend,
                           const FilterListDialogConfig& cfg,
                           BackendTeam& team,
                           QWidget* parent, Account* account = nullptr);

    static void showForTeam(Backend& backend, BackendTeam& team, QWidget* parent, Account* account = nullptr);

    void addContextMenuActions(QMenu& menu, const QVariant& selectedItemData) override;
    void setItemCountLabel(uint32_t count) override;

private:
    void setupVirtualList(const FilterListDialogConfig& cfg);
    QWidget* createChannelRow(int index);
    void activateChannel(BackendChannel* channel);
    void openCreateChannelDialog();
    void showChannelContextMenu(BackendChannel* channel, const QPoint& globalPos);
    void updateCountLabel();

    Backend& backend;
    QPointer<Account> account_;
    BackendTeam& team;
    PublicChannelDirectory directory;
    LongListWidget* channelList = nullptr;
};

} // namespace Mattermost
