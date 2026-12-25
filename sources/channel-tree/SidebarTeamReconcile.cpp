#include "SidebarTeamReconcile.h"
#include "SidebarItem.h"
#include "VirtualDestinationBlock.h"

#include <QPair>

#include <algorithm>
#include <utility>

namespace Mattermost {
namespace {

QString categoryDisplayName(const SidebarCategory& category)
{
    if (!category.displayName.isEmpty()) {
        return category.displayName;
    }
    if (category.type == QStringLiteral("favorites")) {
        return QStringLiteral("Favorites");
    }
    if (category.type == QStringLiteral("channels")) {
        return QStringLiteral("Channels");
    }
    if (category.type == QStringLiteral("direct_messages")) {
        return QStringLiteral("Direct Messages");
    }
    return QStringLiteral("Category");
}

SidebarTreeNode* findChannelChild(SidebarTreeNode* category, const QString& channelId)
{
    if (!category) {
        return nullptr;
    }
    if (const auto* model = category->ownerModel()) {
        const auto account = category->data(SidebarItem::AccountIdRole).toString();
        for (auto* row : model->channelRows().value({account, channelId}))
            if (row->parentNode() == category)
                return row;
        return nullptr;
    }
    for (int i = 0; i < category->childCount(); ++i) {
        SidebarTreeNode* row = category->childNode(i);
        if (row && row->data(SidebarItem::KindRole).toInt() == SidebarItem::Channel
            && row->data(SidebarItem::IdRole).toString() == channelId) {
            return row;
        }
    }
    return nullptr;
}

SidebarTreeNode* findVirtualChild(SidebarTreeNode* parent, int destination)
{
    if (!parent) {
        return nullptr;
    }
    for (int i = 0; i < parent->childCount(); ++i) {
        SidebarTreeNode* row = parent->childNode(i);
        if (row && row->data(SidebarItem::KindRole).toInt() == SidebarItem::VirtualDestination
            && row->data(SidebarItem::DestinationRole).toInt() == destination) {
            return row;
        }
    }
    return nullptr;
}

void moveChild(SidebarTreeNode& parent, SidebarTreeNode* child, int index)
{
    if (!child || child->parentNode() != &parent) {
        return;
    }
    const int current = parent.indexOfChild(child);
    if (current < 0 || current == index) {
        return;
    }
    parent.insertChild(index, child);
}

using MovableChannels = QMap<QString, QList<SidebarTreeNode*>>;

int placeCategoryChannels(SidebarTreeNode& category, const QStringList& channelIds,
                          const SidebarTeamReconcileInput& input, SidebarTeamReconcileResult* result = nullptr,
                          MovableChannels* movableChannels = nullptr, const QSet<QString>* matches = nullptr)
{
    const QString accountId = category.data(SidebarItem::AccountIdRole).toString();
    const QString teamId = category.data(SidebarItem::TeamIdRole).toString();
    int rowIndex = 0;
    for (const QString& channelId : channelIds) {
        const auto channel = input.channel ? input.channel(channelId) : std::nullopt;
        if (!channel)
            continue;

        // Usually the row is already in place. Apply changed roles without
        // searching the model or requesting a move for an unchanged row.
        auto* row = category.childNode(rowIndex);
        if (!row || row->data(SidebarItem::KindRole).toInt() != SidebarItem::Channel
            || row->data(SidebarItem::IdRole).toString() != channelId)
            row = findChannelChild(&category, channelId);
        if (!row && movableChannels) {
            auto& candidates = (*movableChannels)[channelId];
            while (!candidates.isEmpty() && !row) {
                SidebarTreeNode* candidate = candidates.takeFirst();
                if (!candidate || !candidate->parentNode())
                    continue;
                if (candidate->parentNode()->indexOfChild(candidate) >= 0) {
                    category.insertChild(rowIndex, candidate);
                    row = candidate;
                }
            }
        }
        if (!row) {
            row = insertSidebarChannel(category, accountId, teamId, channelId, *channel, rowIndex);
            if (result)
                result->created.push_back(row);
        } else {
            applySidebarChannelData(*row, *channel);
        }
        if (category.childNode(rowIndex) != row)
            moveChild(category, row, rowIndex);
        ++rowIndex;
        const bool excluded = matches && !matches->contains(channelId);
        if (result && (row->data(SidebarItem::ConversationSearchExcludedRole).toBool() != excluded || excluded))
            result->searchVisibilityChanged.push_back(row);
        row->setData(SidebarItem::ConversationSearchExcludedRole, excluded);
    }
    return rowIndex;
}

void removeSurplusRows(SidebarTreeNode& category, int desiredRows)
{
    while (category.childCount() > desiredRows)
        delete category.takeChild(desiredRows);
}

QString destinationId(int destination)
{
    switch (destination) {
    case SidebarItem::PersonalDestination: return QStringLiteral("virtual:personal");
    case SidebarItem::SavedDestination: return QStringLiteral("virtual:saved");
    case SidebarItem::DraftsDestination: return QStringLiteral("virtual:drafts");
    case SidebarItem::RecentMentionsDestination: return QStringLiteral("virtual:recent-mentions");
    default: return {};
    }
}

} // namespace

void applySidebarUserData(SidebarTreeNode& row, const SidebarUserData& data)
{
    row.setData(SidebarItem::UserIdRole, data.id);
    row.setData(SidebarItem::PresenceRole, data.presence);
    row.setData(SidebarItem::CustomStatusNameRole, data.customStatusName);
    row.setData(SidebarItem::CustomStatusTextRole, data.customStatusText);
}

void applySidebarChannelData(SidebarTreeNode& row, const SidebarChannelData& data)
{
    row.setText(data.label);
    row.setData(SidebarItem::ChannelTypeRole, data.type);
    applySidebarUserData(row, data.user);
    row.setData(SidebarItem::MutedRole, data.muted);
    row.setData(SidebarItem::UnreadRole, data.unread);
    row.setData(SidebarItem::MentionedRole, data.mentioned);
    row.setData(SidebarItem::UnreadMentionCountRole, data.unreadMentions);
}

SidebarTreeNode* sidebarPersonalRow(SidebarTreeNode& team)
{
    return findVirtualChild(&team, SidebarItem::PersonalDestination);
}

SidebarTreeNode* sidebarDraftsRow(SidebarTreeNode& team)
{
    return findVirtualChild(&team, SidebarItem::DraftsDestination);
}

SidebarTreeNode* insertSidebarChannel(SidebarTreeNode& parent, const QString& accountId,
                                      const QString& teamId, const QString& channelId,
                                      const SidebarChannelData& data, int position)
{
    auto* row = new SidebarTreeNode;
    row->setData(SidebarItem::KindRole, SidebarItem::Channel);
    row->setData(SidebarItem::IdRole, channelId);
    row->setData(SidebarItem::ChannelIdRole, channelId);
    row->setData(SidebarItem::ConversationSearchExcludedRole, false);
    row->setData(SidebarItem::AccountIdRole, accountId);
    row->setData(SidebarItem::TeamIdRole, teamId);
    row->setFlags((row->flags() | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
    applySidebarChannelData(*row, data);
    parent.insertChild(position < 0 ? parent.childCount() : position, row);
    return row;
}

void reconcileSidebarDirectCategory(SidebarTreeNode& category, const QStringList& channelIds,
                                    const SidebarTeamReconcileInput& input)
{
    const QSet<QString> wanted(channelIds.cbegin(), channelIds.cend());
    for (int i = category.childCount() - 1; i >= 0; --i)
        if (!wanted.contains(category.childNode(i)->data(SidebarItem::IdRole).toString()))
            delete category.takeChild(i);
    const int desiredRows = placeCategoryChannels(category, channelIds, input);
    removeSurplusRows(category, desiredRows);
}

SidebarTeamReconcileResult reconcileSidebarTeam(
    SidebarTreeNode& teamItem, const SidebarTeamState& state,
    const SidebarTeamProjection& projection, const SidebarTeamReconcileInput& input)
{
    SidebarTeamReconcileResult result;
    const QString accountId = teamItem.data(SidebarItem::AccountIdRole).toString();
    const QString teamId = teamItem.data(SidebarItem::TeamIdRole).toString();
    // Virtual destinations are a local presentation block, not Mattermost
    // categories. Keep exactly one stable row for each destination directly
    // under the team and ahead of every server-owned category.
    for (int childIndex = teamItem.childCount() - 1; childIndex >= 0; --childIndex) {
        SidebarTreeNode* row = teamItem.childNode(childIndex);
        if (!row || row->data(SidebarItem::KindRole).toInt() != SidebarItem::VirtualDestination) {
            continue;
        }
        if (!VirtualDestinationBlock::contains(
                row->data(SidebarItem::DestinationRole).toInt())) {
            delete teamItem.takeChild(childIndex);
        }
    }

    int destinationIndex = 0;
    for (const int destination : VirtualDestinationBlock::Destinations) {
        SidebarTreeNode* row = findVirtualChild(&teamItem, destination);
        const bool created = !row;
        if (created) {
            row = new SidebarTreeNode;
            row->setData(SidebarItem::KindRole, SidebarItem::VirtualDestination);
            row->setData(SidebarItem::IdRole, destinationId(destination));
            row->setData(SidebarItem::AccountIdRole, accountId);
            row->setData(SidebarItem::TeamIdRole, teamId);
            row->setData(SidebarItem::DestinationRole, destination);
            row->setFlags(row->flags()
                & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
        }
        row->setText(input.destinationLabels.value(destination));
        if (destination == SidebarItem::DraftsDestination)
            row->setData(SidebarItem::DraftCountRole, input.draftCount);
        if (destination == SidebarItem::PersonalDestination) {
            row->setData(SidebarItem::ChannelTypeRole, input.personalChannelType);
            row->setData(SidebarItem::ChannelIdRole, input.personalChannelId);
            applySidebarUserData(*row, input.personalUser);
        }
        if (created) {
            teamItem.addChild(row);
            result.created.push_back(row);
        }

        // Defensive de-duplication keeps reconciliation idempotent even after a
        // partially applied older implementation or a malformed local tree.
        for (int i = teamItem.childCount() - 1; i >= 0; --i) {
            SidebarTreeNode* candidate = teamItem.childNode(i);
            if (candidate == row || !candidate
                || candidate->data(SidebarItem::KindRole).toInt()
                    != SidebarItem::VirtualDestination
                || candidate->data(SidebarItem::DestinationRole).toInt()
                    != destination) {
                continue;
            }
            delete teamItem.takeChild(i);
        }
        moveChild(teamItem, row, destinationIndex++);
    }

    QMap<QString, SidebarTreeNode*> categories;
    for (int i = 0; i < teamItem.childCount(); ++i) {
        SidebarTreeNode* category = teamItem.childNode(i);
        if (!category || category->data(SidebarItem::KindRole).toInt() != SidebarItem::Category) {
            continue;
        }
        categories.insert(category->data(SidebarItem::IdRole).toString(), category);
    }

    // Rows which no longer belong to their current category are reusable. Keep
    // them alive so a server-side move preserves the occurrence and model index.
    MovableChannels movableChannels;
    for (auto it = categories.cbegin(); it != categories.cend(); ++it) {
        QSet<QString> desired;
        const QStringList desiredIds = projection.channelIds.value(it.key());
        for (const QString& id : desiredIds) {
            desired.insert(id);
        }
        SidebarTreeNode* category = it.value();
        for (int row = 0; category && row < category->childCount(); ++row) {
            SidebarTreeNode* child = category->childNode(row);
            if (!child || child->data(SidebarItem::KindRole).toInt() != SidebarItem::Channel) {
                continue;
            }
            const QString channelId = child->data(SidebarItem::IdRole).toString();
            if (!desired.contains(channelId)) {
                movableChannels[channelId].push_back(child);
            }
        }
    }

    struct ActiveCategory {
        SidebarTreeNode* item = nullptr;
        const SidebarCategory* category = nullptr;
        int desiredRows = 0;
    };
    QVector<ActiveCategory> active;

    const int categoryStart = destinationIndex;
    int categoryIndex = 0;
    for (const QString& categoryId : projection.categoryOrder) {
        const SidebarCategory* category = state.category(categoryId);
        if (!category)
            continue;

        SidebarTreeNode* categoryItem = categories.value(categoryId, nullptr);
        if (!categoryItem) {
            categoryItem = new SidebarTreeNode;
            categoryItem->setData(SidebarItem::KindRole, SidebarItem::Category);
            categoryItem->setData(SidebarItem::IdRole, categoryId);
            categoryItem->setData(SidebarItem::AccountIdRole, accountId);
            categoryItem->setData(SidebarItem::TeamIdRole, teamId);
            categoryItem->setText(categoryDisplayName(*category));
            categoryItem->setFlags((categoryItem->flags() | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled)
                                   & ~Qt::ItemIsEditable);
            teamItem.insertChild(categoryStart + categoryIndex, categoryItem);
            result.created.push_back(categoryItem);
            categories.insert(categoryId, categoryItem);
        }

        const int desiredIndex = categoryStart + categoryIndex;
        const int currentIndex = teamItem.indexOfChild(categoryItem);
        if (currentIndex >= 0 && currentIndex != desiredIndex) {
            teamItem.insertChild(desiredIndex, categoryItem);
        }
        categoryItem->setText(categoryDisplayName(*category));
        categoryItem->setData(SidebarItem::TeamIdRole, teamId);
        // Expose the category kind and action capabilities, not their desktop
        // button geometry; any frontend can choose how to present them.
        categoryItem->setData(SidebarItem::CategoryTypeRole, category->type);
        const bool quickAdd = category->type == QLatin1String("channels")
            || category->type == QLatin1String("direct_messages");
        categoryItem->setData(SidebarItem::CategoryActionRole, quickAdd);
        categoryItem->setData(SidebarItem::CategoryMenuRole, true);
        categoryItem->setData(SidebarItem::MutedRole, category->muted);
        categoryItem->setData(SidebarItem::CategoryCollapsedRole, input.categoryCollapsed
            ? input.categoryCollapsed(*categoryItem, category->collapsed) : category->collapsed);

        active.push_back(ActiveCategory {categoryItem, category, 0});
        ++categoryIndex;
    }

    // Retire vanished occurrences before ordering survivors. Moving every
    // sibling past a removed row would give the proxy a layout change per
    // sibling. Preserve candidates needed for actual cross-category moves.
    if (!movableChannels.isEmpty()) {
        QSet<QString> needed;
        for (const auto& entry : active) {
            const auto ids = projection.channelIds.value(entry.category->id);
            for (const auto& id : ids)
                if (movableChannels.contains(id) && !findChannelChild(entry.item, id))
                    needed.insert(id);
        }
        for (auto it = movableChannels.begin(); it != movableChannels.end(); ) {
            if (needed.contains(it.key())) {
                ++it;
                continue;
            }
            qDeleteAll(it.value());
            it = movableChannels.erase(it);
        }
    }

    for (ActiveCategory& entry : active) {
        SidebarTreeNode* categoryItem = entry.item;
        const auto matches = projection.searchMatches.constFind(entry.category->id);
        int rowIndex = placeCategoryChannels(*categoryItem, projection.channelIds.value(entry.category->id),
                                             input, &result, &movableChannels,
                                             matches == projection.searchMatches.cend() ? nullptr : &matches.value());
        if (entry.category->type == QLatin1String("favorites")) {
            for (const auto& search : input.savedSearches) {
                SidebarTreeNode* row = nullptr;
                for (int i = rowIndex; i < categoryItem->childCount(); ++i) {
                    auto* candidate = categoryItem->childNode(i);
                    if (candidate->data(SidebarItem::KindRole).toInt() == SidebarItem::VirtualDestination
                        && candidate->data(SidebarItem::DestinationRole).toInt() == SidebarItem::SavedSearchDestination
                        && candidate->data(SidebarItem::IdRole).toString() == search.first) {
                        row = candidate;
                        break;
                    }
                }
                if (!row) {
                    row = new SidebarTreeNode;
                    row->setData(SidebarItem::KindRole, SidebarItem::VirtualDestination);
                    row->setData(SidebarItem::DestinationRole, SidebarItem::SavedSearchDestination);
                    row->setData(SidebarItem::IdRole, search.first);
                    row->setData(SidebarItem::AccountIdRole, accountId);
                    row->setData(SidebarItem::TeamIdRole, teamId);
                    row->setFlags(row->flags()
                        & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
                    categoryItem->insertChild(rowIndex, row);
                    result.created.push_back(row);
                }
                row->setText(search.second);
                moveChild(*categoryItem, row, rowIndex++);
            }
        }
        entry.desiredRows = rowIndex;
    }

    for (const ActiveCategory& entry : active)
        removeSurplusRows(*entry.item, entry.desiredRows);

    // Active categories now occupy the exact range after the fixed local block.
    // Anything trailing that range is stale server state and must not be allowed
    // to consume or reorder the local destinations.
    const int firstStaleIndex = categoryStart + static_cast<int>(active.size());
    while (teamItem.childCount() > firstStaleIndex) {
        delete teamItem.takeChild(firstStaleIndex);
    }

    return result;
}

SidebarTeamReconcileResult reconcileSidebarMergedConversations(
    SidebarTreeNode& root, QVector<SidebarMergedConversation> desired, bool alphabetical)
{
    using Key = QPair<QString, QString>;
    std::sort(desired.begin(), desired.end(),
              [alphabetical](const auto& lhs, const auto& rhs) {
        if (!alphabetical && lhs.recentAt != rhs.recentAt)
            return lhs.recentAt > rhs.recentAt;
        const int names = QString::compare(lhs.data.label, rhs.data.label, Qt::CaseInsensitive);
        if (names != 0)
            return names < 0;
        return Key{lhs.accountId, lhs.channelId} < Key{rhs.accountId, rhs.channelId};
    });

    SidebarTeamReconcileResult result;
    QMap<Key, SidebarTreeNode*> retained;
    QSet<Key> wanted;
    for (const auto& entry : std::as_const(desired))
        wanted.insert({entry.accountId, entry.channelId});
    for (int i = root.childCount() - 1; i >= 0; --i) {
        auto* row = root.childNode(i);
        const Key key{row->data(SidebarItem::AccountIdRole).toString(),
                      row->data(SidebarItem::IdRole).toString()};
        if (wanted.contains(key))
            retained.insert(key, row);
        else
            delete root.takeChild(i);
    }
    int position = 0;
    for (const auto& entry : std::as_const(desired)) {
        const Key key{entry.accountId, entry.channelId};
        if (!wanted.remove(key))
            continue;
        auto* row = retained.take(key);
        if (!row) {
            row = insertSidebarChannel(root, entry.accountId, {}, entry.channelId, entry.data, position);
            row->setFlags(row->flags() & ~Qt::ItemIsDragEnabled);
            result.created.push_back(row);
        } else {
            applySidebarChannelData(*row, entry.data);
        }
        if (root.childNode(position) != row)
            root.insertChild(position, row);
        ++position;
    }
    while (root.childCount() > position) {
        delete root.takeChild(position);
    }
    return result;
}

SidebarTreeNode* sidebarAccountRoot(SidebarTreeModel& model, const QString& accountId)
{
    auto* root = model.rootNode();
    for (int i = 0; i < root->childCount(); ++i) {
        auto* row = root->childNode(i);
        if (row->data(SidebarItem::KindRole).toInt() == SidebarItem::AccountRoot
            && row->data(SidebarItem::AccountIdRole).toString() == accountId)
            return row;
    }
    return nullptr;
}

void updateSidebarAccountLabels(SidebarTreeModel& model, const QHash<QString, QString>& labels)
{
    auto* root = model.rootNode();
    for (int i = 0; i < root->childCount(); ++i) {
        auto* row = root->childNode(i);
        if (row->data(SidebarItem::KindRole).toInt() == SidebarItem::AccountRoot) {
            const QString id = row->data(SidebarItem::AccountIdRole).toString();
            row->setText(labels.value(id, id));
        }
    }
}

void attachSidebarTeamToAccountRoot(SidebarTreeModel& model, SidebarTreeNode& team)
{
    if (team.data(SidebarItem::KindRole).toInt() != SidebarItem::Team)
        return;
    if (auto* root = sidebarAccountRoot(model, team.data(SidebarItem::AccountIdRole).toString()))
        if (team.parentNode() != root)
            root->addChild(&team);
}

QPair<SidebarTreeNode*, bool> ensureSidebarTeam(SidebarTreeModel& model, const QString& accountId,
                                               const QString& teamId, const QString& label)
{
    if (accountId.isEmpty() || teamId.isEmpty())
        return {nullptr, false};
    if (auto* row = model.teamRows().value({accountId, teamId})) {
        row->setText(label);
        attachSidebarTeamToAccountRoot(model, *row);
        return {row, false};
    }
    auto* row = new SidebarTreeNode;
    row->setData(SidebarItem::KindRole, SidebarItem::Team);
    row->setData(SidebarItem::AccountIdRole, accountId);
    row->setData(SidebarItem::IdRole, teamId);
    row->setData(SidebarItem::TeamIdRole, teamId);
    row->setText(label);
    row->setFlags(row->flags() & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
    auto* parent = sidebarAccountRoot(model, accountId);
    (parent ? parent : model.rootNode())->addChild(row);
    return {row, true};
}

SidebarAccountRoots reconcileSidebarAccountRoots(
    SidebarTreeModel& model, const QStringList& accountIds,
    const QHash<QString, QString>& labels, const QString& sharedLabel)
{
    SidebarAccountRoots result;
    auto* root = model.rootNode();
    QVector<SidebarTreeNode*> oldRoots;
    for (int i = 0; i < root->childCount(); ++i) {
        auto* row = root->childNode(i);
        const int kind = row->data(SidebarItem::KindRole).toInt();
        if (kind == SidebarItem::AccountRoot)
            oldRoots.push_back(row);
        else if (kind == SidebarItem::SharedConversations)
            result.sharedConversations = row;
    }
    // Iterate in model order to preserve relative ordering of each team's
    // occurrences when returning to a singleton View.
    for (auto* row : oldRoots) {
        while (row->childCount())
            root->addChild(row->childNode(0));
        delete root->takeChild(root->indexOfChild(row));
    }
    if (result.sharedConversations && accountIds.size() < 2) {
        auto* shared = result.sharedConversations;
        delete root->takeChild(root->indexOfChild(shared));
        result.sharedConversations = nullptr;
    }
    const auto createGroup = [&](int kind, const QString& label, const QString& accountId, int index) {
        auto* row = new SidebarTreeNode;
        row->setData(SidebarItem::KindRole, kind);
        if (!accountId.isEmpty()) {
            row->setData(SidebarItem::IdRole, accountId);
            row->setData(SidebarItem::AccountIdRole, accountId);
        }
        row->setText(label);
        row->setFlags(row->flags()
            & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
        root->insertChild(index, row);
        result.created.push_back(row);
        return row;
    };
    if (accountIds.size() > 1) {
        int index = 0;
        for (const QString& id : accountIds)
            createGroup(SidebarItem::AccountRoot, labels.value(id, id), id, index++);
    }
    for (int i = 0; i < root->childCount(); ++i) {
        auto* row = root->childNode(i);
        if (row->data(SidebarItem::KindRole).toInt() == SidebarItem::Team)
            result.teams.push_back(row);
    }
    for (auto* team : result.teams)
        attachSidebarTeamToAccountRoot(model, *team);
    if (accountIds.size() > 1 && !result.sharedConversations)
        result.sharedConversations = createGroup(SidebarItem::SharedConversations,
                                                 sharedLabel, {}, root->childCount());
    return result;
}

} // namespace Mattermost
