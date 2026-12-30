#pragma once

#include <functional>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>

#include "SidebarTeamReconcile.h"

namespace Mattermost {

class Account;
class AccountManager;
class Backend;
class BackendChannel;
class BackendTeam;
class BackendUser;
class ConversationsManager;

// Account-backed source for one Channels projection, independent of QWidget.
// Account-owned state survives transport replacement; session connections are
// disconnected synchronously on detach.
class SidebarChannelSources final : public QObject
{
    Q_OBJECT
public:
    explicit SidebarChannelSources(QObject* parent = nullptr);
    ~SidebarChannelSources() override;

    struct ThreadRow {
        QString id, author, text;
        quint64 time;
        int mentions;
        bool unread, active;
    };
    struct ThreadBranch {
        QVector<ThreadRow> rows;
        quint64 oldest = 0;
        bool unread = false, direct = false;
    };
    static ThreadBranch threadBranch(Account& account, const QString& channelId, quint64 since,
                                     bool includeRead, const QString& activeRoot, bool selected);
    void setThreadTreesEnabled(bool enabled);
    bool attach(Account& account, Backend& backend);
    // Queues watch the account even when no transport is admitted.
    bool watchAccount(Account& account);
    bool admitAccount(Account& account);
    Account* account(const QString& id) const;
    bool observeUser(const QString& id, BackendUser& user);
    void detach(const QString& id, bool retainAccount);
    bool contains(const QString& id) const { return _sources.contains(id); }
    QSet<QString> ids() const;
    Backend* backend(const QString& id) const;
    QString accountId(const Backend* backend) const;
    void observeTeam(const QString& id, BackendTeam& team);
    void forgetTeam(const QString& id, const QString& teamId);
    void observeChannel(const QString& id, BackendChannel& channel);
    QStringList observedUserIds(const QString& id) const;
    // Connect live semantic updates directly to the projection model.
    void bindUserData(SidebarTreeModel& model);
    void bindActivity(SidebarTreeModel& model);
    void refreshTeam(const QString& accountId, const QString& teamId);
    void refreshPersonalRows(SidebarTreeModel& model, const QString& accountId);
    void ensureGroupChannelDisplayName(const QString& accountId, const QString& channelId);
    static bool branchCollapsed(const AccountManager* manager, const SidebarTreeNode& row);
    static void saveBranchCollapsed(AccountManager* manager, SidebarTreeNode& row, bool collapsed);
    static SidebarUserData userData(const BackendUser* user);
    static SidebarChannelData channelData(const BackendChannel& channel,
                                          ConversationsManager& conversations);
    SidebarTeamReconcileResult reconcileTeam(
        const QString& accountId, SidebarTreeNode& team, const SidebarTeamState& state,
        bool merged, const BackendChannel* current,
        const QHash<int, QString>& destinationLabels, const AccountManager* manager = nullptr);
    void reconcileDirectCategories(const QString& accountId, SidebarTreeModel& model,
                                   const BackendChannel* current);
    SidebarTeamReconcileResult reconcileMerged(
        SidebarTreeNode& root, const QStringList& accountIds, bool alphabetical,
        const BackendChannel* current,
        const std::function<bool(const QString&, const QString&)>& alreadyShown = {});
    SidebarTreeNode* insertChannel(const QString& accountId, const QString& teamId,
                                   SidebarTreeNode& parent, BackendChannel& channel);

    QHash<QString, QSet<QString>> threadParents;
signals:
    void threadAuthorNamesChanged();
    void threadSnapshotReady(QString accountId);
    void threadProjectionChanged(QString accountId, QSet<QString> channels, bool history, bool failed);
    void accountRemoved(const QString& accountId);
    void sessionChanged(const QString& accountId);
    void followingChanged(const QString& accountId);
    void draftCountChanged(const QString& accountId, int count);
    void catalogReady(const QString& accountId);
    void directConversationsChanged(const QString& accountId);
    void conversationSearchChanged(const QString& accountId);
    void categoriesChanged(const QString& accountId, const QString& teamId);
    void channelMutedChanged(const QString& accountId, const QString& channelId, bool muted);
    void channelMentionedChanged(const QString& accountId, const QString& channelId, bool mentioned);
    void channelActivityChanged(const QString& accountId, const QString& channelId);
    void channelPostActivity(const QString& accountId, const QString& channelId);
    void channelActivityReset(const QString& accountId);
    void teamMembershipChanged(const QString& accountId, const QString& teamId);
    void teamLeft(const QString& accountId, const QString& teamId);
    void channelChanged(const QString& accountId, const QString& channelId);
    void channelLeft(const QString& accountId, const QString& channelId);
    void profileResolved(const QString& accountId, const QString& userId);
    void userPresenceChanged(const QString& accountId, const QString& userId);
    void userAvatarChanged(const QString& accountId, const QString& userId);
    void userCustomStatusChanged(const QString& accountId, const QString& userId);
    void customEmojiAdded(const QString& accountId, const QString& name);

private:
    struct Source {
        QPointer<Account> account;
        QPointer<Backend> backend;
        QObject* context = nullptr;
        QObject* sessionContext = nullptr;
        QObject* threadContext = nullptr;
        bool watched = false;
        QMap<QString, QPointer<BackendTeam>> teams;
        QSet<BackendChannel*> channels;
        QMap<QString, QPointer<BackendUser>> users;
    };
    bool threadTreesEnabled_ = false;
    void observeThreads(Source& source, bool enabled);
    void observeDirectUser(const QString& id, const BackendChannel& channel);
    void updateUserData(SidebarTreeModel& model, const QString& id, const QString& userId);
    QMap<QString, Source> _sources;
};

} // namespace Mattermost
