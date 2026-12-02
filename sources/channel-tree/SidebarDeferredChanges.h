#pragma once

#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QPair>
#include <utility>

namespace Mattermost {

// Coalesced account-qualified intents, never row or session pointers.
// A frontend controls when structural changes are safe to apply.
struct SidebarDeferredChanges {
    using ScopedId = QPair<QString, QString>;
    QSet<QString> accountSnapshots;
    QMap<ScopedId, bool> teamReconciles; // whether to publish teamSidebarPopulated
    QSet<ScopedId> teamRefreshes;
    QSet<ScopedId> channelLeaves;
    QList<ScopedId> channelOpens;
    bool mergedRefresh = false;

    void reconcileTeam(const ScopedId& id, bool notify = false)
    {
        teamReconciles[id] = teamReconciles.value(id) || notify;
    }

    void openChannel(const ScopedId& id)
    {
        // Repeated requests move to the end; replay navigation in intent order.
        channelOpens.removeAll(id);
        channelOpens.append(id);
    }

    SidebarDeferredChanges take() { return std::exchange(*this, SidebarDeferredChanges{}); }

    void discardAccount(const QString& id)
    {
        accountSnapshots.remove(id);
        for (const auto& key : teamReconciles.keys())
            if (key.first == id) teamReconciles.remove(key);
        for (auto it = teamRefreshes.begin(); it != teamRefreshes.end();) {
            if ((*it).first == id)
                it = teamRefreshes.erase(it);
            else
                ++it;
        }
        for (auto it = channelLeaves.begin(); it != channelLeaves.end();) {
            if ((*it).first == id)
                it = channelLeaves.erase(it);
            else
                ++it;
        }
        for (auto it = channelOpens.begin(); it != channelOpens.end();) {
            if ((*it).first == id)
                it = channelOpens.erase(it);
            else
                ++it;
        }
    }
};

} // namespace Mattermost
