#pragma once

#include <QFont>
#include <QIcon>
#include <QTreeView>

#include "SidebarTreeModel.h"

namespace Mattermost {

class SidebarTreeView;

// Desktop presentation of a core model occurrence. This is the narrow
// migration boundary for the existing menu/icon code; topology and roles
// are stored only once, in SidebarTreeNode. Expansion/hidden/selection
// are QTreeView state, not semantic model roles.
class SidebarTreeRow : public SidebarTreeNode
{
public:
    SidebarTreeRow() = default;
    explicit SidebarTreeRow(SidebarTreeView* view, const QStringList& text = {});
    explicit SidebarTreeRow(SidebarTreeRow* parent, const QStringList& text = {});
    SidebarTreeRow* parent() const { return static_cast<SidebarTreeRow*>(parentNode()); }
    SidebarTreeRow* child(int row) const { return static_cast<SidebarTreeRow*>(childNode(row)); }
    SidebarTreeRow* takeChild(int row)
    { return static_cast<SidebarTreeRow*>(SidebarTreeNode::takeChild(row)); }
    void removeChild(SidebarTreeRow* item) { takeChild(indexOfChild(item)); }
    void addChild(SidebarTreeRow* item) { insertChild(childCount(), item); }

    QVariant data(int column, int role) const
    { return column == 0 ? SidebarTreeNode::data(role) : QVariant(); }
    void setData(int column, int role, const QVariant& value)
    { if (column == 0) SidebarTreeNode::setData(role, value); }
    QString text(int column) const { return data(column, Qt::DisplayRole).toString(); }
    void setText(int column, const QString& text) { setData(column, Qt::DisplayRole, text); }
    QFont font(int column) const { return data(column, Qt::FontRole).value<QFont>(); }
    void setFont(int column, const QFont& font) { setData(column, Qt::FontRole, font); }
    QIcon icon(int column) const { return data(column, Qt::DecorationRole).value<QIcon>(); }
    void setIcon(int column, const QIcon& icon) { setData(column, Qt::DecorationRole, icon); }
    void setToolTip(int column, const QString& tip) { setData(column, Qt::ToolTipRole, tip); }

    SidebarTreeView* treeView() const;
    bool isExpanded() const;
    void setExpanded(bool expanded);
    bool isHidden() const;
    void setHidden(bool hidden);
    bool isSelected() const;
};

// The old ChannelTree remains the desktop controller during migration. This
// view provides only the small single-column row operations its reconciliation
// still uses, backed by the real QAbstractItemModel (no QTreeWidget or proxy).
class SidebarTreeView : public QTreeView
{
    Q_OBJECT
public:
    explicit SidebarTreeView(QWidget* parent = nullptr);
    ~SidebarTreeView() override;

    SidebarTreeModel* sidebarModel() const { return _model; }
    int topLevelItemCount() const { return _model->rootNode()->childCount(); }
    SidebarTreeRow* topLevelItem(int row) const;
    int indexOfTopLevelItem(const SidebarTreeRow* row) const;
    void addTopLevelItem(SidebarTreeRow* row) { insertTopLevelItem(topLevelItemCount(), row); }
    void insertTopLevelItem(int index, SidebarTreeRow* row);
    SidebarTreeRow* takeTopLevelItem(int index);
    QModelIndex indexFromItem(const SidebarTreeRow* row, int column = 0) const;
    SidebarTreeRow* itemFromIndex(const QModelIndex& index) const;
    SidebarTreeRow* itemAt(const QPoint& pos) const { return itemFromIndex(indexAt(pos)); }
    QRect visualItemRect(const SidebarTreeRow* row) const { return visualRect(indexFromItem(row)); }
    SidebarTreeRow* currentItem() const { return itemFromIndex(currentIndex()); }
    QList<SidebarTreeRow*> selectedItems() const;
    void setCurrentItem(SidebarTreeRow* row, int column = 0,
                        QItemSelectionModel::SelectionFlags command = QItemSelectionModel::ClearAndSelect);
    void scrollToItem(SidebarTreeRow* row, ScrollHint hint = EnsureVisible)
    { scrollTo(indexFromItem(row), hint); }
    QList<SidebarTreeRow*> allItems() const;

signals:
    void currentItemChanged(SidebarTreeRow* current, SidebarTreeRow* previous);
    void itemExpanded(SidebarTreeRow* row);
    void itemCollapsed(SidebarTreeRow* row);

protected:
    void currentChanged(const QModelIndex& current, const QModelIndex& previous) override;

private:
    SidebarTreeModel* _model;
};

} // namespace Mattermost
