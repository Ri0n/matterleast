#pragma once

#include <QFont>
#include <QIcon>
#include <QTreeView>

#include "SidebarTreeModel.h"

namespace Mattermost {

class SidebarTreeView : public QTreeView
{
    Q_OBJECT
public:
    explicit SidebarTreeView(QWidget* parent = nullptr);
    ~SidebarTreeView() override;

    SidebarTreeModel* sidebarModel() const { return _model; }
    SidebarTreeNode* appendNode() { return _model->rootNode()->appendChild(); }
    bool isNodeExpanded(const SidebarTreeNode* node) const;
    void setNodeExpanded(const SidebarTreeNode* node, bool expanded);
    bool isNodeHidden(const SidebarTreeNode* node) const;
    void setNodeHidden(const SidebarTreeNode* node, bool hidden);
    bool isNodeSelected(const SidebarTreeNode* node) const;
    // Flat Attention/Unread projections retain their local search filter as
    // rows are inserted, moved or renamed. Channels uses its own team policy.
    void setFlatTextFilter(const QString& term);
    static bool highlightTarget(const QModelIndex& index, bool includeCategories = true);
    QModelIndex visibleTarget(bool includeCategories, const QModelIndex& after = {}) const;
    void moveHighlight(int direction = 0);
    void clearHighlight();
    QModelIndex highlightedIndex() const;
    bool highlighted(const QModelIndex& index) const { return highlight_ == index; }
    int topLevelItemCount() const { return _model->rootNode()->childCount(); }
    SidebarTreeNode* topLevelItem(int row) const;
    int indexOfTopLevelItem(const SidebarTreeNode* row) const;
    void addTopLevelItem(SidebarTreeNode* row) { insertTopLevelItem(topLevelItemCount(), row); }
    void insertTopLevelItem(int index, SidebarTreeNode* row);
    SidebarTreeNode* takeTopLevelItem(int index);
    QModelIndex indexFromItem(const SidebarTreeNode* row, int column = 0) const;
    SidebarTreeNode* itemFromIndex(const QModelIndex& index) const;
    SidebarTreeNode* itemAt(const QPoint& pos) const { return itemFromIndex(indexAt(pos)); }
    QRect visualItemRect(const SidebarTreeNode* row) const { return visualRect(indexFromItem(row)); }
    SidebarTreeNode* currentItem() const { return itemFromIndex(currentIndex()); }
    QList<SidebarTreeNode*> selectedItems() const;
    void setCurrentItem(SidebarTreeNode* row, int column = 0,
                        QItemSelectionModel::SelectionFlags command = QItemSelectionModel::ClearAndSelect);
    void scrollToItem(SidebarTreeNode* row, ScrollHint hint = EnsureVisible)
    { scrollTo(indexFromItem(row), hint); }
    QList<SidebarTreeNode*> allItems() const;

signals:
    void currentItemChanged(SidebarTreeNode* current, SidebarTreeNode* previous);
    void itemExpanded(SidebarTreeNode* row);
    void itemCollapsed(SidebarTreeNode* row);

protected:
    void setHighlight(const QModelIndex& index);
    void focusInEvent(QFocusEvent* event) override;
    void currentChanged(const QModelIndex& current, const QModelIndex& previous) override;

private:
    void applyFlatTextFilter(int first, int last);
    SidebarTreeModel* _model;
    QPersistentModelIndex highlight_;
    QString _flatTextFilter;
};

} // namespace Mattermost
