#pragma once

#include <functional>
#include <optional>

#include "SidebarTeamProjection.h"
#include "SidebarTreeModel.h"

namespace Mattermost {

// Semantic row data only. The caller reads the canonical account state;
// neither the model nor its rows retain Storage, transport or view pointers.
struct SidebarChannelData {
    QString label;
    int type = 0;
    QString presence;
    bool muted = false;
    bool unread = false;
    bool mentioned = false;
};

struct SidebarTeamReconcileInput {
    QHash<int, QString> destinationLabels;
    QString personalChannelId;
    int personalChannelType = 0;
    QString personalPresence;
    std::function<std::optional<SidebarChannelData>(const QString&)> channel;
};

struct SidebarTeamReconcileResult {
    QVector<SidebarTreeNode*> created;
    QVector<SidebarTreeNode*> typeChanged;
    QVector<SidebarTreeNode*> searchVisibilityChanged;
};

// Insert a fully initialized occurrence. Shared with direct programmatic
// materialization and the merged conversations branch.
SidebarTreeNode* insertSidebarChannel(SidebarTreeNode& parent, const QString& accountId,
                                      const QString& teamId, const QString& channelId,
                                      const SidebarChannelData& data);

// Incrementally reconcile the actual model, never a parallel tree. The optional
// retirement observer runs on a detached, still-live node before it is deleted;
// it lets a frontend forget presentation-specific indexes/subscriptions.
SidebarTeamReconcileResult reconcileSidebarTeam(
    SidebarTreeNode& team, const SidebarTeamState& state,
    const SidebarTeamProjection& projection, const SidebarTeamReconcileInput& input,
    const std::function<void(SidebarTreeNode&)>& retiring = {});

struct SidebarMergedConversation {
    QString accountId;
    QString channelId;
    quint64 recentAt = 0;
    SidebarChannelData data;
};

// The shared branch is ordered across accounts, not by a server category.
// Input contains only admitted conversations, including any retained current DM.
SidebarTeamReconcileResult reconcileSidebarMergedConversations(
    SidebarTreeNode& root, QVector<SidebarMergedConversation> desired, bool alphabetical,
    const std::function<void(SidebarTreeNode&)>& retiring = {});

struct SidebarAccountRoots {
    SidebarTreeNode* sharedConversations = nullptr;
    QVector<SidebarTreeNode*> created;
    QVector<SidebarTreeNode*> teams;
};

SidebarTreeNode* sidebarAccountRoot(SidebarTreeModel& model, const QString& accountId);
void updateSidebarAccountLabels(SidebarTreeModel& model, const QHash<QString, QString>& labels);
void attachSidebarTeamToAccountRoot(SidebarTreeModel& model, SidebarTreeNode& team);

// Reparent existing team occurrences without a model reset. Only the
// presentation grouping nodes are created/retired on a View change.
SidebarAccountRoots reconcileSidebarAccountRoots(
    SidebarTreeModel& model, const QStringList& accountIds,
    const QHash<QString, QString>& labels, const QString& sharedLabel,
    const std::function<void(SidebarTreeNode&)>& retiring = {});

} // namespace Mattermost
