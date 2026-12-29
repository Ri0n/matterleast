#include "SidebarItem.h"
#include "SidebarTreeView.h"

#include <QSignalBlocker>

namespace Mattermost {

bool SidebarTreeView::isNodeExpanded(const SidebarTreeNode* node) const
{
    return isExpanded(indexFromItem(node));
}

void SidebarTreeView::setNodeExpanded(const SidebarTreeNode* node, bool expanded)
{
    const auto index = indexFromItem(node);
    if (index.isValid())
        setExpanded(index, expanded);
}

bool SidebarTreeView::isNodeHidden(const SidebarTreeNode* node) const
{
    const auto index = indexFromItem(node);
    return index.isValid() && isRowHidden(index.row(), index.parent());
}

void SidebarTreeView::setNodeHidden(const SidebarTreeNode* node, bool hidden)
{
    const auto index = indexFromItem(node);
    if (index.isValid() && isRowHidden(index.row(), index.parent()) != hidden)
        setRowHidden(index.row(), index.parent(), hidden);
}

bool SidebarTreeView::isNodeSelected(const SidebarTreeNode* node) const
{
    return selectionModel()->isSelected(indexFromItem(node));
}

SidebarTreeView::SidebarTreeView(QWidget* parent)
    : QTreeView(parent), _model(new SidebarTreeModel(this))
{
    setBackgroundRole(QPalette::Window);
    viewport()->setBackgroundRole(QPalette::Base);
    QTreeView::setModel(_model);
    connect(this, &QTreeView::pressed, this, &SidebarTreeView::clearHighlight);
    connect(this, &QTreeView::expanded, this, [this](const QModelIndex& index) {
        emit itemExpanded(itemFromIndex(index));
    });
    connect(this, &QTreeView::collapsed, this, [this](const QModelIndex& index) {
        emit itemCollapsed(itemFromIndex(index));
    });
    connect(_model, &QAbstractItemModel::rowsInserted, this,
        [this](const QModelIndex& parent, int first, int last) {
            if (!_flatTextFilter.isEmpty() && !parent.isValid())
                applyFlatTextFilter(first, last);
        });
    connect(_model, &QAbstractItemModel::rowsMoved, this,
        [this](const QModelIndex& sourceParent, int first, int last,
               const QModelIndex& destinationParent, int destinationRow) {
            if (_flatTextFilter.isEmpty() || destinationParent.isValid())
                return;
            // Hidden rows use persistent model indexes. Only the moved rows
            // need a fresh match, not the whole list after every row move.
            const int count = last - first + 1;
            const int start = !sourceParent.isValid() && destinationRow > last
                ? destinationRow - count : destinationRow;
            applyFlatTextFilter(start, start + count - 1);
        });
    connect(_model, &QAbstractItemModel::dataChanged, this,
        [this](const QModelIndex& first, const QModelIndex& last, const QVector<int>& roles) {
            if (!_flatTextFilter.isEmpty() && !first.parent().isValid()
                && (roles.isEmpty() || roles.contains(Qt::DisplayRole)))
                applyFlatTextFilter(first.row(), last.row());
        });
}

SidebarTreeView::~SidebarTreeView()
{
    blockSignals(true);
    QTreeView::setModel(nullptr);
}

void SidebarTreeView::setFlatTextFilter(const QString& term)
{
    if (_flatTextFilter == term)
        return;
    _flatTextFilter = term;
    applyFlatTextFilter(0, topLevelItemCount() - 1);
}

void SidebarTreeView::applyFlatTextFilter(int first, int last)
{
    const QSignalBlocker guard(this);
    for (int i = first; i <= last; ++i) {
        const auto* row = topLevelItem(i);
        if (!row)
            continue;
        const bool hidden = !_flatTextFilter.isEmpty()
            && !row->text().contains(_flatTextFilter, Qt::CaseInsensitive);
        if (isRowHidden(i, QModelIndex()) != hidden)
            setRowHidden(i, QModelIndex(), hidden);
    }
}

SidebarTreeNode* SidebarTreeView::topLevelItem(int row) const
{
    return _model->rootNode()->childNode(row);
}

int SidebarTreeView::indexOfTopLevelItem(const SidebarTreeNode* row) const
{
    return _model->rootNode()->indexOfChild(row);
}

void SidebarTreeView::insertTopLevelItem(int index, SidebarTreeNode* row)
{
    _model->rootNode()->insertChild(index, row);
}

SidebarTreeNode* SidebarTreeView::takeTopLevelItem(int index)
{
    return _model->rootNode()->takeChild(index);
}

QModelIndex SidebarTreeView::indexFromItem(const SidebarTreeNode* row, int column) const
{
    return column == 0 ? _model->indexForNode(row) : QModelIndex();
}

SidebarTreeNode* SidebarTreeView::itemFromIndex(const QModelIndex& index) const
{
    return _model->node(index);
}

QList<SidebarTreeNode*> SidebarTreeView::selectedItems() const
{
    QList<SidebarTreeNode*> result;
    for (const auto& index : selectionModel()->selectedRows())
        if (auto* row = itemFromIndex(index))
            result.append(row);
    return result;
}

void SidebarTreeView::setCurrentItem(SidebarTreeNode* row, int column,
                                     QItemSelectionModel::SelectionFlags command)
{
    selectionModel()->setCurrentIndex(indexFromItem(row, column), command);
}

QList<SidebarTreeNode*> SidebarTreeView::allItems() const
{
    QList<SidebarTreeNode*> result;
    for (int i = 0; i < topLevelItemCount(); ++i)
        result.append(topLevelItem(i));
    // Only used for selection recovery; no duplicate persistent index.
    for (int i = 0; i < result.size(); ++i) {
        auto* item = result.at(i);
        for (int j = 0; j < item->childCount(); ++j)
            result.append(item->childNode(j));
    }
    return result;
}

bool SidebarTreeView::highlightTarget(const QModelIndex& index, bool includeCategories)
{
    const int kind = index.data(SidebarItem::KindRole).toInt();
    return kind == SidebarItem::Channel || kind == SidebarItem::Thread
        || (includeCategories && SidebarItem::isCategory(kind) && index.model()->hasChildren(index));
}

QModelIndex SidebarTreeView::highlightedIndex() const
{
    return highlightTarget(highlight_) && !visualRect(highlight_).isEmpty()
        ? QModelIndex(highlight_) : QModelIndex();
}

void SidebarTreeView::clearHighlight()
{
    if (!highlight_.isValid()) return;
    const auto rect = visualRect(highlight_);
    highlight_ = QModelIndex();
    viewport()->update(0, rect.y(), viewport()->width(), rect.height());
}

QModelIndex SidebarTreeView::visibleTarget(bool includeCategories, const QModelIndex& after) const
{
    auto row = after.isValid() ? indexBelow(after) : indexAt({viewport()->width() / 2, 0});
    for (; row.isValid() && visualRect(row).top() < viewport()->height(); row = indexBelow(row))
        if (highlightTarget(row, includeCategories)) return row;
    return {};
}

void SidebarTreeView::moveHighlight(int direction)
{
    auto index = highlightedIndex();
    if (!index.isValid()) index = currentIndex();
    if (direction && (!highlightTarget(index) || !viewport()->rect().intersects(visualRect(index)))) {
        index = visibleTarget(false);
        if (!index.isValid()) index = visibleTarget(true);
        if (direction < 0 && index.isValid()) {
            const bool categories = !highlightTarget(index, false);
            for (auto row = index; row.isValid(); row = visibleTarget(categories, row))
                index = row;
        }
    } else {
        const auto next = [this, direction](const QModelIndex& row) {
            return direction < 0 ? indexAbove(row) : indexBelow(row);
        };
        index = direction ? next(index) : QTreeView::moveCursor(MoveHome, Qt::NoModifier);
        // A fresh search starts on a conversation. Explicit steps also reach headers.
        while (index.isValid() && !highlightTarget(index, direction != 0)) index = next(index);
        if (direction && !index.isValid()) return;
    }
    setHighlight(index);
}

void SidebarTreeView::setHighlight(const QModelIndex& index)
{
    clearHighlight();
    if (!index.isValid()) return;
    highlight_ = index;
    scrollTo(index);
    const auto rect = visualRect(index);
    viewport()->update(0, rect.y(), viewport()->width(), rect.height());
}

void SidebarTreeView::focusInEvent(QFocusEvent* event)
{
    // Hiding a focused composer can give the sidebar focus mid-page switch.
    // Explicitly tell the view that an empty cursor is intentional. Otherwise
    // Qt can pick the first row and currentItemChanged opens it synchronously.
    if (!currentIndex().isValid())
        setCurrentIndex(QModelIndex());
    QTreeView::focusInEvent(event);
}

void SidebarTreeView::currentChanged(const QModelIndex& current, const QModelIndex& previous)
{
    QTreeView::currentChanged(current, previous);
    emit currentItemChanged(itemFromIndex(current), itemFromIndex(previous));
}

} // namespace Mattermost
