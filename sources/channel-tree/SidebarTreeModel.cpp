#include "SidebarTreeModel.h"
#include "SidebarItem.h"

namespace Mattermost {

SidebarTreeNode::~SidebarTreeNode()
{
    if (_parent)
        _parent->takeChild(_parent->indexOfChild(this));
    setModelRecursively(nullptr);
    while (!_children.isEmpty()) {
        auto* child = _children.takeLast();
        child->_parent = nullptr;
        delete child;
    }
}

SidebarTreeNode* SidebarTreeNode::parentNode() const
{
    return _parent && (!_model || _parent != _model->rootNode()) ? _parent : nullptr;
}

SidebarTreeNode* SidebarTreeNode::childNode(int row) const
{
    return row >= 0 && row < _children.size() ? _children.at(row) : nullptr;
}

int SidebarTreeNode::indexOfChild(const SidebarTreeNode* node) const
{
    return _children.indexOf(const_cast<SidebarTreeNode*>(node));
}

QVariant SidebarTreeNode::data(int role) const
{
    return _roles.value(role == Qt::EditRole ? Qt::DisplayRole : role);
}

void SidebarTreeNode::setData(int role, const QVariant& value)
{
    if (role == Qt::EditRole)
        role = Qt::DisplayRole;
    if (_roles.value(role) == value)
        return;
    const bool identity = role == SidebarItem::KindRole || role == SidebarItem::IdRole
        || role == SidebarItem::AccountIdRole;
    if (_model && identity)
        _model->unindexNode(this);
    if (value.isValid())
        _roles.insert(role, value);
    else
        _roles.remove(role);
    if (_model && identity)
        _model->indexNode(this);
    notifyChanged(role);
}

void SidebarTreeNode::setFlags(Qt::ItemFlags flags)
{
    if (_flags == flags)
        return;
    _flags = flags;
    notifyChanged(-1);
}

void SidebarTreeNode::notifyChanged(int role)
{
    if (!_model)
        return;
    const auto index = _model->indexForNode(this);
    if (index.isValid()) {
        const QVector<int> roles = role < 0 ? QVector<int>{}
            : role == Qt::DisplayRole ? QVector<int>{Qt::DisplayRole, Qt::EditRole}
                                      : QVector<int>{role};
        emit _model->dataChanged(index, index, roles);
    }
}

void SidebarTreeNode::setModelRecursively(SidebarTreeModel* model)
{
    if (_model == model)
        return;
    if (_model)
        _model->unindexNode(this);
    _model = model;
    if (_model)
        _model->indexNode(this);
    for (auto* child : _children)
        child->setModelRecursively(model);
}

bool SidebarTreeNode::insertChild(int row, SidebarTreeNode* node)
{
    if (!node || (node->_model && node->_model != _model))
        return false;
    for (const auto* ancestor = this; ancestor; ancestor = ancestor->_parent)
        if (ancestor == node)
            return false;
    const bool sameParent = node->_parent == this;
    const int last = childCount() - (sameParent ? 1 : 0);
    row = qBound(0, row, last);
    const int oldRow = node->_parent ? node->_parent->indexOfChild(node) : -1;
    if (sameParent && oldRow == row)
        return true;

    if (_model && node->_model == _model) {
        auto* oldParent = node->_parent;
        if (!oldParent || oldRow < 0)
            return false;
        const int destinationChild = sameParent && oldRow < row ? row + 1 : row;
        if (!_model->beginMoveRows(_model->indexForNode(oldParent), oldRow, oldRow,
                                   _model->indexForNode(this), destinationChild))
            return false;
        oldParent->_children.removeAt(oldRow);
        _children.insert(row, node);
        node->_parent = this;
        _model->endMoveRows();
        return true;
    }

    if (node->_parent)
        node->_parent->takeChild(oldRow);
    if (_model)
        _model->beginInsertRows(_model->indexForNode(this), row, row);
    _children.insert(row, node);
    node->_parent = this;
    node->setModelRecursively(_model);
    if (_model)
        _model->endInsertRows();
    return true;
}

void SidebarTreeNode::appendChildren(const QVector<SidebarTreeNode*>& nodes)
{
    if (nodes.isEmpty()) return;
    if (_model)
        _model->beginInsertRows(_model->indexForNode(this), childCount(), childCount() + int(nodes.size()) - 1);
    for (auto* child : nodes) {
        Q_ASSERT(child && !child->_parent && !child->_model && child != this);
        _children.append(child);
        child->_parent = this;
        child->setModelRecursively(_model);
    }
    if (_model) _model->endInsertRows();
}

void SidebarTreeNode::truncateChildren(int count)
{
    if (count < 0 || count >= childCount()) return;
    if (_model) _model->beginRemoveRows(_model->indexForNode(this), count, childCount() - 1);
    while (childCount() > count) {
        auto* child = _children.takeLast();
        child->_parent = nullptr;
        delete child;
    }
    if (_model) _model->endRemoveRows();
}

SidebarTreeNode* SidebarTreeNode::takeChild(int row)
{
    if (row < 0 || row >= childCount())
        return nullptr;
    if (_model)
        _model->beginRemoveRows(_model->indexForNode(this), row, row);
    auto* result = _children.takeAt(row);
    result->_parent = nullptr;
    result->setModelRecursively(nullptr);
    if (_model)
        _model->endRemoveRows();
    return result;
}

SidebarTreeModel::SidebarTreeModel(QObject* parent)
    : QAbstractItemModel(parent)
{
    _root._model = this;
}

SidebarTreeModel::~SidebarTreeModel()
{
    _root.setModelRecursively(nullptr);
}

void SidebarTreeModel::indexNode(SidebarTreeNode* node)
{
    if (node == &_root)
        return;
    const ScopedId key{node->data(SidebarItem::AccountIdRole).toString(),
                       node->data(SidebarItem::IdRole).toString()};
    if (key.second.isEmpty())
        return;
    switch (node->data(SidebarItem::KindRole).toInt()) {
    case SidebarItem::Channel:
        _channelRows[key].append(node);
        break;
    case SidebarItem::Team:
        _teamRows.insert(key, node);
        break;
    default:
        break;
    }
}

void SidebarTreeModel::unindexNode(SidebarTreeNode* node)
{
    const ScopedId key{node->data(SidebarItem::AccountIdRole).toString(),
                       node->data(SidebarItem::IdRole).toString()};
    switch (node->data(SidebarItem::KindRole).toInt()) {
    case SidebarItem::Channel: {
        auto it = _channelRows.find(key);
        if (it != _channelRows.end()) {
            it->removeAll(node);
            if (it->isEmpty())
                _channelRows.erase(it);
        }
        break;
    }
    case SidebarItem::Team:
        if (_teamRows.value(key) == node)
            _teamRows.remove(key);
        break;
    default:
        break;
    }
}

void SidebarTreeModel::setChannelRole(const ScopedId& id, int role, const QVariant& value)
{
    // Identity mutations are intentionally not broadcast across occurrences.
    if (role == SidebarItem::KindRole || role == SidebarItem::IdRole
        || role == SidebarItem::AccountIdRole)
        return;
    for (auto* row : _channelRows.value(id))
        row->setData(role, value);
}

SidebarTreeNode* SidebarTreeModel::node(const QModelIndex& index) const
{
    return index.isValid() && index.model() == this && index.column() == 0
        ? static_cast<SidebarTreeNode*>(index.internalPointer()) : nullptr;
}

QModelIndex SidebarTreeModel::indexForNode(const SidebarTreeNode* node) const
{
    if (!node || node == &_root || node->_model != this || !node->_parent)
        return {};
    const int row = node->_parent->indexOfChild(node);
    return row >= 0 ? createIndex(row, 0, const_cast<SidebarTreeNode*>(node)) : QModelIndex();
}

QModelIndex SidebarTreeModel::index(int row, int column, const QModelIndex& parent) const
{
    if (column != 0 || row < 0)
        return {};
    const auto* parentNode = parent.isValid() ? node(parent) : &_root;
    auto* child = parentNode ? parentNode->childNode(row) : nullptr;
    return child ? createIndex(row, column, child) : QModelIndex();
}

QModelIndex SidebarTreeModel::parent(const QModelIndex& index) const
{
    const auto* child = node(index);
    return child ? indexForNode(child->_parent) : QModelIndex();
}

int SidebarTreeModel::rowCount(const QModelIndex& parent) const
{
    const auto* parentNode = parent.isValid() ? node(parent) : &_root;
    return parentNode ? parentNode->childCount() : 0;
}

QVariant SidebarTreeModel::data(const QModelIndex& index, int role) const
{
    const auto* item = node(index);
    return item ? item->data(role) : QVariant();
}

bool SidebarTreeModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    auto* item = node(index);
    if (!item)
        return false;
    item->setData(role, value);
    return true;
}

Qt::ItemFlags SidebarTreeModel::flags(const QModelIndex& index) const
{
    const auto* item = node(index);
    if (!item) return Qt::NoItemFlags;
    if (SidebarItem::isCategory(item->data(SidebarItem::KindRole).toInt()))
        return item->flags() & ~Qt::ItemIsSelectable;
    return item->flags();
}

QHash<int, QByteArray> SidebarTreeModel::roleNames() const
{
    auto names = QAbstractItemModel::roleNames();
    names.insert(SidebarItem::KindRole, "kind");
    names.insert(SidebarItem::IdRole, "id");
    names.insert(SidebarItem::AccountIdRole, "accountId");
    names.insert(SidebarItem::TeamIdRole, "teamId");
    names.insert(SidebarItem::ChannelIdRole, "channelId");
    names.insert(SidebarItem::ThreadIdRole, "threadId");
    names.insert(SidebarItem::DestinationRole, "destination");
    names.insert(SidebarItem::MutedRole, "muted");
    names.insert(SidebarItem::UnreadRole, "unread");
    names.insert(SidebarItem::MentionedRole, "mentioned");
    names.insert(SidebarItem::PresenceRole, "presence");
    names.insert(SidebarItem::ChannelTypeRole, "channelType");
    names.insert(SidebarItem::ConversationSearchExcludedRole, "searchExcluded");
    names.insert(SidebarItem::CategoryCollapsedRole, "categoryCollapsed");
    names.insert(SidebarItem::UrgentRole, "urgent");
    names.insert(SidebarItem::UserIdRole, "userId");
    names.insert(SidebarItem::CustomStatusNameRole, "customStatusName");
    names.insert(SidebarItem::CustomStatusTextRole, "customStatusText");
    names.insert(SidebarItem::CategoryTypeRole, "categoryType");
    names.insert(SidebarItem::QueueDividerRole, "queueDivider");
    names.insert(SidebarItem::DraftCountRole, "draftCount");
    names.insert(SidebarItem::CategoryActionRole, "categoryAction");
    names.insert(SidebarItem::CategoryMenuRole, "categoryMenu");
    return names;
}

} // namespace Mattermost
