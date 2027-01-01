#pragma once
#include <functional>
#include <memory>

#include <QCache>
#include <QPixmap>
#include <QHash>
#include <QPersistentModelIndex>
#include <QStyledItemDelegate>
#include <QPointer>
#include "ui/HoverEmoji.h"

class QAbstractItemView;

namespace Mattermost {

class EmojiRegistry;

class ChannelItemDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    explicit ChannelItemDelegate(QObject* parent = nullptr, const char* compactKey = nullptr);

    void watchThreadBranches(QObject* context);
    void setBranchHover(const QModelIndex& parent);
    QRect threadGutter(const QRect& row) const;
    bool compact = true;
    std::function<bool(const QModelIndex&)> branchOpen;
    std::function<QString(const QModelIndex&)> threadTitle;
    std::function<QString(const QModelIndex&, bool)> directoryName;
    std::function<QString(const QModelIndex&)> conversationPreview;
    std::function<EmojiRegistry*(const QModelIndex&)> previewEmojiRegistry;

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
    bool setCategoryHover(const QModelIndex& index, const QPoint& pos);

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override;
    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    bool editorEvent(QEvent* event, QAbstractItemModel* model,
                     const QStyleOptionViewItem& option,
                     const QModelIndex& index) override;

signals:
    void categoryToggleRequested(const QModelIndex& index);
    void categoryActionRequested(const QString& accountId, const QString& teamId,
                                 const QString& categoryId);
    void categoryMenuRequested(const QString& accountId, const QString& teamId,
                               const QString& categoryId);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void initStyleOption(QStyleOptionViewItem* option,
                         const QModelIndex& index) const override;

private:
    // Separate from QPixmapCache so scrolling cannot evict avatar images.
    mutable QCache<QString, QPixmap> previewLines_{2 * 1024 * 1024};
    bool showAliases_ = false;
    void updateDragGeometry(const QModelIndex& index, const DragGeometry& geometry);
    void resetEmojiHover();
    QPersistentModelIndex branchHover_;
    void moveEmojiHover(const QPoint& position);
    QPointer<QAbstractItemView> view_;
    QPersistentModelIndex emojiHoverIndex_;
    QPoint emojiHoverPosition_;
    mutable QRect emojiHoverRect_;
    mutable HoverEmojiPlayback emojiPlayback_;
    mutable QHash<QPersistentModelIndex, std::shared_ptr<HoverEmojiPlayback>> emojiAutoPlayback_;
    QHash<QPersistentModelIndex, DragGeometry> dragGeometry_;
    QPersistentModelIndex hoverIndex_;
    bool addHovered_ = false;
    bool menuHovered_ = false;
};

} // namespace Mattermost
