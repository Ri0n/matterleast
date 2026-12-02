#pragma once

#include <QSet>
#include <QHash>
#include <QPersistentModelIndex>
#include <QPair>
#include <QStyledItemDelegate>

namespace Mattermost {

class ChannelItemDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    explicit ChannelItemDelegate(QObject* parent = nullptr);

    // Desktop-only, per-view transient state. The shared model never stores
    // pixel extents, animation progress or pointer hover.
    struct DragGeometry {
        int before = 0;
        int after = 0;
        qreal collapse = 0;
    };
    DragGeometry dragGeometry(const QModelIndex& index) const;
    void setDragGap(const QModelIndex& index, int before, int after);
    void setDragCollapse(const QModelIndex& index, qreal progress);
    void clearDragGeometry();
    bool setCategoryHover(const QModelIndex& index, bool add, bool menu);

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override;
    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model,
                     const QStyleOptionViewItem& option,
                     const QModelIndex& index) override;

signals:
    void categoryActionRequested(const QString& accountId, const QString& teamId,
                                 const QString& categoryId);
    void categoryMenuRequested(const QString& accountId, const QString& teamId,
                               const QString& categoryId);

protected:
    void initStyleOption(QStyleOptionViewItem* option,
                         const QModelIndex& index) const override;

private:
    void updateDragGeometry(const QModelIndex& index, const DragGeometry& geometry);
    QHash<QPersistentModelIndex, DragGeometry> dragGeometry_;
    QPersistentModelIndex hoverIndex_;
    bool addHovered_ = false;
    bool menuHovered_ = false;
    mutable QSet<QPair<QString, QString>> requestedGroupChannels;
};

} // namespace Mattermost
