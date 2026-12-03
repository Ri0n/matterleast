#pragma once

#include <QSet>
#include <QMap>

#include "SidebarTreeModel.h"

namespace Mattermost {

// Reconcile the actual flat model incrementally. Row identity and persistent
// indexes survive reordering; no widget or selection state is needed here.
class SidebarQueueRows
{
public:
    static constexpr int KeyRole = Qt::UserRole + 100;

    SidebarQueueRows(SidebarTreeModel& model, const QSet<QString>& desired)
        : root_(*model.rootNode())
    {
        for (int i = root_.childCount() - 1; i >= 0; --i) {
            auto* row = root_.childNode(i);
            const QString key = row->data(KeyRole).toString();
            if (!desired.contains(key) || rows_.contains(key))
                delete root_.takeChild(i);
            else
                rows_.insert(key, row);
        }
    }

    template<typename Initialize>
    SidebarTreeNode* place(const QString& key, int index, Initialize initialize)
    {
        auto* row = rows_.value(key);
        if (!row) {
            row = new SidebarTreeNode;
            row->setData(KeyRole, key);
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            rows_.insert(key, row);
        }
        // New occurrences are fully scoped and populated before rowsInserted.
        initialize(*row);
        root_.insertChild(index, row);
        return row;
    }

private:
    SidebarTreeNode& root_;
    QMap<QString, SidebarTreeNode*> rows_;
};

} // namespace Mattermost
