#include "SidebarTreeView.h"

namespace Mattermost {

SidebarTreeRow::SidebarTreeRow(SidebarTreeView* view, const QStringList& text)
{
    if (!text.isEmpty())
        setText(0, text.first());
    if (view)
        view->addTopLevelItem(this);
}

SidebarTreeRow::SidebarTreeRow(SidebarTreeRow* parent, const QStringList& text)
{
    if (!text.isEmpty())
        setText(0, text.first());
    if (parent)
        parent->addChild(this);
}

SidebarTreeView* SidebarTreeRow::treeView() const
{
    return ownerModel() ? qobject_cast<SidebarTreeView*>(ownerModel()->QObject::parent()) : nullptr;
}

bool SidebarTreeRow::isExpanded() const
{
    auto* view = treeView();
    return view && view->isExpanded(view->indexFromItem(this));
}

void SidebarTreeRow::setExpanded(bool expanded)
{
    if (auto* view = treeView())
        view->setExpanded(view->indexFromItem(this), expanded);
}

bool SidebarTreeRow::isHidden() const
{
    if (auto* view = treeView()) {
        const auto index = view->indexFromItem(this);
        return index.isValid() && view->isRowHidden(index.row(), index.parent());
    }
    return false;
}

void SidebarTreeRow::setHidden(bool hidden)
{
    if (auto* view = treeView()) {
        const auto index = view->indexFromItem(this);
        if (index.isValid())
            view->setRowHidden(index.row(), index.parent(), hidden);
    }
}

bool SidebarTreeRow::isSelected() const
{
    auto* view = treeView();
    return view && view->selectionModel()->isSelected(view->indexFromItem(this));
}

SidebarTreeView::SidebarTreeView(QWidget* parent)
    : QTreeView(parent), _model(new SidebarTreeModel(this))
{
    QTreeView::setModel(_model);
    connect(this, &QTreeView::expanded, this, [this](const QModelIndex& index) {
        emit itemExpanded(itemFromIndex(index));
    });
    connect(this, &QTreeView::collapsed, this, [this](const QModelIndex& index) {
        emit itemCollapsed(itemFromIndex(index));
    });
}

SidebarTreeView::~SidebarTreeView()
{
    blockSignals(true);
    QTreeView::setModel(nullptr);
}

SidebarTreeRow* SidebarTreeView::topLevelItem(int row) const
{
    return static_cast<SidebarTreeRow*>(_model->rootNode()->childNode(row));
}

int SidebarTreeView::indexOfTopLevelItem(const SidebarTreeRow* row) const
{
    return _model->rootNode()->indexOfChild(row);
}

void SidebarTreeView::insertTopLevelItem(int index, SidebarTreeRow* row)
{
    _model->rootNode()->insertChild(index, row);
}

SidebarTreeRow* SidebarTreeView::takeTopLevelItem(int index)
{
    return static_cast<SidebarTreeRow*>(_model->rootNode()->takeChild(index));
}

QModelIndex SidebarTreeView::indexFromItem(const SidebarTreeRow* row, int column) const
{
    return column == 0 ? _model->indexForNode(row) : QModelIndex();
}

SidebarTreeRow* SidebarTreeView::itemFromIndex(const QModelIndex& index) const
{
    return static_cast<SidebarTreeRow*>(_model->node(index));
}

QList<SidebarTreeRow*> SidebarTreeView::selectedItems() const
{
    QList<SidebarTreeRow*> result;
    for (const auto& index : selectionModel()->selectedRows())
        if (auto* row = itemFromIndex(index))
            result.append(row);
    return result;
}

void SidebarTreeView::setCurrentItem(SidebarTreeRow* row, int column,
                                     QItemSelectionModel::SelectionFlags command)
{
    selectionModel()->setCurrentIndex(indexFromItem(row, column), command);
}

QList<SidebarTreeRow*> SidebarTreeView::allItems() const
{
    QList<SidebarTreeRow*> result;
    for (int i = 0; i < topLevelItemCount(); ++i)
        result.append(topLevelItem(i));
    // Only used for selection recovery; no duplicate persistent index.
    for (int i = 0; i < result.size(); ++i) {
        auto* item = result.at(i);
        for (int j = 0; j < item->childCount(); ++j)
            result.append(item->child(j));
    }
    return result;
}

void SidebarTreeView::currentChanged(const QModelIndex& current, const QModelIndex& previous)
{
    QTreeView::currentChanged(current, previous);
    emit currentItemChanged(itemFromIndex(current), itemFromIndex(previous));
}

} // namespace Mattermost
