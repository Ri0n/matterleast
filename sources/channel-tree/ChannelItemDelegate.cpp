#include "navigation/VimOptions.h"
#include "ui/FocusColor.h"
#include "options/ConversationAliases.h"
#include "ChannelItemDelegate.h"
#include "SidebarTreeView.h"
#include "ui/ApplicationAppearance.h"

#include <algorithm>
#include <QApplication>
#include <QAbstractItemView>
#include <QScrollBar>
#include <QFontMetrics>
#include <QAbstractTextDocumentLayout>
#include <QFileInfo>
#include <QImageReader>
#include <QPixmapCache>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QHash>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QtMath>
#include <QTimer>

#include "Settings.h"
#include "options/MLOptions.h"
#include "ChannelIcons.h"
#include "graphics/AppearancePalette.h"
#include "SidebarItem.h"
#include "ui/AliasLabel.h"
#include <QToolTip>
#include <QHelpEvent>
#include "backend/types/BackendChannel.h"
#include "backend/emoji/EmojiMessagePolicy.h"
#include "backend/emoji/ClassicSmiley.h"
#include "ui/EmojiRaster.h"
#include "ui/EmojiFont.h"
#include "ui/AvatarUtils.h"
#include "graphics/SymbolicPixmap.h"
#include "ui/IconUtils.h"

namespace Mattermost {

namespace {

constexpr int AvatarSize = 24;
constexpr int ExpandedAvatarSize = 36;
constexpr int RowVerticalPadding = 4;
constexpr int SavedSearchIconSize = 20;
constexpr int StatusSize = 12;
constexpr int StatusBadgeOutset = 2;
constexpr int MuteIconSize = 16;
constexpr int HorizontalMargin = 4;
constexpr int ItemSpacing = 4;
// Keep names clear of the presence badge that protrudes past DM avatars.
constexpr int AvatarTextSpacing = 7;
constexpr int ExpandedAvatarTextSpacing = 12;
constexpr int SidebarEdgeInset = 4;
constexpr int CategoryActionExtent = 20;
constexpr int CategoryActionHitWidth = 30;

QRect categoryActionRect(const QRect& row, int slot)
{
    return {row.right() + 1 - (slot + 1) * CategoryActionHitWidth, row.top(), CategoryActionHitWidth, row.height()};
}

QColor blend(const QColor& base, const QColor& ink, int percent)
{
    const auto mix = [percent](int a, int b) { return (a * (100 - percent) + b * percent + 50) / 100; };
    return QColor(mix(base.red(), ink.red()), mix(base.green(), ink.green()), mix(base.blue(), ink.blue()));
}

void drawSymbol(QPainter& painter, const QRect& glyph, const QIcon& icon, const QColor& ink)
{
    const qreal scale = painter.device()->devicePixelRatioF();
    const QString key = QStringLiteral("matterleast.sidebar/%1/%2/%3/%4")
        .arg(icon.cacheKey()).arg(glyph.width()).arg(ink.rgba()).arg(qRound(scale * 1000));
    QPixmap mask;
    if (QPixmapCache::find(key, &mask)) {
        painter.drawPixmap(glyph.topLeft(), mask);
        return;
    }
    mask = tintedIconPixmap(icon, ink, glyph.size(), scale);
    QPixmapCache::insert(key, mask);
    painter.drawPixmap(glyph.topLeft(), mask);
}

void drawChannelBadge(QPainter& painter, const QRect& rect, const QRect& glyph, const QIcon& icon,
                      const QPalette& palette, bool selected, bool muted, bool unread)
{
    const QColor background = palette.color(selected ? QPalette::Highlight : QPalette::Base);
    const QColor foreground = palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
    // On a selection, deepen the accent behind light ink (and vice versa).
    const QColor tint = selected ? (foreground.lightness() > 127 ? QColor(Qt::black) : QColor(Qt::white))
                                 : foreground;
    auto disc = blend(background, tint, selected ? 22 : muted ? 8 : 13);
    // Pale Windows highlights and near-black native selections need the
    // opposite direction to keep the circular edge visible.
    if (selected && AppearancePalette::contrastRatio(background, disc) < 1.15)
        disc = blend(background, foreground, 15);
    auto ink = blend(disc, foreground, selected || (unread && !muted) ? 100 : muted ? 66 : 82);
    if (AppearancePalette::contrastRatio(ink, disc) < 3.1)
        ink = AppearancePalette::receiptColor(foreground, disc);

    painter.setPen(Qt::NoPen);
    painter.setBrush(disc);
    painter.drawEllipse(rect);

    // Tint the complete high-DPI mask once, including all stroke junctions.
    drawSymbol(painter, glyph, icon, ink);
}

QFont secondaryFont(QFont font)
{
    if (font.pixelSize() > 0)
        font.setPixelSize(qMax(1, qRound(font.pixelSize() * 0.92)));
    else if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() * 0.92);
    return font;
}

// Render only registry-owned emoji resources, never Markdown images or
// attachments. The bounded Qt pixmap cache avoids decoding the same custom
// emoji on every sidebar paint (including while the snow overlay animates).
QPixmap previewEmojiPixmap(const QString& source, int extent)
{
    const auto path = EmojiRaster::sourcePath(source);
    const QFileInfo info(path);
    if ((!info.isAbsolute() && !path.startsWith(QStringLiteral(":/")))
        || !info.exists() || path.contains(QStringLiteral("://")))
        return {};
    const auto key = QStringLiteral("sidebar-emoji:%1:%2:%3:%4")
        .arg(path).arg(extent).arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap))
        return pixmap;
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    const auto image = reader.read();
    if (!image.isNull()) {
        pixmap = QPixmap::fromImage(image.scaled(extent, extent, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation));
        QPixmapCache::insert(key, pixmap);
    }
    return pixmap;
}

struct PreviewToken {
    int start, end;
    QString source, unicode;
    QPixmap pixmap;
};

void paintPreviewLine(QPainter& painter, const QRect& rect, const QString& text,
                      const QVector<PreviewToken>& tokens)
{
    const QFontMetrics metrics(painter.font());
    if (tokens.isEmpty()) {
        painter.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                         metrics.elidedText(text, Qt::ElideRight, rect.width()));
        return;
    }
    // The source is still literal preview text, not HTML or a full Markdown
    // document. Keep links, code and unknown shortcodes as text.
    QTextDocument document;
    document.setDocumentMargin(0);
    document.setDefaultFont(painter.font());
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    document.setDefaultTextOption(option);
    QTextCursor cursor(&document);
    int previous = 0;
    for (const auto& token : tokens) {
        const auto& pixmap = token.pixmap;
        cursor.insertText(text.mid(previous, token.start - previous));
        if (!pixmap.isNull()) {
            QTextImageFormat format;
            format.setName(token.source);
            format.setWidth(pixmap.width());
            format.setHeight(pixmap.height());
            document.addResource(QTextDocument::ImageResource, QUrl(token.source), pixmap.toImage());
            cursor.insertImage(format);
        } else {
            QTextCharFormat format;
            format.setFont(EmojiFont::applySystemEmojiFamily(painter.font()));
            cursor.insertText(token.unicode, format);
        }
        cursor.setCharFormat(QTextCharFormat());
        previous = token.end;
    }
    cursor.insertText(text.mid(previous));
    // Lay out one line and elide at a cursor boundary, keeping emoji images
    // indivisible. Clip as a final safeguard for narrow and bidi rows.
    if (document.size().width() > rect.width()) {
        const QTextLine line = document.begin().layout()->lineAt(0);
        const int position = line.isValid() ? line.xToCursor(
            qMax(0, rect.width() - metrics.horizontalAdvance(QChar(0x2026))),
            QTextLine::CursorOnCharacter) : 0;
        cursor.setPosition(qBound(0, position, document.characterCount() - 1));
        cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
        cursor.insertText(QString(QChar(0x2026)), QTextCharFormat());
    }
    painter.save();
    painter.setClipRect(rect, Qt::IntersectClip);
    painter.translate(rect.left(), rect.center().y() - document.size().height() / 2.0);
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, painter.pen().color());
    document.documentLayout()->draw(&painter, context);
    painter.restore();
}

// Trim only transparent trailing columns in device pixels. Measuring the
// text instead can clip italic overhang, bidi runs or a custom emoji.
QPixmap trimPreviewPadding(const QPixmap& line)
{
    const QImage image = line.toImage();
    if (image.format() != QImage::Format_ARGB32_Premultiplied
        && image.format() != QImage::Format_ARGB32)
        return line;

    int width = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = image.width() - 1; x >= width; --x) {
            if (qAlpha(row[x])) {
                width = x + 1;
                break;
            }
        }
        if (width * 4 > image.width() * 3)
            return line; // Avoid a copy for small savings.
    }
    return width ? line.copy(0, 0, width, image.height()) : line;
}

void drawConversationPreview(QCache<QString, QPixmap>& cache, QPainter& painter,
                             const QRect& rect, const QString& text,
                             EmojiRegistry* registry, bool localOnly = false)
{
    if (rect.isEmpty()) return;
    QVector<PreviewToken> tokens;
    QString images;
    if (text.contains(QLatin1Char(':'))) {
        const QFontMetrics metrics(painter.font());
        auto matches = namedEmojiExpression().globalMatch(text);
        while (matches.hasNext()) {
            const auto match = matches.next();
            const int start = int(match.capturedStart());
            const int end = int(match.capturedEnd());
            if ((start > 0 && text.at(start - 1) == QLatin1Char('\\'))
                || ClassicSmiley::protectedContext(text, start))
                continue;
            const int tokenStart = text.lastIndexOf(QLatin1Char(' '), start) + 1;
            if (text.mid(tokenStart, end - tokenStart).contains(QStringLiteral("://")))
                continue;
            const auto name = match.captured(1);
            const auto emoji = !registry ? EmojiInfo::resolveBuiltInByName(name)
                : localOnly ? registry->lookupByName(name) : registry->resolveByName(name);
            if (!emoji)
                continue;
            const auto source = EmojiRegistry::presentationImagePath(*emoji);
            const auto pixmap = source.isEmpty() ? QPixmap() : previewEmojiPixmap(source, metrics.ascent());
            if ((!source.isEmpty() && pixmap.isNull()) || emoji->unicodeString.isEmpty())
                continue;
            // Resolve once, before looking up rendered pixels. Missing or
            // replaced custom images must change the key even across accounts.
            images += QStringLiteral("%1:%2;").arg(start).arg(pixmap.cacheKey());
            tokens.append(PreviewToken{start, end, source, emoji->unicodeString, pixmap});
        }
    }
    const bool complex = !tokens.isEmpty() || std::any_of(text.cbegin(), text.cend(), [](QChar ch) {
        return ch.isHighSurrogate() || ch.unicode() == 0xfe0f;
    });
    const auto dpr = painter.device()->devicePixelRatioF();
    const QSize pixels(qCeil(rect.width() * dpr), qCeil(rect.height() * dpr));
    const qint64 overhead = text.size() * 2 + 256;
    const qint64 cost = qint64(pixels.width()) * pixels.height() * 4 + overhead;
    if (!complex || cost > cache.maxCost() / 4) {
        paintPreviewLine(painter, rect, text, tokens);
        return;
    }
    const auto key = QStringLiteral("%1/%2/%3/%4/%5/").arg(rect.width()).arg(rect.height())
        .arg(dpr).arg(painter.pen().color().rgba()).arg(int(painter.layoutDirection()))
        + painter.font().key() + QChar(0) + images + QChar(0) + text;
    if (const auto* hit = cache.object(key)) {
        painter.drawPixmap(rect.topLeft(), *hit);
        return;
    }
    QPixmap line(pixels);
    line.setDevicePixelRatio(dpr);
    line.fill(Qt::transparent);
    {
        QPainter raster(&line);
        raster.setFont(painter.font());
        raster.setPen(painter.pen());
        raster.setLayoutDirection(painter.layoutDirection());
        paintPreviewLine(raster, QRect(QPoint(), rect.size()), text, tokens);
    }
    // Opacity belongs to the destination painter, including during animation.
    painter.drawPixmap(rect.topLeft(), line);
    const auto trimmed = trimPreviewPadding(line);
    // Let HiDPI rows benefit from trimming, but bound the entry count as
    // tightly as at 1x even for very short snippets.
    const int area = qMax(trimmed.width() * trimmed.height(), rect.width() * rect.height());
    cache.insert(key, new QPixmap(trimmed), int(area * 4 + overhead));
}

bool isTeamRow(const QModelIndex& index)
{
    return index.data(SidebarItem::KindRole).toInt() == SidebarItem::Team;
}

int channelType(const QModelIndex& index)
{
    return index.data(SidebarItem::ChannelTypeRole).toInt();
}

bool isCategoryRow(const QModelIndex& index)
{
    const int kind = index.data(SidebarItem::KindRole).toInt();
    return SidebarItem::isCategory(kind);
}

bool isConversationRow(const QModelIndex& index)
{
    const int kind = index.data(SidebarItem::KindRole).toInt();
    return kind == SidebarItem::Channel
        || kind == SidebarItem::Thread
        || kind == SidebarItem::VirtualDestination;
}

bool isDraftsDestination(const QModelIndex& index)
{
    return index.data(SidebarItem::DestinationRole).toInt()
        == SidebarItem::DraftsDestination;
}

QIcon symbolicDestinationIcon(const QString& path, const QColor& color)
{
    static QHash<QString, QHash<QRgb, QIcon>> cache;
    auto& colorCache = cache[path];
    const QRgb key = color.rgba();
    auto it = colorCache.constFind(key);
    if (it != colorCache.cend()) {
        return *it;
    }

    QIcon icon = IconUtils::tintedSymbolicIcon(path, color);
    colorCache.insert(key, icon);
    return icon;
}

Aliases::Target rowTarget(const QModelIndex& index)
{
    const auto kind = index.data(SidebarItem::KindRole).toInt();
    if (kind != SidebarItem::Channel && kind != SidebarItem::Thread) return {};
    auto channel = index.data(SidebarItem::ChannelIdRole).toString();
    if (channel.isEmpty()) channel = index.data(SidebarItem::IdRole).toString();
    return Aliases::key(index.data(SidebarItem::AccountIdRole).toString(), channel,
                        index.data(SidebarItem::ThreadIdRole).toString());
}

QString rowAlias(const QModelIndex& index)
{
    const auto target = rowTarget(index);
    if (target.channel.isEmpty()) return {};
    const auto alias = Aliases::resolve(target.account, target.channel, target.root);
    if (!target.root.isEmpty() && !alias.threadSpecific && index.parent().isValid()) return {};
    return alias.name;
}

} // namespace

ChannelItemDelegate::ChannelItemDelegate(QObject* parent, const char* compactKey)
    : QStyledItemDelegate(parent), view_(qobject_cast<QAbstractItemView*>(parent))
{
    if (!view_)
        return;
    connect(VimOptions::enabled(), &MLOptionObject::changed, view_->viewport(), qOverload<>(&QWidget::update));
    const auto key = QString::fromLatin1(compactKey ? compactKey : SIDEBAR_COMPACT);
    const auto surface = key == QLatin1String(ACTIVITY_COMPACT) ? Aliases::activity : Aliases::channels;
    const auto refresh = [this, surface] {
        showAliases_ = Aliases::active(surface) && !Aliases::Store::instance().snapshot().isEmpty();
        if (view_) view_->viewport()->update();
    };
    Aliases::observe(this, surface, refresh);
    connect(&Aliases::Store::instance(), &Aliases::Store::changed, this,
            [this, surface](const Aliases::Target& edit) {
        const bool previous = showAliases_;
        showAliases_ = Aliases::active(surface) && !Aliases::Store::instance().snapshot().isEmpty();
        if ((!previous && !showAliases_) || !view_ || !view_->isVisible()) return;
        // Only inspect visible rows, including duplicates in merged categories.
        auto* viewport = view_->viewport();
        for (int y = 0; y < viewport->height();) {
            const auto index = view_->indexAt(QPoint(viewport->width() / 2, y));
            if (!index.isValid()) break;
            const auto rect = view_->visualRect(index);
            const auto target = rowTarget(index);
            if (edit.affects(target.account, target.channel, target.root)) viewport->update(rect);
            y = qMax(y + 1, rect.bottom() + 1);
        }
    });
    connect(MLOptions::instance()->optionObject(Aliases::distinguish, true),
            &MLOptionObject::changed, view_->viewport(), qOverload<>(&QWidget::update));
    refresh();
    auto* mode = MLOptions::instance()->optionObject<bool>(
        key, key == QLatin1String(ACTIVITY_COMPACT) ? ACTIVITY_COMPACT_DEFAULT : true);
    compact = mode->value().toBool();
    connect(mode, &MLOptionObject::changed, this, [this, mode] {
        compact = mode->value().toBool();
        if (!view_) return;
        view_->doItemsLayout();
        view_->viewport()->update();
    });
    view_->viewport()->installEventFilter(this);
    view_->viewport()->setMouseTracking(true);
    view_->viewport()->setAttribute(Qt::WA_Hover);
    view_->installEventFilter(this);
    connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, this, &ChannelItemDelegate::resetEmojiHover);
    connect(MLOptions::instance()->optionObject<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT),
            &MLOptionObject::changed, this, [this] {
        emojiAutoPlayback_.clear();
        resetEmojiHover();
        if (view_) view_->viewport()->update();
    });
    connect(view_->horizontalScrollBar(), &QScrollBar::valueChanged, this, &ChannelItemDelegate::resetEmojiHover);
    if (auto* model = view_->model()) {
        connect(model, &QAbstractItemModel::modelAboutToBeReset, this, &ChannelItemDelegate::resetEmojiHover);
        connect(model, &QAbstractItemModel::rowsAboutToBeRemoved, this, &ChannelItemDelegate::resetEmojiHover);
        connect(model, &QAbstractItemModel::rowsAboutToBeMoved, this, &ChannelItemDelegate::resetEmojiHover);
        connect(model, &QAbstractItemModel::layoutAboutToBeChanged, this, &ChannelItemDelegate::resetEmojiHover);
        connect(model, &QAbstractItemModel::dataChanged, this,
                [this](const QModelIndex& first, const QModelIndex& last, const QVector<int>&) {
            for (auto it = emojiAutoPlayback_.begin(); it != emojiAutoPlayback_.end();) {
                const auto& key = it.key();
                if (!key.isValid() || (key.parent() == first.parent() && first.row() <= key.row() && key.row() <= last.row()))
                    it = emojiAutoPlayback_.erase(it);
                else ++it;
            }
            if (emojiHoverIndex_.isValid() && first.parent() == emojiHoverIndex_.parent()
                && first.row() <= emojiHoverIndex_.row() && last.row() >= emojiHoverIndex_.row())
                resetEmojiHover();
        });
    }
}

void ChannelItemDelegate::watchThreadBranches(QObject* context)
{
    const auto clearBranch = [this] { setBranchHover({}); };
    connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, context, clearBranch);
    connect(view_->horizontalScrollBar(), &QScrollBar::valueChanged, context, clearBranch);
    if (auto* model = view_->model()) {
        connect(model, &QAbstractItemModel::rowsAboutToBeInserted, context, clearBranch);
        connect(model, &QAbstractItemModel::rowsAboutToBeRemoved, context, clearBranch);
        connect(model, &QAbstractItemModel::rowsAboutToBeMoved, context, clearBranch);
        connect(model, &QAbstractItemModel::layoutAboutToBeChanged, context, clearBranch);
    }
}

void ChannelItemDelegate::setBranchHover(const QModelIndex& parent)
{
    if (branchHover_ == parent) return;
    const auto repaint = [this](const QModelIndex& branch) {
        if (!view_ || !branch.isValid()) return;
        const auto* model = branch.model();
        const int count = model->rowCount(branch);
        if (!count) return;
        auto bounds = view_->visualRect(model->index(0, 0, branch))
            .united(view_->visualRect(model->index(count - 1, 0, branch)));
        bounds.setWidth(threadGutter(bounds).width() + 16);
        view_->viewport()->update(bounds.intersected(view_->viewport()->rect()));
    };
    repaint(branchHover_);
    branchHover_ = parent;
    repaint(parent);
}

void ChannelItemDelegate::resetEmojiHover()
{
    emojiPlayback_.stop();
    if (view_ && emojiHoverIndex_.isValid())
        view_->viewport()->update(view_->visualRect(emojiHoverIndex_));
    emojiHoverIndex_ = QPersistentModelIndex();
    emojiHoverRect_ = QRect();
}

void ChannelItemDelegate::moveEmojiHover(const QPoint& position)
{
    const auto index = view_->indexAt(position);
    if (emojiHoverIndex_ != index) {
        resetEmojiHover();
        if (index.isValid() && !index.data(SidebarItem::CustomStatusImageSourceRole).toString().isEmpty())
            emojiHoverIndex_ = index;
    }
    const bool wasInside = emojiHoverRect_.contains(emojiHoverPosition_);
    emojiHoverPosition_ = position;
    const bool inside = emojiHoverRect_.contains(position);
    if (!inside)
        emojiPlayback_.stop();
    if (emojiHoverIndex_.isValid() && (emojiHoverRect_.isNull() || wasInside != inside))
        view_->viewport()->update(view_->visualRect(index));
}

bool ChannelItemDelegate::eventFilter(QObject* watched, QEvent* event)
{
    // The parent can still deliver events from QWidget's destructor after
    // QAbstractItemView is gone, before QObject clears guarded pointers.
    auto* view = qobject_cast<QAbstractItemView*>(parent());
    if (!view && !view_.isNull())
        return false;
    if (!view || (watched != view && watched != view->viewport()))
        return QStyledItemDelegate::eventFilter(watched, event);
    if (showAliases_ && watched == view->viewport() && event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const auto row = view->indexAt(help->pos());
        if (!rowAlias(row).isEmpty()) {
            QString original = row.data().toString();
            const auto message = row.data(Qt::ToolTipRole).toString();
            if (row.data(SidebarItem::KindRole).toInt() == SidebarItem::Thread && !message.isEmpty())
                original = (threadTitle ? threadTitle(row) : row.data(SidebarItem::ThreadTitleRole).toString()) + QStringLiteral(" — ") + message;
            else if (directoryName && (channelType(row) == BackendChannel::directChannel
                                       || channelType(row) == BackendChannel::groupChannel)) {
                const auto local = directoryName(row, false);
                if (!local.isEmpty()) original = local;
            }
            QToolTip::showText(help->globalPos(), QStringLiteral("<qt>%1</qt>").arg(original.toHtmlEscaped()),
                               view->viewport(), view->visualRect(row));
            return true;
        }
    }
    if (watched == view->viewport() && event->type() == QEvent::MouseMove) {
        auto* mouse = static_cast<QMouseEvent*>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const auto pos = mouse->position().toPoint();
#else
        const auto pos = mouse->pos();
#endif
        moveEmojiHover(pos);
    } else if (event->type() == QEvent::Leave || event->type() == QEvent::Hide
               || event->type() == QEvent::Resize || event->type() == QEvent::WindowDeactivate
               || event->type() == QEvent::DragEnter) {
        if (branchHover_.isValid()) setBranchHover({});
        resetEmojiHover();
    }
    // The viewport is not a delegate-created editor. Do not send its events
    // to the editor-specific base filter (which can intercept key presses).
    return false;
}

ChannelItemDelegate::DragGeometry ChannelItemDelegate::dragGeometry(const QModelIndex& index) const
{
    return index.isValid() ? dragGeometry_.value(QPersistentModelIndex(index)) : DragGeometry{};
}

void ChannelItemDelegate::updateDragGeometry(const QModelIndex& index, const DragGeometry& geometry)
{
    if (!index.isValid())
        return;
    const auto previous = dragGeometry(index);
    if (previous.before == geometry.before && previous.after == geometry.after
        && previous.collapse == geometry.collapse)
        return;
    const QPersistentModelIndex key(index);
    if (geometry.before == 0 && geometry.after == 0 && geometry.collapse == 0)
        dragGeometry_.remove(key);
    else
        dragGeometry_.insert(key, geometry);
    emit sizeHintChanged(index);
}

void ChannelItemDelegate::setDragGap(const QModelIndex& index, int before, int after)
{
    auto geometry = dragGeometry(index);
    geometry.before = qMax(0, before);
    geometry.after = qMax(0, after);
    updateDragGeometry(index, geometry);
}

void ChannelItemDelegate::setDragCollapse(const QModelIndex& index, qreal progress)
{
    auto geometry = dragGeometry(index);
    geometry.collapse = qBound<qreal>(0.0, progress, 1.0);
    updateDragGeometry(index, geometry);
}

void ChannelItemDelegate::clearDragGeometry()
{
    const auto indexes = dragGeometry_.keys();
    dragGeometry_.clear();
    for (const auto& index : indexes)
        if (index.isValid())
            emit sizeHintChanged(index);
}

bool ChannelItemDelegate::setCategoryHover(const QModelIndex& index, const QPoint& pos)
{
    const bool hasAdd = index.data(SidebarItem::CategoryActionRole).toBool();
    const bool hasMenu = index.data(SidebarItem::CategoryMenuRole).toBool();
    const QRect row = view_ && (hasAdd || hasMenu) ? view_->visualRect(index) : QRect();
    const bool add = hasAdd && categoryActionRect(row, 0).contains(pos);
    // Reveal the menu anywhere over its row.
    const bool menu = hasMenu && row.contains(pos);
    const QPersistentModelIndex hovered(add || menu ? index : QModelIndex());
    if (hoverIndex_ == hovered && addHovered_ == add && menuHovered_ == menu)
        return false;
    hoverIndex_ = hovered;
    addHovered_ = add;
    menuHovered_ = menu;
    return true;
}

void ChannelItemDelegate::initStyleOption(QStyleOptionViewItem* option,
                                          const QModelIndex& index) const
{
    QStyledItemDelegate::initStyleOption(option, index);
    if (isCategoryRow(index)) {
        option->text = option->text.toUpper();
        option->font.setBold(true);
    }
    if (!isConversationRow(index)) {
        return;
    }

    const bool unread = index.data(SidebarItem::UnreadRole).toBool();
    const bool mentioned = index.data(SidebarItem::MentionedRole).toBool();
    option->font.setBold(unread || mentioned
        || (isDraftsDestination(index) && index.data(SidebarItem::DraftCountRole).toInt() > 0));
}

QRect ChannelItemDelegate::threadGutter(const QRect& row) const
{
    return QRect(row.left(), row.top(), SidebarEdgeInset + (compact ? 18 : 28), row.height());
}

QSize ChannelItemDelegate::sizeHint(const QStyleOptionViewItem& option,
                                    const QModelIndex& index) const
{
    QSize hint = QStyledItemDelegate::sizeHint(option, index);
    if (index.data(SidebarItem::QueueDividerRole).toBool()) {
        hint.setHeight(17);
        return hint;
    }
    if (isTeamRow(index)) {
        hint.setHeight(0);
        return hint;
    }
    // Reserve the largest decoration for every row, even without an avatar.
    // The presence badge extends past the avatar and its one-pixel halo
    // needs another pixel of clearance at the row edge.
    const int kind = index.data(SidebarItem::KindRole).toInt();
    const bool expanded = !compact && (kind == SidebarItem::Channel || kind == SidebarItem::Thread
        || kind == SidebarItem::ThreadBranch);
    const int avatarHeight = (expanded ? ExpandedAvatarSize : AvatarSize)
        + 2 * qMax(RowVerticalPadding, StatusBadgeOutset + 2);
    const int actionHeight = qMax(CategoryActionExtent, MuteIconSize)
        + 2 * RowVerticalPadding;
    QStyleOptionViewItem resolved(option);
    initStyleOption(&resolved, index);
    QFont otherWeight = resolved.font;
    otherWeight.setBold(!otherWeight.bold());
    const int textHeight = qMax(QFontMetrics(resolved.font).height(),
                                QFontMetrics(otherWeight).height())
        + 2 * RowVerticalPadding;
    hint.setHeight(qMax(qMax(avatarHeight, actionHeight), expanded ? 2 * textHeight : textHeight));

    if (kind == SidebarItem::ThreadBranch) hint.setHeight(qMax(12, hint.height() / 2));
    const auto geometry = dragGeometry(index);
    const int contentHeight = qMax(0, qRound(hint.height() * (1.0 - geometry.collapse)));
    hint.setHeight(contentHeight + geometry.before + geometry.after);
    return hint;
}

void ChannelItemDelegate::paint(QPainter* painter,
                                const QStyleOptionViewItem& option,
                                const QModelIndex& index) const
{
    if (index.data(SidebarItem::QueueDividerRole).toBool()) {
        painter->save();
        painter->setPen(selectionColors().sidebarDivider.isValid() ? selectionColors().sidebarDivider : option.palette.color(QPalette::Mid));
        const int y = option.rect.center().y();
        painter->drawLine(option.rect.left() + 10, y, option.rect.right() - 10, y);
        painter->restore();
        return;
    }
    const auto geometry = dragGeometry(index);
    if (isTeamRow(index) || geometry.collapse >= 1.0) {
        return;
    }

    const qreal collapse = geometry.collapse;
    // Grow within the line already reserved by sizeHint, keeping drag gaps independent.
    const int growth = qMax(0, option.fontMetrics.height() - AvatarSize);
    const int actionExtent = qMin(CategoryActionHitWidth - 4, CategoryActionExtent + growth);
    const int statusSize = StatusSize + growth / 2;
    const int muteExtent = MuteIconSize + growth;
    QStyleOptionViewItem content(option);
    const int kind = index.data(SidebarItem::KindRole).toInt();
    const bool category = SidebarItem::isCategory(kind);
    if (category)
        content.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus | QStyle::State_Sunken);
    const bool server = kind == SidebarItem::AccountRoot;
    // Indentation and edge padding belong to the foreground only.
    QRect rowBackground = option.rect.adjusted(0, geometry.before, 0, -geometry.after);
    if (view_) {
        // The view supplies the style option, but the viewport owns the list brush.
        const auto* viewport = view_->viewport();
        const auto group = content.palette.currentColorGroup();
        content.palette.setBrush(QPalette::Base, viewport->palette().brush(group, viewport->backgroundRole()));
        content.palette.setBrush(QPalette::Text, viewport->palette().brush(group, QPalette::Text));
        rowBackground.setLeft(0);
        rowBackground.setRight(viewport->width() - 1);
    }
    const int rowInset = (category || server) ? 0 : SidebarEdgeInset;
    content.rect.adjust(rowInset, geometry.before, -rowInset, -geometry.after);
    const bool active = content.state.testFlag(QStyle::State_Selected);
    const bool conversationSelected = active && isConversationRow(index);
    const auto& roles = selectionColors();
    const auto selection = conversationSelected
        ? (roles.sidebarSelected.isValid() ? roles.sidebarSelected : roles.menu) : QColor();
#ifdef Q_OS_WIN
    // Native Windows highlight brushes sometimes produce white selected text
    // over a light gray selection. Use contrast-safe pairs while keeping
    // separate light/dark desktop palettes.
    if (conversationSelected && !selection.isValid()) {
        const bool dark = content.palette.color(QPalette::Base).lightness() < 128;
        const QColor selectedBackground = dark ? QColor(58, 79, 105)
                                               : QColor(211, 227, 245);
        const QColor selectedText = dark ? QColor(250, 250, 252)
                                         : QColor(24, 40, 62);
        content.palette.setColor(QPalette::Highlight, selectedBackground);
        content.palette.setColor(QPalette::HighlightedText, selectedText);
    }
#endif
    if (content.rect.height() <= 0) {
        return;
    }

    painter->save();
    painter->setOpacity(painter->opacity() * (1.0 - collapse));

    // Focus rows retain the ordinary text, icons and badge palette.
    const bool selected = active && !selection.isValid();
    const auto* tree = qobject_cast<SidebarTreeView*>(view_.data());
    const bool hovered = !active && content.state.testFlag(QStyle::State_Enabled)
        && (content.state.testFlag(QStyle::State_MouseOver) || (tree && tree->highlighted(index)));
    // Keep native item styles from adding a second hover background.
    content.state &= ~QStyle::State_MouseOver;
    if (server && !compact && !selected) {
        painter->fillRect(rowBackground, content.palette.brush(QPalette::Base));
        auto tint = content.palette.color(QPalette::Highlight);
        tint.setAlphaF(0.18f);
        painter->fillRect(rowBackground, tint);
    }
    if (selection.isValid()) {
        const int inset = VimOptions::enabled()->value().toBool() ? VimOptions::ZoneBorderWidth : 0;
        paintSidebarSelection(*painter, rowBackground, selection, content.palette.color(QPalette::Highlight), inset);
    } else if (selected) {
        painter->fillRect(rowBackground, content.palette.brush(QPalette::Highlight));
    } else if (hovered && !category) {
        auto fill = roles.sidebarHover.isValid() ? roles.sidebarHover : roles.hoverFill(31);
        if (!fill.isValid()) {
            fill = content.palette.color(QPalette::Highlight);
            fill.setAlphaF(0.12f);
        }
        painter->fillRect(rowBackground, fill);
    }

    if (kind == SidebarItem::ThreadBranch || (kind == SidebarItem::Thread && index.parent().isValid())) {
        const bool folded = kind == SidebarItem::ThreadBranch;
        const bool last = folded || index.row() + 1 == index.model()->rowCount(index.parent());
        const int x = threadGutter(option.rect).right() - 9;
        const int y = content.rect.center().y();
        auto line = content.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
        if (folded && index.data(SidebarItem::UnreadRole).toBool()) {
            const auto unread = qApp->property(UnreadChannelProperty).value<QColor>();
            line = unread.isValid() ? unread : content.palette.color(QPalette::Highlight);
            if (branchHover_ != index.parent()) line.setAlpha(205);
        } else if (branchHover_ != index.parent()) line.setAlpha(selected ? 175 : 110);
        painter->save();
        painter->setPen(line);
        painter->drawLine(x, content.rect.top(), x, last ? y : content.rect.bottom());
        painter->drawLine(x, y, x + (folded ? 7 : 9), y);
        if (folded) {
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setBrush(line);
            for (int offset : {12, 17, 22}) painter->drawEllipse(QPoint(x + offset, y), 1, 1);
        }
        painter->restore();
        if (folded) {
            painter->restore();
            return;
        }
        content.rect.setLeft(x + 10);
    }
    if (!isConversationRow(index)) {
        const bool showAdd = index.data(SidebarItem::CategoryActionRole).toBool();
        const bool showMenu = index.data(SidebarItem::CategoryMenuRole).toBool();
        // Keep category titles out of the accessory hit areas, even when
        // fonts are enlarged or category names are long.
        QStyleOptionViewItem labelOption(content);
        labelOption.rect.adjust(0, 0, -(showAdd ? CategoryActionHitWidth : 0)
                                        - (showMenu ? CategoryActionHitWidth : 0), 0);
        auto role = selected ? QPalette::HighlightedText : QPalette::Text;
        if (category && hovered) {
            if (roles.sidebarButtons.activeText.isValid())
                content.palette.setColor(QPalette::Text, roles.sidebarButtons.activeText);
            else
                role = QPalette::Highlight;
        }
        QColor foreground = content.palette.color(role);
        if (index.data(SidebarItem::MutedRole).toBool())
            foreground.setAlphaF(foreground.alphaF() * 0.65);
        if (server || category) {
            // Accessory space constrains the label, not the selection.
            initStyleOption(&labelOption, index);
            QRect textRect = labelOption.rect.adjusted(HorizontalMargin, 0, -HorizontalMargin, 0);
            {
                const auto* style = content.widget ? content.widget->style() : QApplication::style();
                if (!compact && !server)
                    labelOption.font = secondaryFont(labelOption.font);
                if (!compact) labelOption.font.setBold(true);
                const bool rtl = content.direction == Qt::RightToLeft;
                const auto takeSlot = [&](int size) {
                    QRect slot(textRect.left(), textRect.center().y() - size / 2, size, size);
                    if (rtl) slot.moveRight(textRect.right());
                    textRect.adjust(rtl ? 0 : size + 6, 0, rtl ? -size - 6 : 0, 0);
                    return slot;
                };
                const QRect arrowRect = takeSlot(16);
                if (branchOpen && index.model()->hasChildren(index)) {
                    QStyleOption arrow;
                    arrow.rect = arrowRect;
                    arrow.state = content.state;
                    arrow.palette = content.palette;
                    arrow.palette.setColor(QPalette::ButtonText, foreground);
                    arrow.palette.setColor(QPalette::WindowText, foreground);
                    arrow.palette.setColor(QPalette::Text, foreground);
                    style->drawPrimitive(branchOpen(index) ? QStyle::PE_IndicatorArrowDown
                        : (rtl ? QStyle::PE_IndicatorArrowLeft : QStyle::PE_IndicatorArrowRight),
                        &arrow, painter, content.widget);
                }
                if (server)
                    style->standardIcon(QStyle::SP_ComputerIcon).paint(painter, takeSlot(20));
            }
            painter->setFont(labelOption.font);
            painter->setPen(foreground);
            if (textRect.width() > 0) {
                const QFontMetrics fm(labelOption.font);
                const auto title = fm.elidedText(labelOption.text, Qt::ElideRight, textRect.width());
                painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeading, title);
                if (!compact && !server) {
                    const int offset = fm.horizontalAdvance(title) + 10;
                    if (offset + 12 < textRect.width()) {
                        const int y = textRect.center().y();
                        foreground.setAlphaF(foreground.alphaF() * 0.32f);
                        painter->setPen(foreground);
                        if (content.direction == Qt::RightToLeft)
                            painter->drawLine(textRect.left(), y, textRect.right() - offset, y);
                        else
                            painter->drawLine(textRect.left() + offset, y, textRect.right(), y);
                    }
                }
            }
        } else {
            labelOption.palette.setColor(role, foreground);
            QStyledItemDelegate::paint(painter, labelOption, index);
        }
        const auto drawAction = [painter, &content, actionExtent](const QString& resource,
                                                    int slot,
                                                    bool actionHovered) {
            const QRect hitRect = categoryActionRect(content.rect, slot);
            const QRect iconRect(hitRect.center().x() - actionExtent / 2,
                                 hitRect.center().y() - actionExtent / 2,
                                 actionExtent, actionExtent);
            painter->save();
            painter->setOpacity(painter->opacity() * (actionHovered ? 1.0 : 0.48));
            symbolicDestinationIcon(resource, content.palette.color(
                content.state.testFlag(QStyle::State_Selected)
                    ? QPalette::HighlightedText : QPalette::Text))
                .paint(painter, iconRect);
            painter->restore();
        };
        // Do not draw an always-visible hamburger on every category row.
        // The subtle vertical ellipsis appears only while the pointer is over
        // this category, and remains in the existing, palette-aware hit slot.
        if (showMenu && hoverIndex_ == index && menuHovered_) {
            drawAction(QStringLiteral(":/icons/dots-vertical"), showAdd ? 1 : 0,
                       false);
        }
        if (showAdd) {
            drawAction(QStringLiteral(":/icons/add"), 0,
                       hoverIndex_ == index && addHovered_);
        }
        painter->restore();
        return;
    }

    QStyleOptionViewItem base(content);
    initStyleOption(&base, index);
    QString text = base.text;
    const int draftCount = index.data(SidebarItem::DraftCountRole).toInt();
    if (isDraftsDestination(index) && draftCount > 0)
        text += QStringLiteral(" (%1)").arg(draftCount);
    QIcon icon = base.icon;
    const int type = channelType(index);
    const bool muted = index.data(SidebarItem::MutedRole).toBool();
    const bool unread = index.data(SidebarItem::UnreadRole).toBool()
        || index.data(SidebarItem::MentionedRole).toBool();
    const bool channel = index.data(SidebarItem::KindRole).toInt() == SidebarItem::Channel;
    const bool thread = index.data(SidebarItem::KindRole).toInt() == SidebarItem::Thread;
    const auto alias = showAliases_ ? rowAlias(index) : QString();
    if (alias.isEmpty() && channel && directoryName
        && (type == BackendChannel::directChannel || type == BackendChannel::groupChannel)) {
        const auto local = directoryName(index, true);
        if (!local.isEmpty()) text = local;
    }
    const bool conversation = channel || thread;
    const bool expanded = !compact && conversation;
    // Match Mattermost's sidebar: read labels use 64% of the theme
    // foreground, and muting multiplies that opacity by 0.4.
    // Keep selected rows and virtual destinations contrast-safe.
    const qreal rowOpacity = active ? 1.0
        : (conversation && !unread ? 0.64 : 1.0) * (muted ? 0.4 : 1.0);

    if (selection.isValid()) {
        content.palette.setColor(QPalette::Text, roles.sidebarSelectedText.isValid() ? roles.sidebarSelectedText : roles.menuText);
    } else if (hovered && !category && roles.sidebarHoverText.isValid()) {
        content.palette.setColor(QPalette::Text, roles.sidebarHoverText);
    } else if (conversation && unread && !selected) {
        const QColor unreadColor = qApp->property(UnreadChannelProperty).value<QColor>();
        if (unreadColor.isValid())
            content.palette.setColor(QPalette::Text, unreadColor);
    }
    QString iconPath;
    switch (index.data(SidebarItem::DestinationRole).toInt()) {
    case SidebarItem::SavedDestination:
        iconPath = QStringLiteral(":/icons/bookmark");
        break;
    case SidebarItem::DraftsDestination:
        iconPath = QStringLiteral(":/icons/edit");
        break;
    case SidebarItem::SavedSearchDestination:
        iconPath = QStringLiteral(":/icons/search");
        break;
    default:
        break;
    }
    if (thread)
        iconPath = QStringLiteral(":/icons/message-balloon");
    if (!iconPath.isEmpty()) {
        const QColor iconColor = selected
            ? content.palette.color(QPalette::HighlightedText)
            : content.palette.color(QPalette::Text);
        icon = symbolicDestinationIcon(iconPath, iconColor);
    }

    if (icon.isNull()) {
        static QHash<int, QIcon> fallback;
        if (!fallback.contains(type))
            fallback.insert(type, ChannelIcons::conversation(type));
        icon = fallback.value(type);
    }

    QRect contentRect = content.rect.adjusted(HorizontalMargin, 0, -HorizontalMargin, 0);
    int textLeft = contentRect.left();

    if (!icon.isNull() || expanded) {
        const int extent = (expanded ? ExpandedAvatarSize : AvatarSize) + growth;
        const QRect iconRect(textLeft, contentRect.center().y() - extent / 2, extent, extent);
        const bool avatar = !thread && type == BackendChannel::directChannel;
        const QString status = avatar
            ? index.data(SidebarItem::PresenceRole).toString()
            : QString();

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        if (avatar) {
            QPainterPath clip;
            clip.addEllipse(iconRect);
            painter->setClipPath(clip, Qt::IntersectClip);
            if (expanded) painter->setRenderHint(QPainter::SmoothPixmapTransform);
            painter->drawPixmap(iconRect, icon.pixmap(iconRect.size()));
        } else if (expanded) {
            // The balloon fills more of its view box than the lock and group.
            const int inset = qRound(extent * (thread ? 6.0 : 5.0) / ExpandedAvatarSize);
            const QRect glyphRect = iconRect.adjusted(inset, inset, -inset, -inset);
            drawChannelBadge(*painter, iconRect, glyphRect, icon, content.palette,
                             selected, muted, unread);
        } else {
            const int inset = index.data(SidebarItem::DestinationRole).toInt() == SidebarItem::SavedSearchDestination
                ? (AvatarSize - SavedSearchIconSize) / 2 : 0;
            const QRect glyphRect = iconRect.adjusted(inset, inset, -inset, -inset);
            if (conversation)
                painter->setOpacity(painter->opacity() * rowOpacity);
            if (channel && iconPath.isEmpty())
                drawSymbol(*painter, glyphRect, icon, content.palette.color(
                    selected ? QPalette::HighlightedText : QPalette::Text));
            else
                painter->drawPixmap(glyphRect, icon.pixmap(glyphRect.size()));
        }
        painter->restore();

        if (!status.isEmpty()) {
            const QRect statusRect(iconRect.right() + 1 + StatusBadgeOutset - statusSize,
                                   iconRect.bottom() + 1 + StatusBadgeOutset - statusSize,
                                   statusSize,
                                   statusSize);
            const QColor badgeBackground = selected
                ? content.palette.color(QPalette::Highlight)
                : content.palette.color(QPalette::Base);
            AvatarUtils::drawStatusBadge(painter, statusRect, status, badgeBackground);
        }

        textLeft = iconRect.right() + 1 + (expanded ? ExpandedAvatarTextSpacing : AvatarTextSpacing);
    }

    int textRight = contentRect.right();
    if (index.data(SidebarItem::MutedRole).toBool()) {
        const QRect muteRect(textRight - muteExtent + 1,
                             contentRect.center().y() - muteExtent / 2,
                             muteExtent,
                             muteExtent);
        const auto* style = content.widget ? content.widget->style() : QApplication::style();
        IconUtils::mutedIcon(*style).paint(painter, muteRect);
        textRight = muteRect.left() - ItemSpacing;
    }

    QRect textRect(textLeft, contentRect.top(),
                   qMax(0, textRight - textLeft + 1), contentRect.height());
    const QFont font = base.font;
    painter->setFont(font);

    QColor textColor = content.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
    textColor.setAlphaF(textColor.alphaF() * rowOpacity);
    painter->setPen(textColor);

    const QFontMetrics metrics(font);
    if (expanded) {
        QFont detailFont = secondaryFont(font);
        detailFont.setBold(false);
        const QFontMetrics detailMetrics(detailFont);
        const int blockHeight = metrics.height() + 2 + detailMetrics.height();
        textRect.setTop(textRect.top() + (textRect.height() - blockHeight) / 2);
        textRect.setHeight(metrics.height());
        const QRect second(textRect.left(), textRect.bottom() + 3, textRect.width(), detailMetrics.height());
        QString preview;
        if (thread) {
            const auto title = threadTitle ? threadTitle(index) : index.data(SidebarItem::ThreadTitleRole).toString();
            if (!title.isEmpty()) text = title;
            preview = index.data(SidebarItem::ThreadSnippetRole).toString();
        }
        if (preview.isEmpty() && conversationPreview) preview = conversationPreview(index);
        if (preview.isEmpty()) preview = index.data(SidebarItem::CustomStatusTextRole).toString().simplified();
        if (preview.isEmpty()) {
            if (thread) preview = tr("Thread");
            else if (type == BackendChannel::directChannel) preview = tr("Direct message");
            else if (type == BackendChannel::groupChannel) preview = tr("Group message");
            else if (type == BackendChannel::privateChannel) preview = tr("Private channel");
            else preview = tr("Channel");
        }
        painter->save();
        painter->setFont(detailFont);
        if (roles.sidebarMuted.isValid()) {
            if (!selected && !active) painter->setPen(roles.sidebarMuted);
        } else {
            painter->setOpacity(painter->opacity() * (selected ? 0.88 : 0.68));
        }
        drawConversationPreview(previewLines_, *painter, second, preview,
                                previewEmojiRegistry ? previewEmojiRegistry(index) : nullptr);
        painter->restore();
    }
    const auto mentions = index.data(SidebarItem::UnreadMentionCountRole).toULongLong();
    if (mentions) {
        const QString label = mentions > 99 ? QStringLiteral("99+") : QString::number(mentions);
        QFont badgeFont = font;
        badgeFont.setBold(true);
        badgeFont.setPixelSize(qMax(9, metrics.height() * 2 / 3));
        const QFontMetrics badgeMetrics(badgeFont);
        const int height = qMin(contentRect.height(), badgeMetrics.height() + 2);
        const int width = qMax(height, badgeMetrics.horizontalAdvance(label) + 10);
        if (height > 0 && textRect.width() >= width) {
            QRect badge(0, 0, width, height);
            badge.moveCenter(textRect.center());
            badge.moveRight(textRect.right());
            badge.moveTop(qBound(contentRect.top(), badge.top(), contentRect.bottom() - height + 1));
            painter->save();
            painter->setFont(badgeFont);
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(content.palette.brush(selected ? QPalette::HighlightedText : QPalette::Highlight));
            painter->drawRoundedRect(badge, height / 2., height / 2.);
            painter->setPen(content.palette.color(selected ? QPalette::Highlight : QPalette::HighlightedText));
            painter->drawText(badge, Qt::AlignCenter, label);
            painter->restore();
            textRect.setWidth(qMax(0, textRect.width() - width - ItemSpacing));
        }
    }
    const QPixmap statusEmoji = index.data(
        SidebarItem::CustomStatusEmojiRole).value<QPixmap>();
    const int emojiSize = qMin(metrics.height(), 18);
    const int gap = metrics.horizontalAdvance(QLatin1Char(' '));
    const bool showEmoji = !statusEmoji.isNull()
        && textRect.width() >= emojiSize + gap + metrics.averageCharWidth() * 4;
    const int nameWidth = showEmoji
        ? qMax(0, textRect.width() - emojiSize - gap) : textRect.width();
    const auto prefix = thread && text.startsWith(QStringLiteral("@ ")) ? QStringLiteral("@ ") : QString();
    if (!alias.isEmpty()) {
        text = prefix + alias;
        if (thread && !expanded) {
            const auto snippet = index.data(SidebarItem::ThreadSnippetRole).toString();
            if (!snippet.isEmpty()) text += QStringLiteral(" — ") + snippet;
        }
    }
    const QString elided = metrics.elidedText(text, Qt::ElideRight, nameWidth);
    if (!alias.isEmpty()) {
        const int offset = metrics.horizontalAdvance(prefix);
        painter->save();
        painter->setPen(textColor);
        drawAliasLine(*painter, QRect(textRect.left() + offset, textRect.top(), qMax(0, nameWidth - offset), textRect.height()),
                      metrics, qMin(metrics.horizontalAdvance(alias), metrics.horizontalAdvance(elided) - offset),
                      option.state.testFlag(QStyle::State_MouseOver));
        painter->restore();
    }
    const QRect nameRect(textRect.left(), textRect.top(), nameWidth, textRect.height());
    if (thread && !expanded && index.parent().isValid() && text.contains(QLatin1Char(':')))
        drawConversationPreview(previewLines_, *painter, nameRect, text,
                                previewEmojiRegistry ? previewEmojiRegistry(index) : nullptr, true);
    else
        painter->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, elided);
    if (!showEmoji && index == emojiHoverIndex_) {
        emojiHoverRect_ = QRect();
        emojiPlayback_.stop();
    }
    if (showEmoji) {
        const int namePixels = qMin(metrics.horizontalAdvance(elided), nameWidth);
        const QRect emojiRect(textRect.left() + namePixels + gap,
                              textRect.center().y() - emojiSize / 2,
                              emojiSize, emojiSize);
        QPixmap frame;
        const auto source = index.data(SidebarItem::CustomStatusImageSourceRole).toString();
        if (view_ && view_->isVisible() && !source.isEmpty()
            && MLOptions::instance()->value<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT) == 2) {
            const QPersistentModelIndex key(index);
            auto& playback = emojiAutoPlayback_[key];
            if (!playback) playback = std::make_shared<HoverEmojiPlayback>();
            auto* self = const_cast<ChannelItemDelegate*>(this);
            playback->start(source, emojiRect.size(), self, [self, key] {
                if (!self->view_ || !key.isValid() || !self->view_->isVisible()
                    || !self->view_->visualRect(key).intersects(self->view_->viewport()->rect())) {
                    QTimer::singleShot(0, self, [self, key] { self->emojiAutoPlayback_.remove(key); });
                    return;
                }
                self->view_->viewport()->update(self->view_->visualRect(key));
            });
            frame = playback->frame();
            if (!playback->active()) emojiAutoPlayback_.remove(key);
        } else if (view_ && index == emojiHoverIndex_ && view_->isVisible()) {
            emojiHoverRect_ = emojiRect;
            if (emojiRect.contains(emojiHoverPosition_)) {
                if (!source.isEmpty()) {
                    auto* self = const_cast<ChannelItemDelegate*>(this);
                    emojiPlayback_.start(source, emojiRect.size(), self, [self] {
                        if (!self->view_ || !self->emojiHoverIndex_.isValid()
                            || !self->view_->isVisible()
                            || !self->view_->visualRect(self->emojiHoverIndex_).intersects(
                                self->view_->viewport()->rect())) {
                            self->resetEmojiHover();
                            return;
                        }
                        self->view_->viewport()->update(self->emojiHoverRect_);
                    });
                    frame = emojiPlayback_.frame();
                } else {
                    emojiPlayback_.stop();
                }
            } else {
                emojiPlayback_.stop();
            }
        }
        painter->drawPixmap(emojiRect, frame.isNull() ? statusEmoji :
                            HoverEmojiPlayback::centered(frame, emojiRect.size()));
    }
    painter->restore();
}

bool ChannelItemDelegate::editorEvent(QEvent* event, QAbstractItemModel* model,
                                      const QStyleOptionViewItem& option,
                                      const QModelIndex& index)
{
    if (event && event->type() == QEvent::MouseButtonRelease
        && index.data(SidebarItem::CategoryMenuRole).toBool()) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) {
            const bool showAdd =
                index.data(SidebarItem::CategoryActionRole).toBool();
            if (showAdd && categoryActionRect(option.rect, 0).contains(mouse->pos())) {
                emit categoryActionRequested(
                    index.data(SidebarItem::AccountIdRole).toString(),
                    index.data(SidebarItem::TeamIdRole).toString(),
                    index.data(SidebarItem::IdRole).toString());
                return true;
            }
            if (categoryActionRect(option.rect, showAdd ? 1 : 0).contains(mouse->pos())) {
                emit categoryMenuRequested(
                    index.data(SidebarItem::AccountIdRole).toString(),
                    index.data(SidebarItem::TeamIdRole).toString(),
                    index.data(SidebarItem::IdRole).toString());
                return true;
            }
        }
    }
    if (event && event->type() == QEvent::MouseButtonRelease
        && (isCategoryRow(index)
            || index.data(SidebarItem::KindRole).toInt() == SidebarItem::AccountRoot)) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier
            && option.rect.contains(mouse->pos()) && model->hasChildren(index)) {
            emit categoryToggleRequested(index);
            return true;
        }
    }
    return QStyledItemDelegate::editorEvent(event, model, option, index);
}

} // namespace Mattermost
