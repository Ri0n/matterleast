// SPDX-License-Identifier: MIT
#pragma once
#include "SidebarChannelSources.h"

namespace Mattermost {

// A short-lived binding to one frontend's model and its current account roots.
// The frontend controls refresh scheduling, expansion UI and queue subscriptions.
struct ChannelProjection {
    AccountManager& manager;
    SidebarTreeModel& model;
    SidebarChannelSources& sources;
    QStringList& ids;
    SidebarTreeNode*& shared;
    const QString& filter;

    QMap<QString, Account*> sync(bool enabled, const QString& directLabel);
    void reconcile(BackendChannel* current, const QHash<int, QString>& destinations);
    void merged(BackendChannel* current);
};

} // namespace Mattermost
