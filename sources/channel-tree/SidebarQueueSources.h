#pragma once

#include <functional>

#include "SidebarChannelSources.h"
#include "UnreadProjectionPolicy.h"
#include "backend/FollowingModel.h"

namespace Mattermost {

class Account;
class Backend;
class BackendUser;

// Queue-specific policy over the common account/session/profile subscriptions.
class SidebarQueueSources final : public QObject
{
public:
    using Accounts = QMap<QString, Account*>;
    using UserChanged = std::function<void(const QString&, const BackendUser&)>;

    struct Row {
        QString accountId;
        FollowingModel::Entry entry;
        bool attention = true;
        bool prioritized = false;
        QString key() const { return SidebarQueueSources::key(accountId, entryKey(entry)); }
    };
    struct Projection {
        QVector<Row> rows;
        uint32_t count = 0;
        bool attentionMode = false;
        uint32_t attentionCount = 0;
        bool moreDirect = false;
    };

    SidebarQueueSources(QObject* parent, SidebarTreeModel& model,
                        std::function<void()> changed, UserChanged userChanged,
                        std::function<void()> previewEmojiChanged = {});

    static UnreadViewFilters loadUnreadFilters();
    static void saveUnreadFilters(const UnreadViewFilters& filters);

    static QString key(const QString& accountId, const QString& destination);
    static QString entryKey(const FollowingModel::Entry& entry);
    Projection projectAttention(const QString& retainedAccountId,
                                const FollowingModel::Entry* retainedEntry,
                                bool includeRows = true) const;
    Projection projectUnread(const UnreadViewFilters& filters, const QString& retainedAccountId,
                              const FollowingModel::Entry* retainedEntry,
                              bool includeRows = true, int extraDirect = 0) const;
    void reconcile(const Projection& projection);
    Account* account(const QString& id) const { return sources_.account(id); }
    Backend* backend(const QString& id) const { return sources_.backend(id); }
    Accounts accounts() const;
    void setAccounts(const Accounts& accounts);
    void refreshThreads();
    bool markingRead() const { return markingRead_; }
    void markAllRead(const UnreadViewFilters& filters, std::function<void(bool)> completed);

private:
    SidebarChannelSources sources_;
    SidebarTreeModel& model_;
    std::function<void()> changed_;
    bool markingRead_ = false;
};

} // namespace Mattermost
