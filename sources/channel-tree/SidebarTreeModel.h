#pragma once

#include <QAbstractItemModel>
#include <QHash>
#include <QMap>
#include <QPair>
#include <QList>
#include <QVector>

namespace Mattermost {

class SidebarTreeModel;

// One owned occurrence in the sidebar hierarchy. The account's Storage and
// ConversationsManager remain authoritative; this node only stores model
// roles and tree topology. There are no Widget or QtGui dependencies here.
class SidebarTreeNode final
{
public:
    SidebarTreeNode() = default;
    ~SidebarTreeNode();
    Q_DISABLE_COPY(SidebarTreeNode)

    SidebarTreeModel* ownerModel() const { return _model; }
    SidebarTreeNode* parentNode() const;
    int childCount() const { return _children.size(); }
    SidebarTreeNode* childNode(int row) const;
    int indexOfChild(const SidebarTreeNode* node) const;
    QVariant data(int role) const;
    void setData(int role, const QVariant& value);
    QString text() const { return data(Qt::DisplayRole).toString(); }
    void setText(const QString& text) { setData(Qt::DisplayRole, text); }
    Qt::ItemFlags flags() const { return _flags; }
    void setFlags(Qt::ItemFlags flags);

    // Insert a detached occurrence, or move an existing occurrence in this
    // tree. 'row' is the FINAL position, not Qt's destinationChild.
    bool insertChild(int row, SidebarTreeNode* node);
    bool addChild(SidebarTreeNode* node) { return insertChild(childCount(), node); }
    SidebarTreeNode* appendChild()
    {
        auto* child = new SidebarTreeNode;
        addChild(child);
        return child;
    }
    // Transfers ownership of the detached subtree to the caller.
    SidebarTreeNode* takeChild(int row);
    // Takes ownership of detached children, publishing one contiguous change.
    void appendChildren(const QVector<SidebarTreeNode*>& nodes);
    void truncateChildren(int count);

private:
    friend class SidebarTreeModel;
    void setModelRecursively(SidebarTreeModel* model);
    void notifyChanged(int role);

    SidebarTreeModel* _model = nullptr;
    SidebarTreeNode* _parent = nullptr;
    QVector<SidebarTreeNode*> _children;
    QHash<int, QVariant> _roles;
    Qt::ItemFlags _flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable
        | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled
        | Qt::ItemIsUserCheckable;
};

class SidebarTreeModel final : public QAbstractItemModel
{
public:
    using ScopedId = QPair<QString, QString>;
    using ChannelRows = QMap<ScopedId, QList<SidebarTreeNode*>>;
    using TeamRows = QMap<ScopedId, SidebarTreeNode*>;
    explicit SidebarTreeModel(QObject* parent = nullptr);
    ~SidebarTreeModel() override;

    QModelIndex index(int row, int column,
                      const QModelIndex& parent = {}) const override;
    QModelIndex parent(const QModelIndex& index) const override;
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& = {}) const override { return 1; }
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex& index, const QVariant& value,
                 int role = Qt::EditRole) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    Qt::DropActions supportedDragActions() const override { return Qt::MoveAction; }
    QHash<int, QByteArray> roleNames() const override;

    SidebarTreeNode* rootNode() { return &_root; }
    const SidebarTreeNode* rootNode() const { return &_root; }
    SidebarTreeNode* node(const QModelIndex& index) const;
    QModelIndex indexForNode(const SidebarTreeNode* node) const;

    // Derived indexes of live occurrences, maintained by topology and identity
    // changes. Frontends must never register or unregister rows manually.
    const ChannelRows& channelRows() const { return _channelRows; }
    const TeamRows& teamRows() const { return _teamRows; }
    void setChannelRole(const ScopedId& id, int role, const QVariant& value);

private:
    friend class SidebarTreeNode;
    void indexNode(SidebarTreeNode* node);
    void unindexNode(SidebarTreeNode* node);
    ChannelRows _channelRows;
    TeamRows _teamRows;
    SidebarTreeNode _root;
};

} // namespace Mattermost
