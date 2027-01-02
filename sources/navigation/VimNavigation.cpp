#include "NavigationUiController.h"
#include "NavigationTabBar.h"
#include "VimOptions.h"
#include "ui/ShortcutBindings.h"
#include "ui/FocusColor.h"
#include "ui/ApplicationAppearance.h"
#include "ui/WindowCorners.h"
#include "ui/ThemeIconWidgets.h"
#include "LinkHints.h"
#include "backend/PostProps.h"
#include "mainwindow.h"
#include "post-collection/PostCollectionView.h"
#include "widgets/InteractiveTextEdit.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/SidebarItem.h"
#include "chat-area/ChatArea.h"
#include "chat-area/FormattingToolbarOverlay.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/outgoing-post/OutgoingPostCreator.h"
#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <utility>

namespace Mattermost {
namespace {
class ZoneFrame final : public QWidget {
public:
    static QWidget* outlineParent(QWidget* target)
    {
        if (auto* page = qobject_cast<PostCollectionView*>(target->parentWidget())) {
            if (target == page->vimList()) {
                if (auto* chat = qobject_cast<ChatArea*>(page->parentWidget())) return chat;
                return page;
            }
        }
        if (qobject_cast<ChatLogWidget*>(target) || qobject_cast<OutgoingPostCreator*>(target)) {
            for (auto* parent = target->parentWidget(); parent; parent = parent->parentWidget())
                if (qobject_cast<ChatArea*>(parent)) return parent;
        }
        return target;
    }
    ZoneFrame(QWidget* target, QWidget* sidebarContainer, WindowCorners* corners)
        : QWidget(sidebarContainer ? sidebarContainer : outlineParent(target)), zone(target), rounding(corners)
    {
        if (auto* editor = qobject_cast<OutgoingPostCreator*>(target)) {
            caretWidth = editor->cursorWidth();
            connect(editor, &OutgoingPostCreator::typingRequested, this, [this] {
                pending = QKeySequence();
                setTyping(true);
                refresh();
            });
            boundsTimer.setSingleShot(true);
            connect(&boundsTimer, &QTimer::timeout, this, &ZoneFrame::updateBounds);
            composerArea = qobject_cast<ChatArea*>(parentWidget());
            if (composerArea) {
                if (auto* overlay = composerArea->findChild<FormattingToolbarOverlay*>(QString(), Qt::FindDirectChildrenOnly))
                    formattingPanel = overlay->panel();
                // Keep the mode label above the panel, clear of the editor and buttons.
                composerBadge = new QLabel(parentWidget());
                composerBadge->setAttribute(Qt::WA_TransparentForMouseEvents);
                composerBadge->setBackgroundRole(QPalette::Highlight);
                composerBadge->setForegroundRole(QPalette::HighlightedText);
                composerBadge->setAutoFillBackground(true);
                composerBadge->setContentsMargins(6, 1, 6, 1);
                composerBadge->setTextFormat(Qt::PlainText);
                composerBadge->hide();
            }
        }
        if (rounding) rounding->watchFocusFrame(this);
        followApplicationAppearance(this, [this] { update(); });
        setObjectName(QStringLiteral("vimZone"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        updateBounds();
        show();
    }
    ~ZoneFrame() override
    {
        setTyping(true);
        delete composerBadge.data();
    }

    int caretWidth = 0;
    void setTyping(bool enabled)
    {
        typing = enabled;
        if (auto* editor = qobject_cast<OutgoingPostCreator*>(zone.data())) {
            editor->setCursorWidth(enabled ? caretWidth : 0);
            editor->viewport()->update();
        }
    }

    // Keep keyboard focus on the actual editor or timeline.
    QPointer<QWidget> zone;
    QPointer<WindowCorners> rounding;
    QPointer<ChatArea> composerArea;
    QPointer<QWidget> formattingPanel;
    QPointer<QLabel> composerBadge;
    QString modeText() const
    {
        return typing ? QStringLiteral("INSERT") : pending.toString(QKeySequence::NativeText);
    }
    void refresh()
    {
        if (composerBadge) {
            composerBadge->setText(modeText());
            composerBadge->adjustSize();
            int top = y();
            if (formattingPanel && formattingPanel->parentWidget() == composerArea && formattingPanel->isVisible())
                top = qMin(top, formattingPanel->y());
            composerBadge->move(qMax(0, geometry().right() - composerBadge->width()), qMax(0, top - composerBadge->height()));
            composerBadge->setVisible(typing || !pending.isEmpty());
        }
        update();
    }
    QTimer boundsTimer;
    void updateBounds()
    {
        if (!zone) return;
        auto bounds = parentWidget()->rect();
        if (composerArea) {
            // The chat layout already provides the outer margins and row spacing.
            bounds.setTop(qMax(0, composerArea->composerFocusBounds().top()
                                   - composerArea->layout()->spacing()));
        } else if (zone != parentWidget() && parentWidget()->isAncestorOf(zone)) {
            const QRect target(zone->mapTo(parentWidget(), QPoint()), zone->size());
            if (qobject_cast<PostCollectionView*>(zone->parentWidget()))
                bounds.setTop(qMax(0, target.top() - parentWidget()->layout()->spacing()));
            if (qobject_cast<ChatArea*>(parentWidget()))
                bounds.setBottom(qMin(bounds.bottom(), target.bottom() + parentWidget()->layout()->spacing()));
            else if (!qobject_cast<PostCollectionView*>(parentWidget()))
                bounds.setBottom(target.bottom());
        }
        setGeometry(bounds);
        if (composerArea) refresh();
    }
    bool typing = false;
    QKeySequence pending;
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto& stroke = selectionColors().vimFocus;
        p.setPen(QPen(stroke.isValid() ? QBrush(stroke) : palette().highlight(),
                      VimOptions::ZoneBorderWidth, typing ? Qt::DashLine : Qt::SolidLine));
        constexpr int inset = VimOptions::ZoneBorderWidth / 2;
        const auto radii = rounding ? rounding->focusRadii(this, zone) : WindowCorners::Radii{};
        if (!radii.topLeft && !radii.topRight && !radii.bottomLeft && !radii.bottomRight) {
            p.drawRect(rect().adjusted(inset, inset, -inset, -inset));
        } else {
            p.save();
            p.setRenderHint(QPainter::Antialiasing);
            auto pen = p.pen();
            pen.setJoinStyle(Qt::MiterJoin);
            p.setPen(pen);
            const QRectF box = QRectF(rect()).adjusted(inset, inset, -inset, -inset);
            p.drawPath(WindowCorners::outline(box, radii, inset));
            p.restore();
        }
        if (!composerBadge && (!pending.isEmpty() || (typing && qobject_cast<OutgoingPostCreator*>(zone.data())))) {
            const int top = zone && zone != parentWidget() ? zone->mapTo(parentWidget(), QPoint()).y() - y() : 0;
            const auto text = modeText();
            const int w = qMin(width(), fontMetrics().horizontalAdvance(text) + 12);
            QRect badge(width() - w - 2, top + 2, w, fontMetrics().height() + 2);
            p.fillRect(badge, palette().highlight());
            p.setPen(palette().highlightedText().color());
            p.drawText(badge, Qt::AlignCenter, text);
        }
    }
};

struct Row {
    QPersistentModelIndex index;
    QPoint point;
    int kind;
    QString account, team, id, thread;
};
Row snapshot(SidebarTreeView* view, const QModelIndex& index)
{
    using namespace SidebarItem;
    return {index, view->visualRect(index).intersected(view->viewport()->rect()).center(),
        index.data(KindRole).toInt(), index.data(AccountIdRole).toString(), index.data(TeamIdRole).toString(),
        index.data(qobject_cast<ChannelTree*>(view) ? IdRole : ChannelIdRole).toString(),
        index.data(ThreadIdRole).toString()};
}

class SidebarHints final : public QWidget {
public:
    SidebarHints(SidebarTreeView* tree, bool reverse)
        : QWidget(tree->viewport()), view(tree), inverted(reverse)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setObjectName(QStringLiteral("vimSidebarHints"));
        const auto refresh = &SidebarHints::invalidate;
        connect(tree->verticalScrollBar(), &QScrollBar::valueChanged, this, refresh);
        connect(tree->model(), &QAbstractItemModel::modelReset, this, refresh);
        connect(tree->model(), &QAbstractItemModel::rowsInserted, this, refresh);
        connect(tree->model(), &QAbstractItemModel::rowsRemoved, this, refresh);
        connect(tree->model(), &QAbstractItemModel::rowsMoved, this, refresh);
        connect(tree->model(), &QAbstractItemModel::layoutChanged, this, refresh);
        connect(tree, &QTreeView::expanded, this, refresh);
        connect(tree, &QTreeView::collapsed, this, refresh);
        rebuild();
        show();
    }
    bool dirty = false;
    void invalidate()
    {
        if (dirty) return;
        dirty = true;
        rows.clear();
        update();
        QTimer::singleShot(0, this, &SidebarHints::rebuild);
    }
    void rebuild()
    {
        setGeometry(parentWidget()->rect());
        dirty = false;
        // Keep the first labels available for conversations, including search results.
        QVector<Row> categories;
        const bool channels = qobject_cast<ChannelTree*>(view) != nullptr;
        for (auto index = view->visibleTarget(channels); index.isValid(); index = view->visibleTarget(channels, index)) {
            auto row = snapshot(view, index);
            (SidebarItem::isCategory(row.kind) ? categories : rows).append(std::move(row));
        }
        rows += categories;
        hints = LinkHints(int(rows.size()),
                          VimOptions::reservedHintLetter(Shortcuts::sequence(Shortcuts::Switch)));
        update();
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setPen(Qt::black);
        p.setBrush(QColor(255,216,64));
        for (int i = 0; i < rows.size(); ++i) {
            if (!hints.matches(i)) continue;
            const auto label = QString::fromStdString(hints.label(i)).mid(hints.typed());
            QRect badge(6, rows[i].point.y()-fontMetrics().height()/2,
                        fontMetrics().horizontalAdvance(label)+10, fontMetrics().height()+2);
            p.drawRoundedRect(badge, 3, 3);
            p.drawText(badge, Qt::AlignCenter, label);
        }
    }
    SidebarTreeView* view;
    bool inverted;
    QVector<Row> rows;
    LinkHints hints{0};
};


}

class VimNavigation final : public QObject {
    NavigationUiController& nav;
    MainWindow& win;
    QPointer<ZoneFrame> frame;
    QPointer<SidebarHints> sidebarHints;
    unsigned focusRevision = 0;
    QPointer<QTabBar> pressedBar;
    QPoint tabPressPosition;
    int pressedIndex = -1;
    int insertKey = 0;
    MLOptionObject* distance = VimOptions::scrollDistance();
    QKeySequence bindings[VimOptions::Count];
    QKeySequence switchKey = Shortcuts::sequence(Shortcuts::Switch);

    SidebarTreeView* sidebar() const
    {
        if (win.recentChannels && win.recentChannels->isVisible()) return win.recentChannels;
        return nav.channelTree && nav.channelTree->isVisible() ? nav.channelTree : nullptr;
    }
    ChatArea* dock() const
    {
        return nav.threadStack && nav.threadStack->isVisible()
            ? qobject_cast<ChatArea*>(nav.threadStack->currentWidget()) : nullptr;
    }
    void cancel()
    {
        delete sidebarHints.data();
        if (frame) { frame->pending = QKeySequence(); frame->refresh(); }
    }
    void clearSidebarHighlight()
    {
        if (!frame) return;
        if (auto* tree = qobject_cast<SidebarTreeView*>(frame->zone.data())) tree->clearHighlight();
    }
    void focus(QWidget* zone, bool typing = false, bool move = true)
    {
        if (!zone || !zone->isVisible()) return;
        ++focusRevision;
        cancel();
        if (!frame || frame->zone != zone) {
            clearSidebarHighlight();
            delete frame.data();
            // Outline the page stack below the sidebar tabs, including its toolbar and filter.
            auto* container = contains(win.channelTabs, zone) ? win.channelsPage->parentWidget() : nullptr;
            frame = new ZoneFrame(zone, container, win.windowCorners);
        }
        frame->setTyping(typing);
        frame->raise();
        frame->refresh();
        if (move) zone->setFocus(qobject_cast<OutgoingPostCreator*>(zone)
                                     ? Qt::OtherFocusReason : Qt::ShortcutFocusReason);
    }
    static PostCollectionView* pins(ChatArea* area)
    {
        auto* page = area ? area->pinnedPostsView : nullptr;
        return page && page->isVisible() ? page : nullptr;
    }
    PostCollectionView* collection(ChatArea* main) const
    {
        if (main) return pins(main);
        return nav.mainStack ? qobject_cast<PostCollectionView*>(nav.mainStack->currentWidget()) : nullptr;
    }
    void timeline(ChatArea* area)
    {
        if (auto* page = collection(area)) focus(page->vimList());
        else if (area && area->isVisible()) focus(area->chatLog());
        else if (nav.mainStack && nav.mainStack->isVisible()) focus(nav.mainStack);
        else focus(sidebar());
    }
    void follow(int selected, Qt::KeyboardModifiers mods)
    {
        auto* tree = sidebarHints->view;
        const auto row = sidebarHints->rows.at(selected);
        const bool tab = sidebarHints->inverted != mods.testFlag(VimOptions::modifier());
        cancel();
        if (!row.index.isValid() || !tree->isVisible() || tree->indexAt(row.point) != row.index) return;
        const auto current = snapshot(tree, row.index);
        if (current.kind != row.kind || current.account != row.account || current.team != row.team
            || current.id != row.id
            || current.thread != row.thread || current.point != row.point) return;
        win.openSidebarResult(tree, row.index, tab);
    }

    void handleHint(int stroke, int code, Qt::KeyboardModifiers modifiers)
    {
        if (sidebarHints->dirty) return;
        if (bindings[VimOptions::HintBackspace] == QKeySequence(stroke)) sidebarHints->hints.backspace();
        else {
            const int selected = sidebarHints->hints.type(code);
            if (selected >= 0) follow(selected, modifiers);
        }
        if (sidebarHints) sidebarHints->update();
    }

    int resolve(const QKeySequence& sequence, int scope, bool detached, bool& prefix) const
    {
        using namespace VimOptions;
        for (int i = 0; i < Count; ++i) {
            if (i == Cancel || i == HintBackspace || bindings[i].isEmpty()) continue;
            const auto& entry = commands[i];
            if (!(entry.scopes & scope) || (detached && entry.behavior == Binding::Window)) continue;
            const auto match = sequence.matches(bindings[i]);
            if (match == QKeySequence::PartialMatch) prefix = true;
            if (match == QKeySequence::ExactMatch) return i;
        }
        return -1;
    }

    static bool contains(QWidget* parent, QWidget* child)
    {
        return parent && child && (parent == child || parent->isAncestorOf(child));
    }
    bool handleKey(QWidget* w, QKeyEvent* key, ChatArea* main, ChatArea* right, bool detached)
    {
        const auto type = key->type();
        if (!detached && type != QEvent::KeyRelease
            && QKeySequence(key->key() | int(key->modifiers())) == switchKey) {
            key->accept();
            if (type == QEvent::KeyPress && !key->isAutoRepeat()) {
                cancel();
                win.focusSidebarSearch(true);
            }
            return true;
        }
        if (!frame || !frame->isVisible() || frame->window() != w->window()) return false;
        auto* zone = frame->zone.data();
        if (!zone) return false;
        auto* area = contains(right, zone) ? right : contains(main, zone) ? main : nullptr;
        auto* input = area ? area->composer() : nullptr;
        auto* page = collection(main);
        using namespace VimOptions;
        const int stroke = eventStroke(*key);
        const int code = stroke & ~int(Qt::KeyboardModifierMask);
        if (type == QEvent::KeyRelease) {
            if (insertKey == code && !key->isAutoRepeat()) insertKey = 0;
            return false;
        }
        if (insertKey && code == insertKey && key->isAutoRepeat()) {
            key->accept();
            return true;
        }
        if (page && page->searchEdit && contains(page->searchEdit, w)) {
            if (key->key() != Qt::Key_Escape && bindings[Cancel] != QKeySequence(stroke))
                return false;
            if (page->searchEdit->completionPopupVisible() && key->key() == Qt::Key_Escape) {
                // The window also handles Escape. Let the editor consume it first.
                if (type == QEvent::ShortcutOverride) {
                    key->accept();
                    return true;
                }
                return false;
            }
            if (type == QEvent::KeyPress && !key->isAutoRepeat()) focus(page->vimList());
            key->accept();
            return true;
        }
        if (qobject_cast<QLineEdit*>(w) || (w->testAttribute(Qt::WA_InputMethodEnabled)
            && !contains(input, w) && !qobject_cast<SidebarTreeView*>(w))) return false;
        const bool shift = key->modifiers() == Qt::ShiftModifier;
        const bool plain = !key->modifiers();
        const bool editor = zone == input;
        if (code == Qt::Key_Control || code == Qt::Key_Shift || code == Qt::Key_Alt || code == Qt::Key_Meta)
            return false;
        const bool cancelKey = bindings[Cancel] == QKeySequence(stroke);
        const auto idleComposer = [input] {
            return input && input->canReplyInline() && !input->isScheduledEditing()
                && !input->isRecordingVoiceMessage()
                && input->property(PostProps::ReplyToPostId).toString().isEmpty();
        };
        if (frame->typing && (!cancelKey || !idleComposer())) return false;

        auto* tree = qobject_cast<SidebarTreeView*>(zone);
        const bool pending = !frame->pending.isEmpty();
        if (page && zone != page->vimList()) page = nullptr;
        const int scope = page ? (page->searchEdit ? Search : Collection) : editor ? Editor : area ? Timeline
            : (tree || contains(win.channelTabs, zone)) ? SidebarList : OtherPane;
        bool prefix = false;
        const int command = sidebarHints || cancelKey ? -1
            : resolve(append(frame->pending, stroke), scope, detached, prefix);
        const bool movement = command >= 0 && commands[command].behavior == Binding::Movement;
        if (tree && !pending && !sidebarHints && !prefix
            && (command < 0 || (command == PreviousRow && code == Qt::Key_Up)
                            || (command == NextRow && code == Qt::Key_Down))
            && win.handleSidebarSearchKey(w, key)) {
            key->accept();
            return true;
        }
        const bool editing = editor && (key->matches(QKeySequence::Paste) || key->matches(QKeySequence::Cut)
            || key->matches(QKeySequence::Undo) || key->matches(QKeySequence::Redo)
            || code == Qt::Key_Backspace || code == Qt::Key_Delete || code == Qt::Key_Return
            || code == Qt::Key_Enter);
        const bool closePins = cancelKey && page && page == pins(area);
        if (!closePins && !editing && !sidebarHints && !pending && !prefix && command < 0
            && !(editor && (cancelKey || plain || shift))) {
            // Let window shortcuts resolve first. Unclaimed keys must not
            // reach the tree's incremental search or row activation handlers.
            if (type == QEvent::KeyPress && code != Qt::Key_Escape && code != Qt::Key_Tab && code != Qt::Key_Backtab
                && (w == nav.channelTree || w == win.recentChannels)) {
                key->accept();
                return true;
            }
            return false;
        }
        key->accept();
        if (type == QEvent::ShortcutOverride || (key->isAutoRepeat() && (!movement || pending))) return true;
        if (cancelKey) {
            if (sidebarHints || pending) cancel();
            else {
                if (closePins) area->showPinnedPosts(false);
                timeline(area);
            }
            return true;
        }
        if (sidebarHints) {
            handleHint(stroke, code, key->modifiers());
            return true;
        }
        if (prefix && command < 0) {
            frame->pending = append(frame->pending, stroke);
            frame->refresh();
            return true;
        }
        if (pending) cancel();
        if (command == Pinned) {
            if (area && !area->isThread) {
                area->showPinnedPosts(true);
                timeline(area);
            }
        } else if (command == Composer) {
            if (input) focus(input);
        } else if (command == EditPrevious) {
            if (idleComposer() && area->chatLog()->editLastOwnPost() && input->editingPost()) {
                insertKey = code;
                focus(input, true);
            }
        } else if (command == Insert || command == AlternateInsert) {
            insertKey = code;
            focus(page ? static_cast<QWidget*>(page->searchEdit) : input, true);
        } else if (command == Newest) {
            if (tree) {
                tree->clearHighlight();
                tree->scrollToBottom();
            } else if (page) page->vimList()->scrollToEnd();
            else if (area) area->goToNewest();
        } else if (command == Find) {
            if (area) area->openFind();
            else win.focusSidebarSearch(false);
        } else if (command == Follow || command == FollowTab || command == FollowSidebar) {
            if (command == FollowSidebar || (!page && !area)) {
                if (auto* view = sidebar()) sidebarHints = new SidebarHints(view, command == FollowTab);
            } else if (page) {
                page->openVimHints(command == FollowTab);
            } else {
                area->openLinkHints(command == FollowTab ? ChatArea::HintMode::FollowTab : ChatArea::HintMode::Follow);
            }
        } else if (movement) {
            move(command, zone, area, tree, page);
        } else if (!detached) {
            navigate(command, zone, main, right, area);
        }
        return true;
    }

    void move(int command, QWidget* zone, ChatArea* area, SidebarTreeView* tree, PostCollectionView* page)
    {
        using namespace VimOptions;
        if (command == PreviousRow || command == NextRow) {
            const int direction = command == PreviousRow ? -1 : 1;
            if (page) page->stepRow(direction);
            else if (area) area->chatLog()->stepMessage(direction);
            else if (tree) tree->moveHighlight(direction);
            return;
        }
        const int direction = command == Up || command == HalfUp ? -1 : 1;
        const int pixels = command == Down || command == Up
            ? qBound(1, distance->value().toInt(), 1000) : zone->height()/2;
        if (page) page->vimList()->scrollByUserStep(direction * pixels);
        else if (area) area->chatLog()->scrollByUserStep(direction * pixels);
        else if (tree) {
            auto* bar = tree->verticalScrollBar();
            int unit = 1;
            if (tree->verticalScrollMode() != QAbstractItemView::ScrollPerPixel) {
                const auto row = tree->visibleTarget(true);
                unit = qMax(1, row.isValid() ? tree->visualRect(row).height() : tree->fontMetrics().height());
            }
            bar->setValue(bar->value() + direction * qMax(1, qRound(double(pixels)/unit)));
        }
    }

    void navigate(int command, QWidget* zone, ChatArea* main, ChatArea* right, ChatArea* area)
    {
        using namespace VimOptions;
        switch (command) {
        case Back: nav.goBack(); break;
        case Forward: nav.goForward(); break;
        case NextTab:
        case PreviousTab:
            if (command == PreviousTab) nav.activatePreviousTab(); else nav.activateNextTab();
            timeline(nav.centralTabArea());
            break;
        case Channels:
        case Activity:
        case SidebarTop:
        case Sidebar:
            if (command == Channels) win.showChannelsSidebar();
            if (command == Activity) win.channelTabs->setCurrentWidget(win._unreadPage);
            if (auto* view = sidebar()) {
                focus(view);
                if (command == SidebarTop) {
                    view->clearHighlight();
                    view->scrollToTop();
                }
            } else focus(win.channelTabs);
            break;
        case Personal:
        case Drafts:
        case Saved:
        case Mentions: {
            const auto destination = command == Personal ? SidebarItem::PersonalDestination
                : command == Drafts ? SidebarItem::DraftsDestination
                : command == Saved ? SidebarItem::SavedDestination : SidebarItem::RecentMentionsDestination;
            auto* button = win.destinationButtons.value(destination);
            if (button && button->isEnabled()) {
                button->click();
                timeline(nav.centralTabArea());
            }
            break;
        }
        case Main: timeline(main); break;
        case Right:
            if (contains(win.channelTabs, zone)) timeline(main);
            else if (area != right && right) timeline(right);
            break;
        case Left:
            if (right && area == right) timeline(main);
            else if (!contains(win.channelTabs, zone)) {
                if (sidebar()) focus(sidebar()); else focus(win.channelTabs);
            }
            break;
        }
    }
    void syncFocus(QWidget* w, QEvent* event, ChatArea* main, ChatArea* right)
    {
        const bool click = event->type() == QEvent::MouseButtonPress;
        if (click) cancel();
        // ChannelTree gives ordinary rows focus after hit testing. Wait for
        // FocusIn so clicking a category keeps the editor's current Vim mode.
        if (click && nav.channelTree && w == nav.channelTree->viewport()) return;
        if (auto* page = collection(main); contains(page, w)) {
            if (contains(page->searchEdit, w)) focus(page->searchEdit, true, false);
            else focus(page->vimList(), false, false);
        }
        if (contains(win.channelTabs, w) || w == win.sidebarFilterEdit) {
            if (sidebar()) focus(sidebar(), false, false);
            else focus(win.channelTabs, false, false);
        }
        for (auto* area : {main, right}) {
            if (!area || !contains(area, w)) continue;
            if (click && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton
                && area->isHeaderWidget(w)) {
                timeline(area);
                return;
            }
            auto* input = area->composer();
            if (contains(input, w)) {
                if (click || input->requestingTypingFocus()
                    || ((!frame || frame->zone != input)
                        && static_cast<QFocusEvent*>(event)->reason() == Qt::ShortcutFocusReason))
                    focus(input, true, false);
                else if (!frame || frame->zone != input) {
                    // Normal navigation often asks the editor for focus.
                    // Let a subsequent mouse press opt into typing first.
                    if (auto* page = pins(area)) focus(page->vimList(), false, false);
                    else focus(area->chatLog(), false, false);
                    QPointer<OutgoingPostCreator> guard(input);
                    QTimer::singleShot(0, this, [this, guard, revision = focusRevision] {
                        if (revision == focusRevision && !nav.shuttingDown && guard && guard->hasFocus()
                            && frame && frame->zone && !frame->typing && frame->zone != guard.data())
                            frame->zone->setFocus(Qt::OtherFocusReason);
                    });
                }
            } else if (contains(area->chatLog(), w)) focus(area->chatLog(), false, false);
        }
    }

    void trackTabClick(QObject* object, QMouseEvent* mouse)
    {
        if (mouse->type() == QEvent::MouseButtonPress) {
            pressedBar.clear();
            if (mouse->button() == Qt::LeftButton
                && (object == nav.navigationTabs || (win.channelTabs && object == win.channelTabs->tabBar()))) {
                auto* bar = static_cast<QTabBar*>(object);
                tabPressPosition = mouse->pos();
                pressedIndex = bar->tabAt(tabPressPosition);
                if (pressedIndex >= 0 && bar->isTabEnabled(pressedIndex)) pressedBar = bar;
            }
            return;
        }
        // A drag can return to its starting point before release.
        if (object != pressedBar || (mouse->pos() - tabPressPosition).manhattanLength() >= QApplication::startDragDistance()) {
            pressedBar.clear();
            return;
        }
        if (mouse->type() != QEvent::MouseButtonRelease) return;
        const auto bar = pressedBar;
        pressedBar.clear();
        const int index = pressedIndex;
        if (mouse->button() != Qt::LeftButton || bar->tabAt(mouse->pos()) != index) return;

        // Styles can select on release. Re-clicking the active tab emits no currentChanged.
        QTimer::singleShot(0, this, [this, bar, index, revision = focusRevision] {
            if (nav.shuttingDown || revision != focusRevision || !bar || !bar->isVisible()
                || bar->currentIndex() != index || !bar->isTabEnabled(index)
                || QApplication::activePopupWidget() || QApplication::activeModalWidget()) return;
            if (bar == nav.navigationTabs) timeline(nav.centralTabArea());
            else if (auto* view = sidebar()) focus(view);
            else focus(win.channelTabs);
        });
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (nav.shuttingDown) return false;
        const auto type = event->type();
        if (type == QEvent::MouseButtonPress || (pressedBar && (type == QEvent::MouseButtonRelease
            || (type == QEvent::MouseMove && object == pressedBar))))
            trackTabClick(object, static_cast<QMouseEvent*>(event));
        if (pressedBar && (type == QEvent::WindowDeactivate || (type == QEvent::Hide && object == pressedBar)))
            pressedBar.clear();
        if (frame && frame->formattingPanel == object) {
            // Keep the outline over the sliding panel and the mode badge above it.
            // After unpinning the reparented panel can already be the last
            // child, so its first raise() need not emit ZOrderChange.
            if ((type == QEvent::Show || type == QEvent::ZOrderChange)
                && object->parent() == frame->composerArea)
                frame->raise();
            if (type == QEvent::Move || type == QEvent::Show || type == QEvent::Hide)
                frame->refresh();
        }
        if (type == QEvent::InputMethod && frame && !frame->typing
            && object == frame->zone && qobject_cast<OutgoingPostCreator*>(object)) {
            event->accept();
            return true;
        }
        if (frame && frame->composerArea && type == QEvent::LayoutRequest && object == frame->parentWidget()) {
            // The application filter runs before Qt lays out pinned tools and previews.
            frame->boundsTimer.start();
        }
        if (frame && ((type == QEvent::Resize && object == frame->parentWidget())
                      || ((type == QEvent::Move || type == QEvent::Resize) && frame->zone
                          && (object == frame->zone || object == frame->zone->parentWidget())))) {
            frame->updateBounds();
            if (frame->composerArea) frame->boundsTimer.start();
            if (sidebarHints && type == QEvent::Resize) sidebarHints->invalidate();
        }
        if (type != QEvent::KeyPress && type != QEvent::ShortcutOverride && type != QEvent::KeyRelease
            && type != QEvent::MouseButtonPress && type != QEvent::FocusIn && type != QEvent::Show
            && type != QEvent::Hide && type != QEvent::WindowDeactivate) return false;
        auto* w = qobject_cast<QWidget*>(object);
        if (!w || QApplication::activePopupWidget() || QApplication::activeModalWidget()) return false;
        const bool detached = w->window() != &win;
        auto* main = detached ? nav.escapeThread(w) : nav.centralTabArea();
        if (detached && !main) return false;
        auto* right = detached ? nullptr : dock();
        if (type == QEvent::WindowDeactivate) { cancel(); insertKey = 0; return false; }
        if (type == QEvent::Hide) {
            if (frame && frame->zone == w) {
                cancel();
                QTimer::singleShot(0, this, [this] {
                    if (!nav.shuttingDown && win.isVisible()
                        && (!frame || !frame->isVisible()))
                        timeline(nav.centralTabArea());
                });
            }
            return false;
        }
        if (type == QEvent::Show) {
            if (w == &win || w == main || w == right || w == collection(main)) {
                QPointer<QWidget> shown(w);
                QTimer::singleShot(0, this, [this, shown, revision = focusRevision] {
                    if (revision == focusRevision && !nav.shuttingDown && shown && shown->isVisible())
                        timeline(shown == &win || qobject_cast<PostCollectionView*>(shown.data())
                                     ? nav.centralTabArea() : qobject_cast<ChatArea*>(shown.data()));
                });
            }
            return false;
        }
        if (type == QEvent::FocusIn || type == QEvent::MouseButtonPress) {
            syncFocus(w, event, main, right);
            return false;
        }
        return handleKey(w, static_cast<QKeyEvent*>(event), main, right, detached);
    }
public:
    explicit VimNavigation(NavigationUiController& owner)
        : QObject(&owner), nav(owner), win(owner.window)
    {
        connect(Shortcuts::option(Shortcuts::Switch), &MLOptionObject::changed, this, [this] {
            switchKey = Shortcuts::sequence(Shortcuts::Switch);
            cancel();
        });
        connect(VimOptions::modifierOption(), &MLOptionObject::changed, this, &VimNavigation::cancel);
        for (int i = 0; i < VimOptions::Count; ++i) {
            bindings[i] = VimOptions::binding(i);
            connect(VimOptions::option(i), &MLOptionObject::changed, this, [this, i] {
                bindings[i] = VimOptions::binding(i);
                cancel();
            });
        }
        qApp->installEventFilter(this);
        if (auto* page = collection(nav.centralTabArea()); page && page->searchEdit && page->searchEdit->hasFocus())
            focus(page->searchEdit, true, false);
        else timeline(nav.centralTabArea());
    }
    ~VimNavigation() override
    {
        qApp->removeEventFilter(this);
        clearSidebarHighlight();
        delete sidebarHints.data();
        delete frame.data();
    }
};

void NavigationUiController::setupVimNavigation()
{
    auto* option = VimOptions::enabled();
    auto* controller = option->value().toBool() ? new VimNavigation(*this) : nullptr;
    connect(option, &MLOptionObject::changed, this, [this, option, controller]() mutable {
        if (option->value().toBool() && !shuttingDown) {
            if (!controller) controller = new VimNavigation(*this);
        } else {
            delete controller;
            controller = nullptr;
        }
    });
}
}
