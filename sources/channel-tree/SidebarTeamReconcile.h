#pragma once

#include <functional>
#include <optional>

#include "SidebarTeamProjection.h"
#include "SidebarTreeModel.h"

namespace Mattermost {

// Semantic row data only. The caller reads the canonical account state;
// neither the model nor its rows retain Storage, transport or view pointers.
struct SidebarUserData {
    QString id;
    QString presence;
    QString customStatusName;
    QString customStatusText;
};

struct SidebarChannelData {
    QString label;
    int type = 0;
    SidebarUserData user;
    bool muted = false;
    bool unread = false;
    bool mentioned = false;
    qulonglong unreadMentions = 0;
};

// Update the same semantic roles for newly reconciled and live channel rows.
void applySidebarUserData(SidebarTreeNode& row, const SidebarUserData& data);
void applySidebarChannelData(SidebarTreeNode& row, const SidebarChannelData& data);
SidebarTreeNode* sidebarPersonalRow(SidebarTreeNode& team);
SidebarTreeNode* sidebarDraftsRow(SidebarTreeNode& team);

struct SidebarTeamReconcileInput {
    QHash<int, QString> destinationLabels;
    QString personalChannelId;
    int personalChannelType = 0;
    SidebarUserData personalUser;
    int draftCount = 0;
    QVector<QPair<QString, QString>> savedSearches; // Stable local ID, label.
    std::function<std::optional<SidebarChannelData>(const QString&)> channel;
    std::function<bool(const SidebarTreeNode&, bool)> categoryCollapsed;
};

struct SidebarTeamReconcileResult {
    QVector<SidebarTreeNode*> created;
    QVector<SidebarTreeNode*> searchVisibilityChanged;
};

// Insert a fully initialized occurrence. Shared with direct programmatic
// materialization and the merged conversations branch.
SidebarTreeNode* insertSidebarChannel(SidebarTreeNode& parent, const QString& accountId,
                                      const QString& teamId, const QString& channelId,
                                      const SidebarChannelData& data, int position = -1);

// Update only the single-account Direct Messages category outside search.
// Pass IDs from the team projection so Favorites remain excluded.
void reconcileSidebarDirectCategory(SidebarTreeNode& category, const QStringList& channelIds,
                                    const SidebarTeamReconcileInput& input);

// Incrementally reconcile the actual model, never a parallel tree.
SidebarTeamReconcileResult reconcileSidebarTeam(
    SidebarTreeNode& team, const SidebarTeamState& state,
    const SidebarTeamProjection& projection, const SidebarTeamReconcileInput& input);

struct SidebarMergedConversation {
    QString accountId;
    QString channelId;
    quint64 recentAt = 0;
    SidebarChannelData data;
};

// The shared branch is ordered across accounts, not by a server category.
// Input contains only admitted conversations, including any retained current DM.
SidebarTeamReconcileResult reconcileSidebarMergedConversations(
    SidebarTreeNode& root, QVector<SidebarMergedConversation> desired, bool alphabetical);

struct SidebarAccountRoots {
    SidebarTreeNode* sharedConversations = nullptr;
    QVector<SidebarTreeNode*> created;
    QVector<SidebarTreeNode*> teams;
};

SidebarTreeNode* sidebarAccountRoot(SidebarTreeModel& model, const QString& accountId);
void updateSidebarAccountLabels(SidebarTreeModel& model, const QHash<QString, QString>& labels);
void attachSidebarTeamToAccountRoot(SidebarTreeModel& model, SidebarTreeNode& team);
// Return the canonical team occurrence and whether it was newly inserted.
QPair<SidebarTreeNode*, bool> ensureSidebarTeam(SidebarTreeModel& model, const QString& accountId,
                                               const QString& teamId, const QString& label);

// Reparent existing team occurrences without a model reset. Only the
// presentation grouping nodes are created/retired on a View change.
SidebarAccountRoots reconcileSidebarAccountRoots(
    SidebarTreeModel& model, const QStringList& accountIds,
    const QHash<QString, QString>& labels, const QString& sharedLabel);

} // namespace Mattermost
