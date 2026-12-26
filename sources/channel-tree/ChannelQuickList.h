/**
 * @file ChannelQuickList.h
 * @brief Followed conversation queue used by the Following sidebar tab.
 */

#pragma once

#include <optional>

#include <QMap>
#include <QSet>
#include "SidebarTreeView.h"

#include "backend/FollowingModel.h"
#include "channel-tree/UnreadProjectionPolicy.h"
#include "channel-tree/SidebarQueueSources.h"

class QKeyEvent;
class QMouseEvent;
class QShowEvent;

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendUser;
class ChannelPageHost;

class ChannelQuickList : public SidebarTreeView
{
    Q_OBJECT
public:
    bool activateItem(SidebarTreeNode* item);
    bool openItemInTab(SidebarTreeNode* item);
    enum Mode {
        Following,
    };

    explicit ChannelQuickList(QWidget* parent = nullptr);

    void initialize(Account& account, Mode mode = Following);
    void setAccounts(const SidebarQueueSources::Accounts& accounts);
    void setPageHost(ChannelPageHost& host);
    void refresh();
    void refreshThreads();
    void resetHistory();
    void releaseSelectionRetention();
    void setUnreadFilters(const UnreadViewFilters& filters);
    void markAllRead(std::function<void(bool)> completed);
    uint32_t unreadCount() const { return lastUnreadCount_; }

signals:
    void unreadCountChanged(uint32_t count);
    void attentionCountChanged(uint32_t count);
    void conversationAttentionReactivated(const QString& channelId, Backend* source);
    void channelContextMenuRequested(const QString& channelId, const QPoint& globalPos, Backend* source);

protected:
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    const FollowingModel::Entry* retainedFor(const QString& accountId, const QString& channel, const QString& thread) const;
    void updateDirectUser(const QString& accountId, const BackendUser& user);
    SidebarQueueSources sources_;
    QPointer<ChannelPageHost> pageHost_;
    void queueHistoryPage();
    int extraDirect_ = 0;
    bool moreDirect_ = false;
    bool pageQueued_ = false;
    bool historyExpanded_ = false;
    bool refreshing_ = false;
    bool refreshDeferred_ = false;
    uint32_t lastUnreadCount_ = 0;
    uint32_t lastAttentionCount_ = 0;
    UnreadViewFilters unreadFilters_;

    QString retainedAccountId_;
    QString retainedKey_;
    QString lastActivatedKey_;
    std::optional<FollowingModel::Entry> retainedEntry_;
    // Only entries from Following may remain briefly after they are read.
    // Channels/Muted-only entries must not become "read Following" rows.
    bool retainedFromFollowing_ = false;
};

} // namespace Mattermost
