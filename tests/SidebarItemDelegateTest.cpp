#include "navigation/VimOptions.h"
#include "ui/FocusColor.h"
#include <QtTest>
#include "ui/ApplicationAppearance.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include "options/ConversationAliases.h"
#include "ui/AliasLabel.h"
#include <QScopeGuard>
#include <QScopedValueRollback>

#include <QImage>
#include <QListView>
#include <QTreeView>
#include <QPainter>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QImageReader>
#include <QMouseEvent>
#include "AnimatedEmojiFixture.h"

#include "backend/types/BackendChannel.h"
#include "backend/emoji/EmojiRegistry.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/SidebarTreeView.h"
#include "channel-tree/SidebarItem.h"
#include "channel-tree/ChannelIcons.h"
#include "graphics/AppearancePalette.h"

using namespace Mattermost;

class TestableChannelItemDelegate : public ChannelItemDelegate
{
public:
    using ChannelItemDelegate::ChannelItemDelegate;
    using ChannelItemDelegate::initStyleOption;
};

class SidebarItemDelegateTest : public QObject
{
    Q_OBJECT

private:
    static QImage renderItem(SidebarItem::Kind kind, int channelType, const QString& presence,
                             bool unread = false, int destination = 0,
                             const QColor& iconColor = {}, bool selected = false,
                             bool muted = false, bool mentioned = false,
                             const QColor& background = {}, bool compact = true)
    {
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("conversation"));
        item->setData(kind, SidebarItem::KindRole);
        item->setData(channelType, SidebarItem::ChannelTypeRole);
        item->setData(presence, SidebarItem::PresenceRole);
        item->setData(unread, SidebarItem::UnreadRole);
        item->setData(muted, SidebarItem::MutedRole);
        item->setData(mentioned, SidebarItem::MentionedRole);
        item->setData(destination, SidebarItem::DestinationRole);

        QPixmap avatar(24, 24);
        avatar.fill(iconColor.isValid() ? iconColor : QColor(Qt::black));
        item->setIcon(QIcon(avatar));
        model.appendRow(item);

        // A styled item delegate is normally invoked by an item view. Keep the
        // unit test on that real contract as well: some platform styles expect
        // option.widget to be a valid view while painting CE_ItemViewItem.
        QListView view;
        view.setModel(&model);

        QStyleOptionViewItem option;
        option.initFrom(&view);
        option.widget = &view;
        option.rect = QRect(0, 0, 240, compact ? 32 : 56);
        option.state = QStyle::State_Enabled;
        if (selected)
            option.state |= QStyle::State_Selected;
        if (iconColor.isValid()) {
            option.palette.setColor(QPalette::Base, iconColor.lightness() > 128 ? QColor(25, 25, 25) : QColor(245, 245, 245));
            option.palette.setColor(QPalette::Text, selected ? QColor(Qt::black) : iconColor);
            option.palette.setColor(QPalette::HighlightedText, selected ? iconColor : QColor(Qt::black));
            option.palette.setColor(QPalette::Highlight, Qt::darkGray);
        }

        QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
        if (background.isValid())
            option.palette.setColor(QPalette::Base, background);
        image.fill(background.isValid() ? background : QColor(Qt::transparent));
        QPainter painter(&image);
        ChannelItemDelegate delegate;
        delegate.compact = compact;
        delegate.paint(&painter, option, model.index(0, 0));
        painter.end();
        return image;
    }

private slots:
    void viewTeardownWithInstalledDelegate()
    {
        QStandardItemModel model;
        model.appendRow(new QStandardItem(QStringLiteral("entry")));
        auto* view = new QListView;
        view->setModel(&model);
        QPointer<ChannelItemDelegate> delegate = new ChannelItemDelegate(view);
        view->setItemDelegate(delegate.data());
        view->show();
        QApplication::processEvents();
        delete view;
        QVERIFY(delegate.isNull());
        model.clear();
        QApplication::processEvents();
    }

    void aliasUnderlineClearsDescenders()
    {
        AliasLabel label;
        label.setAlias(QStringLiteral("gypq"));
        label.setText(label.alias());
        label.adjustSize();
        label.setAttribute(Qt::WA_TranslucentBackground);
        const auto image = label.grab().toImage();
        const auto hasInk = [&image](int y) {
            for (int x = 0; x < image.width(); ++x)
                if (qAlpha(image.pixel(x, y))) return true;
            return false;
        };
        int y = image.height() - 1;
        while (y >= 0 && !hasInk(y)) --y;
        QVERIFY(y >= image.height() - qCeil(2 * image.devicePixelRatio()));
        while (y >= 0 && hasInk(y)) --y;
        QVERIFY(y >= image.height() - qCeil(2 * image.devicePixelRatio()) - 1);
        while (y >= 0 && !hasInk(y)) --y;
        QVERIFY(y >= 0);
    }

    void rowHover()
    {
        SidebarTreeView view;
        auto& model = *view.sidebarModel();
        for (int i = 0; i < 12; ++i) view.appendNode();
        view.setHeaderHidden(true);
        view.setFocusPolicy(Qt::NoFocus);
        view.setRootIsDecorated(true);
        view.setIndentation(16);
        ChannelItemDelegate delegate(&view);
        view.setItemDelegate(&delegate);
        view.resize(300, 180);
        for (int row = 0; row < model.rowCount(); ++row)
            model.setData(model.index(row, 0), SidebarItem::Channel, SidebarItem::KindRole);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        auto* viewport = view.viewport();
        const auto point = [&](int row) {
            return view.visualRect(model.index(row, 0)).center();
        };
        const auto color = [&](int row) {
            const auto image = viewport->grab().toImage();
            return image.pixelColor(point(row) * image.devicePixelRatio());
        };
        const auto checkEdges = [&](int row, QColor expected) {
            const auto image = viewport->grab().toImage();
            const int y = qRound(point(row).y() * image.devicePixelRatio());
            for (int x : {0, 15, 16, 18, image.width() - 1})
                QCOMPARE(image.pixelColor(x, y), expected);
        };
        for (bool compact : {true, false}) {
            delegate.compact = compact;
            view.scrollToTop();
            view.doItemsLayout();
            for (bool dark : {false, true}) {
                auto palette = view.palette();
                palette.setColor(QPalette::Base, dark ? Qt::black : Qt::white);
                palette.setColor(QPalette::Highlight, dark ? Qt::white : Qt::black);
                view.setPalette(palette);
                QTest::mouseMove(viewport, point(1));
                QTest::mouseMove(viewport, point(0));
                QTRY_VERIFY(color(0) != color(1));
                const QColor normal = color(1);
                const QColor hover = color(0);
                checkEdges(0, hover);
                QVERIFY(qAbs(hover.red() - normal.red()) >= 29);
                QVERIFY(qAbs(hover.red() - normal.red()) <= 32);
                QTest::mouseMove(viewport, point(1));
                QTRY_COMPARE(color(0), normal);
                QCOMPARE(color(1), hover);
                view.setCurrentIndex(model.index(1, 0));
                const QColor selected = color(1);
                checkEdges(1, selected);
                const QColor focus("#708090");
                auto* vim = VimOptions::enabled();
                const auto previous = vim->value();
                for (bool enabled : {false, true}) {
                    vim->setValue(enabled);
                    const QScopedValueRollback<SelectionColors> restoreSelection(selectionColors());
                    selectionColors().menu = focus;
                    const auto image = viewport->grab().toImage();
                    vim->setValue(previous);
                    const auto scale = image.devicePixelRatio();
                    const int y = qRound(point(1).y() * scale);
                    const int inset = enabled ? VimOptions::ZoneBorderWidth : 0;
                    const int start = image.width() - qRound((4 + inset) * scale);
                    const int end = image.width() - qRound(inset * scale);
                    QCOMPARE(image.pixelColor(0, y), focus);
                    QCOMPARE(image.pixelColor(start - 1, y), focus);
                    QCOMPARE(image.pixelColor(start, y), palette.color(QPalette::Highlight));
                    QCOMPARE(image.pixelColor(end - 1, y), palette.color(QPalette::Highlight));
                    if (enabled) QCOMPARE(image.pixelColor(end, y), focus);
                }
                view.moveHighlight(-1);
                QCOMPARE(view.highlightedIndex(), model.index(0, 0));
                checkEdges(0, hover);
                checkEdges(1, selected);
                view.clearHighlight();
                QTest::mouseMove(viewport, point(0));
                QTRY_COMPARE(color(1), selected);
                view.clearSelection();
                view.topLevelItem(0)->setFlags(model.flags(model.index(0, 0)) & ~Qt::ItemIsEnabled);
                QCOMPARE(color(0), normal);
                view.topLevelItem(0)->setFlags(model.flags(model.index(0, 0)) | Qt::ItemIsEnabled);
                QCOMPARE(color(0), hover);
                view.scrollTo(model.index(3, 0), QAbstractItemView::PositionAtTop);
                QTest::mouseMove(viewport, point(4));
                QCOMPARE(color(3), normal);
                QCOMPARE(color(4), hover);
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(viewport, &leave);
                QCOMPARE(color(4), normal);
                view.setCurrentIndex(model.index(0, 0));
                view.scrollTo(model.index(3, 0), QAbstractItemView::PositionAtTop);
                const auto first = view.visibleTarget(false);
                QVERIFY(first.row() > 0);
                view.moveHighlight(1);
                QCOMPARE(view.highlightedIndex(), first);
                view.clearHighlight();
                const auto last = view.indexAt({viewport->width()/2, viewport->height()-1});
                QVERIFY(last.isValid());
                view.moveHighlight(-1);
                QCOMPARE(view.highlightedIndex(), last);
                QCOMPARE(view.currentIndex(), model.index(0, 0));
                view.clearHighlight();
                view.clearSelection();
                view.scrollToTop();
            }
        }
    }

    void independentCompactOptions()
    {
        QListView tree, list;
        ChannelItemDelegate channels(&tree), activity(&list, ACTIVITY_COMPACT);
        auto* first = MLOptions::instance()->optionObject<bool>(SIDEBAR_COMPACT, true);
        auto* second = MLOptions::instance()->optionObject<bool>(ACTIVITY_COMPACT, ACTIVITY_COMPACT_DEFAULT);
        if (!MLOptions::instance()->contains(ACTIVITY_COMPACT))
            QVERIFY(!activity.compact);
        const auto savedFirst = first->value(), savedSecond = second->value();
        for (bool a : {true, false}) {
            for (bool b : {true, false}) {
                first->setValue(a);
                second->setValue(b);
                QCOMPARE(channels.compact, a);
                QCOMPARE(activity.compact, b);
            }
        }
        first->setValue(savedFirst);
        second->setValue(savedSecond);
    }

    void unreadColorAndThreadGlyph()
    {
        const auto saved = qApp->property(UnreadChannelProperty);
        for (bool compact : {true, false}) {
            const auto render = [compact](SidebarItem::Kind kind, bool selected = false, bool unread = true) {
                return renderItem(kind, BackendChannel::publicChannel, {}, unread, 0,
                                  Qt::black, selected, false, false, Qt::white, compact);
            };
            qApp->setProperty(UnreadChannelProperty, QColor(Qt::black));
            const auto channel = render(SidebarItem::Channel);
            const auto selected = render(SidebarItem::Channel, true);
            const auto thread = render(SidebarItem::Thread);
            const auto readThread = render(SidebarItem::Thread, false, false);
            const auto selectedThread = render(SidebarItem::Thread, true);
            qApp->setProperty(UnreadChannelProperty, QColor(Qt::red));
            const QRect glyph(0, 0, 30, channel.height());
            QVERIFY(channel.copy(glyph) != thread.copy(glyph));
            QVERIFY(channel.copy(glyph) != render(SidebarItem::Channel).copy(glyph));
            QCOMPARE(selected, render(SidebarItem::Channel, true));
            QCOMPARE(selectedThread, render(SidebarItem::Thread, true));
            const auto unreadThread = render(SidebarItem::Thread);
            QVERIFY(thread.copy(glyph) != unreadThread.copy(glyph));
            // Check the title independently of the balloon and expanded preview.
            const QRect title(60, 0, 180, compact ? 32 : 28);
            QCOMPARE(channel.copy(title), thread.copy(title));
            QCOMPARE(render(SidebarItem::Channel, false, false).copy(title), readThread.copy(title));
            QCOMPARE(selected.copy(title), selectedThread.copy(title));
            QVERIFY(thread.copy(title) != unreadThread.copy(title));
            QCOMPARE(readThread, render(SidebarItem::Thread, false, false));
        }
        qApp->setProperty(UnreadChannelProperty, saved);
    }

    void expandedPreviewResolvesAccountScopedEmoji()
    {
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        QImage red(16, 16, QImage::Format_RGB32);
        QImage green(16, 16, QImage::Format_RGB32);
        red.fill(Qt::red);
        green.fill(Qt::green);
        const auto redPath = cache.filePath(QStringLiteral("a.png"));
        const auto greenPath = cache.filePath(QStringLiteral("b.png"));
        QVERIFY(red.save(redPath));
        QVERIFY(green.save(greenPath));
        EmojiRegistry first, second;
        QSignalSpy requestedFirst(&first, &EmojiRegistry::customEmojiRequested);
        QSignalSpy requestedSecond(&second, &EmojiRegistry::customEmojiRequested);
        const auto name = QStringLiteral("preview_fixture");
        const auto shortcode = QStringLiteral(":preview_fixture:");
        QStandardItemModel model;
        for (const auto& id : {QStringLiteral("A"), QStringLiteral("B")}) {
            auto* item = new QStandardItem(QStringLiteral("User"));
            item->setData(SidebarItem::Channel, SidebarItem::KindRole);
            item->setData(BackendChannel::directChannel, SidebarItem::ChannelTypeRole);
            item->setData(id, SidebarItem::AccountIdRole);
            model.appendRow(item);
        }
        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate;
        delegate.compact = false;
        QString preview = shortcode;
        delegate.conversationPreview = [&](const QModelIndex&) { return preview; };
        delegate.previewEmojiRegistry = [&](const QModelIndex& index) {
            return index.data(SidebarItem::AccountIdRole).toString() == QStringLiteral("A")
                ? &first : &second;
        };
        QStyleOptionViewItem option;
        option.initFrom(&view);
        option.widget = &view;
        option.rect = QRect(0, 0, 240, 56);
        option.state = QStyle::State_Enabled;
        option.palette.setColor(QPalette::Base, Qt::white);
        option.palette.setColor(QPalette::Text, Qt::black);
        bool nested = false;
        const auto render = [&](int row, qreal scale = 1.0) {
            QImage image(option.rect.size() * scale, QImage::Format_RGB32);
            image.setDevicePixelRatio(scale);
            image.fill(Qt::white);
            QPainter painter(&image);
            const auto parent = model.index(row, 0);
            delegate.paint(&painter, option, nested ? model.index(0, 0, parent) : parent);
            painter.end();
            return image;
        };
        const auto colored = [](const QImage& image, bool red) {
            int count = 0;
            for (int y = 20; y < image.height(); ++y)
                for (int x = 48; x < image.width(); ++x) {
                    const auto color = image.pixelColor(x, y);
                    if (red ? color.red() > color.green() + 70
                            : color.green() > color.red() + 70)
                        ++count;
                }
            return count;
        };
        const auto unresolved = render(0);
        QCOMPARE(requestedFirst.size(), 1);
        QCOMPARE(requestedFirst.first().first().toString(), name);
        QCOMPARE(requestedSecond.size(), 0);
        QCOMPARE(colored(unresolved, true), 0);
        first.addCustomEmoji(name, redPath);
        second.addCustomEmoji(name, greenPath);
        QVERIFY(colored(render(0), true) > 0);
        QVERIFY(colored(render(1), false) > 0);
        QCOMPARE(colored(render(0), false), 0);
        QCOMPARE(colored(render(1), true), 0);
        QCOMPARE(requestedSecond.size(), 0);

        const auto cached = render(0);
        QCOMPARE(render(0), cached);
        first.addCustomEmoji(name, greenPath);
        QVERIFY(colored(render(0), false) > 0);
        first.addCustomEmoji(name, redPath);
        QCOMPARE(render(0), cached);
        QCOMPARE(requestedFirst.size(), 1);

        // Compare the original paint with the cached raster at fractional DPR.
        preview = QStringLiteral("A ") + shortcode + QStringLiteral(" B");
        const auto original = render(0, 1.5);
        QVERIFY(colored(original, true) > 0);
        QCOMPARE(render(0, 1.5), original);
        QCOMPARE(requestedFirst.size(), 1);

        // Unknown, protected and off-preview tokens stay literal.
        preview = QStringLiteral("`:protected_fixture:`");
        render(0);
        QCOMPARE(requestedFirst.size(), 1);
        preview = QStringLiteral(":smile:");
        render(0);
        QCOMPARE(requestedFirst.size(), 1); // Built-ins never need the server.
        preview = QStringLiteral(":compact_fixture:");
        delegate.compact = true;
        render(0);
        QCOMPARE(requestedFirst.size(), 1);

        nested = true;
        for (int row = 0; row < 2; ++row) {
            auto* child = new QStandardItem(shortcode + QStringLiteral(" :unknown_fixture:"));
            child->setData(SidebarItem::Thread, SidebarItem::KindRole);
            child->setData(model.item(row)->data(SidebarItem::AccountIdRole), SidebarItem::AccountIdRole);
            model.item(row)->appendRow(child);
        }
        QVERIFY(colored(render(0), true) > 0);
        QVERIFY(colored(render(1), false) > 0);
        QCOMPARE(requestedFirst.size(), 1);
        QCOMPARE(requestedSecond.size(), 0);
    }

    void expandedRowsReserveTwoLinesOnlyForConversations()
    {
        QStandardItemModel model;
        for (auto kind : {SidebarItem::Channel, SidebarItem::Thread, SidebarItem::Category}) {
            auto* item = new QStandardItem(QStringLiteral("row"));
            item->setData(kind, SidebarItem::KindRole);
            model.appendRow(item);
        }
        QListView view;
        view.setModel(&model);
        QStyleOptionViewItem option;
        option.initFrom(&view);
        option.widget = &view;
        option.font.setPixelSize(18);
        ChannelItemDelegate delegate(&view);
        delegate.compact = true;
        const auto height = [&](int row) { return delegate.sizeHint(option, model.index(row, 0)).height(); };
        const int before = height(0);
        const int category = height(2);
        delegate.compact = false;
        QVERIFY(height(0) > before);
        QCOMPARE(height(1), height(0));
        QCOMPARE(height(2), category);
    }

    void expandedThreadSeparatesTitleAndRootAndEnlargesIcon()
    {
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("Channel A — Topic — Message A"));
        item->setData(SidebarItem::Thread, SidebarItem::KindRole);
        item->setData(QStringLiteral("Channel A — Topic"), SidebarItem::ThreadTitleRole);
        item->setData(QStringLiteral("Message A"), SidebarItem::ThreadSnippetRole);
        item->setIcon(ChannelIcons::thread());
        model.appendRow(item);
        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate(&view, ACTIVITY_COMPACT);
        delegate.compact = false;
        QStyleOptionViewItem option;
        option.initFrom(&view);
        option.widget = &view;
        option.rect = QRect(0, 0, 440, 64);
        option.palette.setColor(QPalette::Text, Qt::black);
        const auto render = [&] {
            QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            delegate.paint(&painter, option, model.index(0, 0));
            painter.end();
            return image;
        };
        const auto first = render();
        QVERIFY(first.pixelColor(41, 32) != first.pixelColor(45, 32));
        item->setText(QStringLiteral("Channel A — Topic — Other"));
        item->setData(QStringLiteral("Other"), SidebarItem::ThreadSnippetRole);
        const auto second = render();
        item->setData(QStringLiteral("account-a"), SidebarItem::AccountIdRole);
        item->setData(QStringLiteral("channel-a"), SidebarItem::ChannelIdRole);
        item->setData(QStringLiteral("root-a"), SidebarItem::ThreadIdRole);
        const auto saved = Aliases::Store::instance().snapshot();
        const auto restore = qScopeGuard([&] { Aliases::Store::instance().replace(saved); });
        Aliases::Store::instance().save(Aliases::key("account-a", "channel-a", "root-a"), "Alias A");
        const auto aliased = render();
        QVERIFY(aliased.copy(52, 0, 380, 32) != second.copy(52, 0, 380, 32));
        // The underline occupies the interline gap above the preview.
        QCOMPARE(aliased.copy(52, 35, 380, 29), second.copy(52, 35, 380, 29));
        Aliases::Store::instance().replace(saved);
        QCOMPARE(render(), second);
        QCOMPARE(first.copy(52, 0, 380, 32), second.copy(52, 0, 380, 32));
        QVERIFY(first.copy(52, 32, 380, 32) != second.copy(52, 32, 380, 32));
        item->setData(SidebarItem::Channel, SidebarItem::KindRole);
        const auto emptyChannel = render();
        delegate.conversationPreview = [](const QModelIndex&) { return QStringLiteral(" "); };
        QVERIFY(emptyChannel.copy(52, 32, 380, 32) != render().copy(52, 32, 380, 32));
    }

    void expandedBadgesTrackPaletteAndSelection()
    {
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("Channel A"));
        model.appendRow(item);
        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate(&view);
        delegate.compact = false;
        QStyleOptionViewItem option;
        option.initFrom(&view);
        option.widget = &view;
        option.rect = QRect(0, 0, 240, 64);
        for (auto type : {BackendChannel::privateChannel, BackendChannel::groupChannel,
                          BackendChannel::unknown}) {
            const bool thread = type == BackendChannel::unknown;
            item->setData(thread ? SidebarItem::Thread : SidebarItem::Channel, SidebarItem::KindRole);
            item->setData(int(type), SidebarItem::ChannelTypeRole);
            // Keep the same icon while the palette changes, as in an open view.
            item->setIcon(thread ? ChannelIcons::thread() : ChannelIcons::conversation(type));
            auto schemes = AppearanceCatalog::builtinIds();
            schemes.append(QStringLiteral("pale-selection"));
            schemes.append(QStringLiteral("dark-selection"));
            for (const auto& id : schemes) {
                option.palette = AppearancePalette::builtinForScheme(id).widgetPalette();
                if (id == QStringLiteral("pale-selection")) {
                    option.palette.setColor(QPalette::Highlight, QColor(211, 227, 245));
                    option.palette.setColor(QPalette::HighlightedText, QColor(24, 40, 62));
                } else if (id == QStringLiteral("dark-selection")) {
                    option.palette.setColor(QPalette::Highlight, QColor(12, 15, 19));
                    option.palette.setColor(QPalette::HighlightedText, Qt::white);
                }
                view.viewport()->setBackgroundRole(QPalette::Base);
                view.viewport()->setPalette(option.palette);
                for (int state = 0; state < 4; ++state) {
                    item->setData(state == 1, SidebarItem::UnreadRole);
                    item->setData(state == 2, SidebarItem::MutedRole);
                    option.state = QStyle::State_Enabled;
                    if (state == 3) option.state |= QStyle::State_Selected;
                    QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
                    image.fill(view.viewport()->palette().color(QPalette::Base));
                    QPainter painter(&image);
                    delegate.paint(&painter, option, model.index(0, 0));
                    painter.end();
                    const QColor row = image.pixelColor(48, 31);
                    const QColor disc = image.pixelColor(26, 15);
                    const auto context = QStringLiteral("%1 type=%2 state=%3").arg(id).arg(int(type)).arg(state);
                    QVERIFY2(AppearancePalette::contrastRatio(row, disc) > 1.08, qPrintable(context));
                    QCOMPARE(image.pixelColor(9, 14), row);
                    QCOMPARE(image.pixelColor(26, 46), disc);
                    // Keep clear space beside the balloon and above the lock.
                    QCOMPARE(image.pixelColor(14, 31), disc);
                    QCOMPARE(image.pixelColor(26, 20), disc);
                    qreal contrast = 1;
                    for (int y = 18; y <= 44; ++y)
                        for (int x = 13; x <= 38; ++x)
                            contrast = qMax(contrast, AppearancePalette::contrastRatio(
                                image.pixelColor(x, y), disc));
                    QVERIFY2(contrast >= 3.0, qPrintable(context));
                }
            }
        }
    }

    void hoverStartsOnlyInStatusEmojiRect()
    {
        if (!QImageReader::supportedImageFormats().contains("gif"))
            QSKIP("Qt GIF plugin unavailable");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("animated.png"));
        QVERIFY(AnimatedEmojiFixture::write(path));
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("User A"));
        item->setData(SidebarItem::Channel, SidebarItem::KindRole);
        item->setData(BackendChannel::directChannel, SidebarItem::ChannelTypeRole);
        QPixmap avatar(24, 24);
        avatar.fill(Qt::black);
        item->setIcon(QIcon(avatar));
        QPixmap still(18, 18);
        still.fill(Qt::magenta);
        item->setData(still, SidebarItem::CustomStatusEmojiRole);
        item->setData(path, SidebarItem::CustomStatusImageSourceRole);
        model.appendRow(item);

        QListView view;
        view.resize(320, 200);
        view.setModel(&model);
        auto* delegate = new ChannelItemDelegate(&view);
        view.setItemDelegate(delegate);
        view.show();
        QCoreApplication::processEvents();
        const auto index = model.index(0, 0);
        const auto rect = view.visualRect(index);
        QVERIFY(!rect.isEmpty());
        QStyleOptionViewItem option;
        option.initFrom(&view);
        option.widget = &view;
        option.rect = rect;
        option.state = QStyle::State_Enabled;
        QImage image(view.viewport()->size(), QImage::Format_ARGB32_Premultiplied);
        const auto paint = [&] {
            image.fill(Qt::white);
            QPainter painter(&image);
            delegate->paint(&painter, option, index);
        };
        paint();
        QRect emoji;
        for (int y = rect.top(); y <= rect.bottom(); ++y)
            for (int x = rect.left(); x <= rect.right() && x < image.width(); ++x)
                if (image.rect().contains(x, y) && image.pixelColor(x, y) == QColor(Qt::magenta))
                    emoji = emoji.united(QRect(x, y, 1, 1));
        QVERIFY(!emoji.isEmpty());

        auto& scheduler = ITEAnimationScheduler::instance();
        const int baseline = scheduler.subscriptionCount();
        const auto move = [&](const QPoint& point) {
            QMouseEvent event(QEvent::MouseMove, QPointF(point), QPointF(point),
                              Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(view.viewport(), &event);
            paint();
        };
        move(QPoint(rect.left() + 2, rect.center().y()));
        QCOMPARE(scheduler.subscriptionCount(), baseline);
        move(emoji.center());
        QCOMPARE(scheduler.subscriptionCount(), baseline + 1);
        move(QPoint(rect.left() + 2, rect.center().y()));
        QCOMPARE(scheduler.subscriptionCount(), baseline);
        move(emoji.center());
        QCOMPARE(scheduler.subscriptionCount(), baseline + 1);
        model.removeRow(0);
        QCOMPARE(scheduler.subscriptionCount(), baseline);
    }

    void categoryUppercaseIsPresentationOnly()
    {
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("Group A"));
        item->setData(SidebarItem::Category, SidebarItem::KindRole);
        model.appendRow(item);
        QStyleOptionViewItem option;
        TestableChannelItemDelegate delegate;
        delegate.initStyleOption(&option, item->index());
        QVERIFY(option.font.bold());
        QCOMPARE(option.text, QStringLiteral("GROUP A"));
        option.rect = QRect(0, 0, 260, 40);
        const auto paint = [&](QStyle::State state) {
            QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            option.state = state | QStyle::State_Enabled;
            delegate.paint(&painter, option, item->index());
            return image;
        };
        for (bool compact : {true, false}) {
            delegate.compact = compact;
            for (bool dark : {false, true}) {
                const QColor text = dark ? QColor(240, 240, 240) : QColor(24, 24, 24);
                option.palette.setColor(QPalette::Base, dark ? Qt::black : Qt::white);
                const QColor accent = dark ? QColor(120, 180, 250) : QColor(20, 80, 170);
                option.palette.setColor(QPalette::Highlight, accent);
                option.palette.setColor(QPalette::Text, text);
                const auto idle = paint({});
                const auto hover = paint(QStyle::State_MouseOver);
                QVERIFY(hover != idle);
                QCOMPARE(hover.pixelColor(1, 1).alpha(), 0);
                QCOMPARE(paint(QStyle::State_Selected | QStyle::State_HasFocus), idle);
                QCOMPARE(paint(QStyle::State_MouseOver | QStyle::State_Sunken), hover);
                item->setData(true, SidebarItem::MutedRole);
                const auto peakAlpha = [](const QImage& image) {
                    int peak = 0;
                    for (int y = 0; y < image.height(); ++y)
                        for (int x = 0; x < image.width(); ++x)
                            peak = qMax(peak, qAlpha(image.pixel(x, y)));
                    return peak;
                };
                const int muted = peakAlpha(paint({}));
                QVERIFY(muted > 0 && muted < peakAlpha(idle));
                QVERIFY(peakAlpha(paint(QStyle::State_MouseOver)) < peakAlpha(hover));
                item->setData(false, SidebarItem::MutedRole);
                option.palette.setColor(QPalette::Text, accent);
                QCOMPARE(paint({}), hover);
            }
        }
        QCOMPARE(item->text(), QStringLiteral("Group A"));
    }

    void savedSearchIconUsesLivePaletteAndSelection()
    {
        for (bool selected : {false, true}) {
            for (const QColor& color : {QColor(210, 230, 250), QColor(32, 48, 72)}) {
                const auto image = renderItem(SidebarItem::VirtualDestination, 0, {}, false,
                                              SidebarItem::SavedSearchDestination, color, selected);
                QColor expected = color;
#ifdef Q_OS_WIN
                // The delegate deliberately substitutes contrast-safe native
                // selection colors on Windows; verify that effective palette.
                if (selected)
                    expected = color.lightness() > 128 ? QColor(250, 250, 252) : QColor(24, 40, 62);
#endif
                int matching = 0;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 4; x < 28; ++x) {
                        const auto pixel = image.pixelColor(x, y);
                        if (pixel.alpha() > 180 && qAbs(pixel.red() - expected.red()) < 8
                            && qAbs(pixel.green() - expected.green()) < 8
                            && qAbs(pixel.blue() - expected.blue()) < 8)
                            ++matching;
                    }
                }
                QVERIFY(matching > 4);
            }
        }
    }

    void channelOpacityMatchesMattermost()
    {
        struct State {
            bool unread;
            bool muted;
            bool mentioned;
            qreal opacity;
        };
        const State states[] = {
            {false, false, false, 0.64},
            {true, false, false, 1.0},
            {false, true, false, 0.256},
            {true, true, false, 0.4},
            {false, false, true, 1.0},
            {false, true, true, 0.4},
        };
        for (bool dark : {false, true}) {
            const QColor foreground = dark ? QColor(240, 240, 240) : QColor(16, 16, 16);
            const QColor background = dark ? QColor(32, 32, 32) : QColor(224, 224, 224);
            for (const auto& state : states) {
                const auto image = renderItem(SidebarItem::Channel,
                    BackendChannel::publicChannel, {}, state.unread, 0,
                    foreground, false, state.muted, state.mentioned, background);
                const int expected = qRound(qAbs(foreground.red() - background.red()) * state.opacity);
                int nameContrast = 0;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 40; x < 195; ++x) {
                        nameContrast = qMax(nameContrast,
                            qAbs(qGray(image.pixel(x, y)) - background.red()));
                    }
                }
                // Allow for platform font rasterization, but reject an
                // incorrect opacity even when the palette's disabled role varies.
                QVERIFY(qAbs(nameContrast - expected) <= 12);
                const int iconContrast = qAbs(qGray(image.pixel(18, 16)) - background.red());
                QVERIFY(qAbs(iconContrast - expected) <= 2);
            }
        }
    }

    void sidebarRowsShareHeightForNormalAndLargeFonts()
    {
        QStandardItemModel model;
        const SidebarItem::Kind kinds[] = {
            SidebarItem::Category, SidebarItem::Channel, SidebarItem::Thread,
            SidebarItem::VirtualDestination, SidebarItem::AccountRoot,
            SidebarItem::SharedConversations, SidebarItem::Channel,
            SidebarItem::Channel, SidebarItem::Channel
        };
        for (const auto kind : kinds) {
            auto* item = new QStandardItem(QStringLiteral("Sidebar item"));
            item->setData(kind, SidebarItem::KindRole);
            if (kind == SidebarItem::Category || kind == SidebarItem::AccountRoot
                || kind == SidebarItem::SharedConversations) {
                QFont bold;
                bold.setBold(true);
                item->setFont(bold);
                item->setData(true, SidebarItem::CategoryMenuRole);
            }
            model.appendRow(item);
        }
        // The last three rows are the largest decoration case: a DM
        // with avatar and presence, with and without unread bold text.
        QPixmap avatar(24, 24);
        avatar.fill(Qt::blue);
        for (int row = model.rowCount() - 3; row < model.rowCount(); ++row) {
            auto* user = model.item(row);
            user->setText(QStringLiteral("User A"));
            user->setIcon(QIcon(avatar));
            user->setData(BackendChannel::directChannel, SidebarItem::ChannelTypeRole);
            if (row != model.rowCount() - 3)
                user->setData(QStringLiteral("online"), SidebarItem::PresenceRole);
            if (row == model.rowCount() - 1)
                user->setData(true, SidebarItem::UnreadRole);
        }
        auto* team = new QStandardItem(QStringLiteral("Team A"));
        team->setData(SidebarItem::Team, SidebarItem::KindRole);
        model.appendRow(team);
        auto* divider = new QStandardItem;
        divider->setData(true, SidebarItem::QueueDividerRole);
        model.appendRow(divider);

        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate;
        for (const int pixels : {14, 40}) {
            QFont font = view.font();
            font.setPixelSize(pixels);
            view.setFont(font);
            QStyleOptionViewItem option;
            option.initFrom(&view);
            option.font = view.font();
            option.widget = &view;
            font.setBold(false);
            QFont bold = font;
            bold.setBold(true);
            const int expected = qMax(32, qMax(QFontMetrics(font).height(),
                                               QFontMetrics(bold).height()) + 8);
            for (int row = 0; row < model.rowCount() - 2; ++row) {
                auto* item = model.item(row);
                // Keep the font size identical across the normal and bold
                // rows, as it is in the sidebar.
                QFont rowFont = font;
                rowFont.setBold(item->font().bold());
                item->setFont(rowFont);
                QCOMPARE(delegate.sizeHint(option, model.index(row, 0)).height(), expected);
            }
            QCOMPARE(delegate.sizeHint(option, team->index()).height(), 0);
            QCOMPARE(delegate.sizeHint(option, divider->index()).height(), 17);

            const QModelIndex category = model.index(0, 0);
            delegate.setDragGap(category, 12, 8);
            QCOMPARE(delegate.sizeHint(option, category).height(), expected + 20);
            delegate.setDragCollapse(category, 1.0);
            QCOMPARE(delegate.sizeHint(option, category).height(), 20);
            delegate.clearDragGeometry();
            QCOMPARE(delegate.sizeHint(option, category).height(), expected);
        }
    }

    void ignoresPresenceForNonUserRows()
    {
        const auto publicWithPresence = renderItem(SidebarItem::Channel,
                                                   BackendChannel::publicChannel,
                                                   QStringLiteral("online"));
        const auto publicWithoutPresence = renderItem(SidebarItem::Channel,
                                                      BackendChannel::publicChannel,
                                                      QString());
        QVERIFY(publicWithPresence == publicWithoutPresence);

        const auto privateWithPresence = renderItem(SidebarItem::Channel,
                                                    BackendChannel::privateChannel,
                                                    QStringLiteral("away"));
        const auto privateWithoutPresence = renderItem(SidebarItem::Channel,
                                                       BackendChannel::privateChannel,
                                                       QString());
        QVERIFY(privateWithPresence == privateWithoutPresence);

        const auto groupWithPresence = renderItem(SidebarItem::Channel,
                                                  BackendChannel::groupChannel,
                                                  QStringLiteral("dnd"));
        const auto groupWithoutPresence = renderItem(SidebarItem::Channel,
                                                     BackendChannel::groupChannel,
                                                     QString());
        QVERIFY(groupWithPresence == groupWithoutPresence);
    }

    void unreadRoleMakesConversationVisuallyBold()
    {
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("conversation"));
        item->setData(SidebarItem::Channel, SidebarItem::KindRole);
        item->setData(BackendChannel::publicChannel, SidebarItem::ChannelTypeRole);
        model.appendRow(item);

        QListView view;
        view.setModel(&model);
        TestableChannelItemDelegate delegate;

        QStyleOptionViewItem readOption;
        readOption.initFrom(&view);
        delegate.initStyleOption(&readOption, model.index(0, 0));
        QVERIFY(!readOption.font.bold());

        item->setData(true, SidebarItem::UnreadRole);
        QStyleOptionViewItem unreadOption;
        unreadOption.initFrom(&view);
        delegate.initStyleOption(&unreadOption, model.index(0, 0));
        QVERIFY(unreadOption.font.bold());

        item->setData(false, SidebarItem::UnreadRole);
        item->setData(true, SidebarItem::MentionedRole);
        QStyleOptionViewItem mentionedOption;
        mentionedOption.initFrom(&view);
        delegate.initStyleOption(&mentionedOption, model.index(0, 0));
        QVERIFY(mentionedOption.font.bold());
    }

    void dragGapParticipatesInRowGeometry()
    {
        QStandardItemModel model;
        auto* item = new QStandardItem(QStringLiteral("conversation"));
        item->setData(SidebarItem::Channel, SidebarItem::KindRole);
        model.appendRow(item);

        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate;
        QStyleOptionViewItem option;
        option.initFrom(&view);

        const QModelIndex index = model.index(0, 0);
        QCOMPARE(delegate.sizeHint(option, index).height(), 32);

        QSignalSpy semanticChanges(&model, &QAbstractItemModel::dataChanged);
        ChannelItemDelegate secondView;
        delegate.setDragGap(index, 12, 8);
        QCOMPARE(delegate.sizeHint(option, index).height(), 52);

        delegate.setDragCollapse(index, 0.5);
        QCOMPARE(delegate.sizeHint(option, index).height(), 36);
        QCOMPARE(secondView.sizeHint(option, index).height(), 32);
        QCOMPARE(semanticChanges.count(), 0);
        delegate.clearDragGeometry();
        QCOMPARE(delegate.sizeHint(option, index).height(), 32);
    }

    void sourceCollapseAndExternalGapConserveExtent()
    {
        QStandardItemModel model;
        auto* source = new QStandardItem(QStringLiteral("source"));
        source->setData(SidebarItem::Channel, SidebarItem::KindRole);
        auto* target = new QStandardItem(QStringLiteral("target"));
        target->setData(SidebarItem::Channel, SidebarItem::KindRole);
        model.appendRow(source);
        model.appendRow(target);

        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate;
        QStyleOptionViewItem option;
        option.initFrom(&view);

        const QModelIndex sourceIndex = model.index(0, 0);
        const QModelIndex targetIndex = model.index(1, 0);
        QCOMPARE(delegate.sizeHint(option, sourceIndex).height(), 32);
        QCOMPARE(delegate.sizeHint(option, targetIndex).height(), 32);

        for (int step = 0; step <= 4; ++step) {
            const qreal progress = step / 4.0;
            delegate.setDragCollapse(sourceIndex, progress);
            delegate.setDragGap(targetIndex, qRound(32 * progress), 0);
            QCOMPARE(delegate.sizeHint(option, sourceIndex).height()
                         + delegate.sizeHint(option, targetIndex).height(),
                     64);
        }

        QCOMPARE(delegate.sizeHint(option, sourceIndex).height(), 0);
        QCOMPARE(delegate.sizeHint(option, targetIndex).height(), 64);
    }

    void adjacentPlaceholderPreservesCombinedExtent()
    {
        QStandardItemModel model;
        auto* source = new QStandardItem(QStringLiteral("source"));
        source->setData(SidebarItem::Channel, SidebarItem::KindRole);
        auto* neighbour = new QStandardItem(QStringLiteral("neighbour"));
        neighbour->setData(SidebarItem::Channel, SidebarItem::KindRole);
        model.appendRow(source);
        model.appendRow(neighbour);

        QListView view;
        view.setModel(&model);
        ChannelItemDelegate delegate;
        QStyleOptionViewItem option;
        option.initFrom(&view);

        const QModelIndex sourceIndex = model.index(0, 0);
        const QModelIndex neighbourIndex = model.index(1, 0);
        const int sourceHeight = delegate.sizeHint(option, sourceIndex).height();
        const int neighbourHeight = delegate.sizeHint(option, neighbourIndex).height();
        QCOMPARE(sourceHeight + neighbourHeight, 64);

        delegate.setDragCollapse(sourceIndex, 1.0);
        delegate.setDragGap(neighbourIndex, sourceHeight, 0);
        QCOMPARE(delegate.sizeHint(option, sourceIndex).height(), 0);
        QCOMPARE(delegate.sizeHint(option, neighbourIndex).height(), 64);
        QCOMPARE(delegate.sizeHint(option, sourceIndex).height()
                     + delegate.sizeHint(option, neighbourIndex).height(),
                 64);
    }

    void directAvatarIsRoundBeforePresenceArrives()
    {
        for (bool compact : {true, false}) {
            const auto render = [compact](const QString& status) {
                return renderItem(SidebarItem::Channel, BackendChannel::directChannel, status,
                                  false, 0, Qt::red, false, false, false, Qt::white, compact);
            };
            const auto pending = render({});
            const auto online = render(QStringLiteral("online"));
            const int extent = compact ? 24 : 36;
            const int top = pending.rect().center().y() - extent / 2;
            QCOMPARE(pending.pixelColor(9, top + 1), pending.pixelColor(6, top + 1));
            // A smaller square inside the clip also has empty corners and a filled center.
            QCOMPARE(pending.pixelColor(10, top + extent / 2), QColor(Qt::red));
            QCOMPARE(pending.pixelColor(8 + extent / 2, top + 2), QColor(Qt::red));
            QCOMPARE(pending.pixelColor(8 + extent / 2, top + extent / 2), QColor(Qt::red));
            // The presence badge changes only the bottom right.
            const QRect upper(8, top, extent, extent / 2);
            QCOMPARE(pending.copy(upper), online.copy(upper));
            QVERIFY(online != pending);
        }
    }

    void rendersVirtualDestinationAsConversationRow()
    {
        const auto channel = renderItem(SidebarItem::Channel,
                                        BackendChannel::directChannel,
                                        QString());
        const auto destination = renderItem(SidebarItem::VirtualDestination,
                                            BackendChannel::directChannel,
                                            QString());
        // Read conversations are deliberately dimmer than virtual destinations.
        // Their avatar/presence rendering must still be identical.
        QVERIFY(destination != channel);
        QCOMPARE(destination.copy(0, 0, 32, destination.height()),
                 channel.copy(0, 0, 32, channel.height()));
    }

    void rendersVirtualDirectDestinationWithSamePresenceChrome()
    {
        const auto channel = renderItem(SidebarItem::Channel,
                                        BackendChannel::directChannel,
                                        QStringLiteral("online"));
        const auto destination = renderItem(SidebarItem::VirtualDestination,
                                            BackendChannel::directChannel,
                                            QStringLiteral("online"));
        // Read conversations are deliberately dimmer than virtual destinations.
        // Their avatar/presence rendering must still be identical.
        QVERIFY(destination != channel);
        QCOMPARE(destination.copy(0, 0, 32, destination.height()),
                 channel.copy(0, 0, 32, channel.height()));
    }
};

QTEST_MAIN(SidebarItemDelegateTest)

#include "SidebarItemDelegateTest.moc"
