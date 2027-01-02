#include "ContextMenus.h"
#include "ThemeIconWidgets.h"
#include "FocusColor.h"
#include <QToolTip>
#include "navigation/VimOptions.h"
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGuiApplication>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QStyleOptionMenuItem>
#include <QWidgetAction>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QTimer>
#include <QToolButton>
#include <algorithm>
#include <utility>

namespace Mattermost::ContextMenus {
namespace {
struct Entry {
    int groups;
    const char* id;
    const char* title;
    const char* initial = "";
    bool hiddenByDefault = false;
};

constexpr Entry entries[] = {
    {Hover, Id::Reaction, QT_TRANSLATE_NOOP("ContextMenus", "Add reaction")},
    {Hover, Id::OpenThread, QT_TRANSLATE_NOOP("ContextMenus", "Open thread")},
    {Hover, Id::Reply, QT_TRANSLATE_NOOP("ContextMenus", "Reply")},
    {Hover, Id::Follow, QT_TRANSLATE_NOOP("ContextMenus", "Follow / unfollow thread")},
    {Hover, Id::Save, QT_TRANSLATE_NOOP("ContextMenus", "Save / unsave message")},
    {Hover, Id::Unpin, QT_TRANSLATE_NOOP("ContextMenus", "Unpin message")},
    {Hover, Id::More, QT_TRANSLATE_NOOP("ContextMenus", "More actions")},
    {Message, Id::CopyLink, QT_TRANSLATE_NOOP("ContextMenus", "Copy link to clipboard")},
    {Message, Id::Selection, QT_TRANSLATE_NOOP("ContextMenus", "Copy selected text")},
    {Message, Id::Quote, QT_TRANSLATE_NOOP("ContextMenus", "Quote selection")},
    {Message, Id::Image, QT_TRANSLATE_NOOP("ContextMenus", "Copy image")},
    {Message, Id::SaveImage, QT_TRANSLATE_NOOP("ContextMenus", "Save image as…")},
    {Message, Id::Attachment, QT_TRANSLATE_NOOP("ContextMenus", "Save attachment as…")},
    {Message, Id::All, QT_TRANSLATE_NOOP("ContextMenus", "Save all attachments…")},
    {Message, Id::Reply, QT_TRANSLATE_NOOP("ContextMenus", "Reply"), "R"},
    {Message, Id::OpenThread, QT_TRANSLATE_NOOP("ContextMenus", "Open thread"), "T", true},
    {Message, Id::OpenCurrentTab, QT_TRANSLATE_NOOP("ContextMenus", "Open in current tab"), "", true},
    {Message, Id::OpenTab, QT_TRANSLATE_NOOP("ContextMenus", "Open in new tab"), "Shift+T", true},
    {Message, Id::OpenCombo, QT_TRANSLATE_NOOP("ContextMenus", "Open thread")},
    {Message, Id::Edit, QT_TRANSLATE_NOOP("ContextMenus", "Edit"), "E"},
    {Message | Hover, Id::DeleteDraft, QT_TRANSLATE_NOOP("ContextMenus", "Delete draft")},
    {Message, Id::Delete, QT_TRANSLATE_NOOP("ContextMenus", "Delete")},
    {Message, Id::Forward, QT_TRANSLATE_NOOP("ContextMenus", "Forward"), "F"},
    {Message, Id::MessageLink, QT_TRANSLATE_NOOP("ContextMenus", "Copy message link"), "L"},
    {Message, Id::Follow, QT_TRANSLATE_NOOP("ContextMenus", "Follow / unfollow thread"), "Shift+F"},
    {Message, Id::Save, QT_TRANSLATE_NOOP("ContextMenus", "Save / unsave message"), "S"},
    {Message, Id::Pin, QT_TRANSLATE_NOOP("ContextMenus", "Pin / unpin message"), "P"},
    {Message, Id::Unread, QT_TRANSLATE_NOOP("ContextMenus", "Mark as unread"), "U"},
    {Message, Id::Reminder, QT_TRANSLATE_NOOP("ContextMenus", "Remind me"), ""},
    {Message, Id::Copy, QT_TRANSLATE_NOOP("ContextMenus", "Copy message text"), ""},
    {Message, Id::Cancel, QT_TRANSLATE_NOOP("ContextMenus", "Cancel unsent message")},
    {Message, Id::Profile, QT_TRANSLATE_NOOP("ContextMenus", "View profile")},
    {Channel | Direct | Thread, "conversationAlias", QT_TRANSLATE_NOOP("ContextMenus", "Add/Edit alias")},
    {Channel | Direct, "threadMode", QT_TRANSLATE_NOOP("ContextMenus", "Thread display mode")},
    {Channel | Direct, "openConversationInTabAction", QT_TRANSLATE_NOOP("ContextMenus", "Open in new tab")},
    {Channel | Direct, "tabPinAction", QT_TRANSLATE_NOOP("ContextMenus", "Pin / unpin tab")},
    {Channel | Direct, "searchConversationAction", QT_TRANSLATE_NOOP("ContextMenus", "Search in conversation")},
    {Thread, "copyConversationReferenceAction", QT_TRANSLATE_NOOP("ContextMenus", "Copy reference")},
    {Thread, "copyConversationLinkAction", QT_TRANSLATE_NOOP("ContextMenus", "Copy link to thread")},
    {Thread, "tabPinAction", QT_TRANSLATE_NOOP("ContextMenus", "Pin / unpin tab")},
    {Thread, "searchConversationAction", QT_TRANSLATE_NOOP("ContextMenus", "Find in thread")},
    {Channel | Direct, "copyConversationReferenceAction", QT_TRANSLATE_NOOP("ContextMenus", "Copy reference")},
    {Channel | Direct, "copyConversationLinkAction", QT_TRANSLATE_NOOP("ContextMenus", "Copy link to chat")},
    {Channel | Direct, "toggleConversationFavoriteAction", QT_TRANSLATE_NOOP("ContextMenus", "Add to / remove from Favorites")},
    {Channel | Direct, "toggleConversationMuteAction", QT_TRANSLATE_NOOP("ContextMenus", "Notifications")},
    {Channel | Direct, "moveConversationToCategoryMenu", QT_TRANSLATE_NOOP("ContextMenus", "Move to category")},
    {Channel | Direct, "removeConversationFromCategoryAction", QT_TRANSLATE_NOOP("ContextMenus", "Remove from category")},
    {Channel, "viewChannelDetailsAction", QT_TRANSLATE_NOOP("ContextMenus", "View channel details")},
    {Channel, "viewChannelMembersAction", QT_TRANSLATE_NOOP("ContextMenus", "View channel members")},
    {Channel, "addChannelMemberAction", QT_TRANSLATE_NOOP("ContextMenus", "Add user to channel…")},
    {Channel, "editChannelTopicAction", QT_TRANSLATE_NOOP("ContextMenus", "Edit channel topic…")},
    {Channel, "editChannelPropertiesAction", QT_TRANSLATE_NOOP("ContextMenus", "Edit channel properties…")},
    {Channel, "leaveConversationAction", QT_TRANSLATE_NOOP("ContextMenus", "Leave channel")},
    {Thread, "openAgentThreadChatAction", QT_TRANSLATE_NOOP("ContextMenus", "Open AI chat…")},
    {Direct, "viewConversationProfileAction", QT_TRANSLATE_NOOP("ContextMenus", "View profile (direct messages)")},
    {Direct, "convertGroupMessageAction", QT_TRANSLATE_NOOP("ContextMenus", "Convert to private channel (group messages)…")},
};

struct Section { Group group; const char* id; const char* title; };
constexpr Section sections[] = {
    {Hover, "hover", QT_TRANSLATE_NOOP("ContextMenus", "Message hover")},
    {Message, "message", QT_TRANSLATE_NOOP("ContextMenus", "Message")},
    {Channel, "channel", QT_TRANSLATE_NOOP("ContextMenus", "Channel")},
    {Thread, "thread", QT_TRANSLATE_NOOP("ContextMenus", "Thread")},
    {Direct, "direct", QT_TRANSLATE_NOOP("ContextMenus", "Direct/group message")}
};

QString text(const char* label) { return QCoreApplication::translate("ContextMenus", label); }
QString path(Group group, const char* id)
{
    for (const auto& section : sections)
        if (group == section.group) return QString::fromLatin1(section.id) + '/' + QLatin1String(id);
    return {};
}

QKeySequence binding(const QVariantMap& values, const QString& name, const Entry& entry)
{
    return QKeySequence::fromString(values.value(name, QString::fromLatin1(entry.initial)).toString(),
                                    QKeySequence::PortableText);
}

QString display(const QKeySequence& sequence)
{
    if (sequence.isEmpty()) return {};
    const int key = VimOptions::chord(sequence, 0);
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return QString(QChar(ushort(key))).toLower();
    const int letter = key & ~int(Qt::ShiftModifier);
    if (letter >= Qt::Key_A && letter <= Qt::Key_Z) return QString(QChar(ushort(letter)));
    return sequence.toString(QKeySequence::NativeText);
}

QStringList defaultOrder(Group group)
{
    QStringList result;
    for (const auto& entry : entries)
        if (entry.groups & group) result.append(QString::fromLatin1(entry.id));
    return result;
}

struct Choice {
    bool hidden = false;
    QKeySequence shortcut;
    int position = 0;
};

// Parse once per settings change, including when a shared toolbar changes rows.
class Choices final : public QObject {
public:
    MLOptionObject* const option;
    QHash<int, QHash<QString, Choice>> groups;
    explicit Choices(MLOptionObject* source) : QObject(source), option(source)
    {
        const auto reload = [this] {
            const auto values = option->value().toMap();
            for (const auto& section : sections) {
                auto& actions = groups[section.group];
                auto order = values.value(path(section.group, "order")).toStringList();
                for (const auto& id : defaultOrder(section.group))
                    if (!order.contains(id)) order.append(id);
                for (const auto& entry : entries) {
                    if (!(entry.groups & section.group)) continue;
                    const auto name = path(section.group, entry.id);
                    actions.insert(QString::fromLatin1(entry.id),
                        {values.value(name + "/hidden", entry.hiddenByDefault).toBool(), binding(values, name, entry),
                         int(order.indexOf(QString::fromLatin1(entry.id)))});
                }
            }
        };
        reload();
        connect(option, &MLOptionObject::changed, this, reload);
    }
};

const Choices& cache()
{
    static const auto* instance = new Choices(MLOptions::instance()->optionObject<QVariantMap>(
        QStringLiteral("navigation/contextMenus")));
    return *instance;
}

const QHash<QString, Choice>& choices(Group group)
{
    return cache().groups.constFind(group).value();
}

struct ThreadCombo {
    QKeySequence normal, tab;
    bool tabOnly() const { return normal.isEmpty() && !tab.isEmpty(); }
    const char* covered() const { return tabOnly() ? Id::OpenTab : Id::OpenThread; }
    static bool uses(const QString& id) { return id == Id::OpenThread || id == Id::OpenTab; }
};

ThreadCombo threadCombo()
{
    const auto& actions = choices(Message);
    return {actions.value(Id::OpenThread).shortcut, actions.value(Id::OpenTab).shortcut};
}

class ExpandArrow final : public QWidget {
    QMenu& menu;
public:
    bool pointer = false;
    bool pressed = false;
    explicit ExpandArrow(QMenu& parent) : QWidget(&parent), menu(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAccessibleName(text("Show hidden actions"));
    }

    QSize sizeHint() const override
    {
        QStyleOptionMenuItem item;
        item.initFrom(&menu);
        item.menuItemType = QStyleOptionMenuItem::Normal;
        item.text = accessibleName();
        const int height = fontMetrics().height();
        const auto normal = style()->sizeFromContents(QStyle::CT_MenuItem, &item,
                                                      QSize(height, height), &menu);
        return QSize(height * 4, (normal.height() + 1) / 2);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        QStyleOption option;
        option.initFrom(this);
        const bool active = menu.activeAction() == menu.actionAt(geometry().center());
        const auto& roles = selectionColors();
        if (roles.menuBackground.isValid()) {
            const bool hover = active && pointer && !pressed;
            const auto fill = roles.menuFill(active && !hover, hover, roles.menuBackground);
            const auto ink = roles.menuInk(active && !hover, hover);
            painter.fillRect(rect(), fill);
            if (active && !pointer && !pressed) paintMenuFocus(painter, rect(), fill, ink);
            for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
                option.palette.setColor(role, ink);
        } else if (active) {
            painter.fillRect(rect(), palette().highlight());
            // Native arrow primitives use different foreground roles across styles.
            for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
                option.palette.setBrush(role, palette().highlightedText());
        }
        const int side = qMin(height(), fontMetrics().height());
        option.rect = QStyle::alignedRect(layoutDirection(), Qt::AlignCenter, QSize(side, side), rect());
        style()->drawPrimitive(QStyle::PE_IndicatorArrowDown, &option, &painter, this);
    }
};

class MenuKeys final : public QObject {
    QMenu& menu;
    Group group;
    std::function<Group()> resolveGroup;
    struct Shortcut {
        QPointer<QAction> row;
        QPointer<QAction> target;
    };
    QHash<int, Shortcut> keys;
    QVector<QPointer<QAction>> hidden;
    struct Move {
        QPointer<QAction> action;
        QPointer<QAction> before;
    };
    QVector<Move> extra;
    QWidgetAction* arrow = nullptr;
    bool expanded = false;

    void expand(bool keyboard)
    {
        if (expanded || extra.isEmpty()) return;
        auto* screen = QGuiApplication::screenAt(menu.geometry().center());
        expanded = true;
        menu.removeAction(arrow);
        QAction* first = nullptr;
        for (const auto& move : std::as_const(extra)) {
            if (!move.action) continue;
            menu.addAction(move.action);
            move.action->setVisible(true);
            if (!first && move.action->isEnabled()) first = move.action;
        }
        menu.adjustSize();
        if (screen) {
            const auto area = screen->availableGeometry();
            menu.move(qBound(area.left(), menu.x(), qMax(area.left(), area.right() + 1 - menu.width())),
                      qBound(area.top(), menu.y(), qMax(area.top(), area.bottom() + 1 - menu.height())));
        }
        if (keyboard) menu.setActiveAction(first);
    }

    QVector<QPair<QPointer<QAction>, QMetaObject::Connection>> labels;

    void restore()
    {
        for (const auto& label : std::as_const(labels)) {
            disconnect(label.second);
            if (auto action = label.first) action->setText(action->text().section('\t', 0, 0));
        }
        labels.clear();
        keys.clear();
        if (arrow) menu.removeAction(arrow);
        if (expanded) {
            for (auto it = extra.crbegin(); it != extra.crend(); ++it)
                if (it->action) menu.insertAction(it->before, it->action);
        }
        expanded = false;
        extra.clear();
        for (auto action : hidden)
            if (action) action->setVisible(true);
        hidden.clear();
    }

    void reorder(const QHash<QString, Choice>& actions)
    {
        // Keep separators and plugin actions in their existing slots.
        const auto original = menu.actions();
        QVector<QPair<int, QAction*>> ordered;
        QVector<int> positions;
        for (int i = 0; i < original.size(); ++i) {
            auto* action = original.at(i);
            const auto it = actions.constFind(actionId(action));
            if (it == actions.cend()) continue;
            positions.append(i);
            // Promote visible contextual commands together, retaining their relative order.
            const bool contextual = group == Message && !it->hidden
                && (it.key() == Id::CopyLink || it.key() == Id::Selection || it.key() == Id::Quote);
            ordered.append(qMakePair(it->position - (contextual ? int(actions.size()) : 0), action));
        }
        if (std::is_sorted(ordered.cbegin(), ordered.cend(),
                           [](const auto& a, const auto& b) { return a.first < b.first; })) return;
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        auto target = original;
        for (int i = 0; i < positions.size(); ++i) target[positions[i]] = ordered[i].second;
        for (int i = int(positions.size()) - 1; i >= 0; --i) {
            const auto pos = positions[i];
            menu.insertAction(target.value(pos + 1), target.at(pos));
        }
    }

    QString actionId(QAction* action) const
    {
        return group == Message ? action->property("contextEntry").toString() : action->objectName();
    }

    void prepare()
    {
        if (resolveGroup) group = resolveGroup();
        const auto& actions = choices(group);
        reorder(actions);
        const auto original = menu.actions();
        QPointer<QAction> normalTarget, tabTarget;
        QString covered;
        if (group == Message && !actions.value(Id::OpenCombo).hidden) {
            for (auto* action : original) {
                if (!action->isVisible()) continue;
                const auto id = actionId(action);
                if (id == Id::OpenThread) normalTarget = action;
                else if (id == Id::OpenTab) tabTarget = action;
                else if (id == Id::OpenCombo) covered = threadCombo().covered();
            }
        }
        for (int index = 0; index < original.size(); ++index) {
            auto* action = original.at(index);
            if (!action->isVisible() || action->isSeparator()) continue;
            const auto it = actions.constFind(actionId(action));
            if (it == actions.cend()) continue;
            if (it->hidden) {
                if (it.key() != Id::OpenCombo && it.key() != covered)
                    extra.append(Move{action, original.value(index + 1)});
                hidden.append(action);
                action->setVisible(false);
                continue;
            }
            QString suffix;
            if (group == Message && actionId(action) == Id::OpenCombo) {
                const auto [normal, tab] = threadCombo();
                if (!normal.isEmpty()) keys.insert(VimOptions::chord(normal, 0), {action, normalTarget});
                if (!tab.isEmpty()) keys.insert(VimOptions::chord(tab, 0), {action, tabTarget});
                QStringList bindings;
                if (!normal.isEmpty()) bindings.append(display(normal));
                if (!tab.isEmpty()) bindings.append(display(tab));
                if (bindings.isEmpty()) continue;
                suffix = bindings.join(QStringLiteral(" │ "));
            } else {
                if (it->shortcut.isEmpty()) continue;
                keys.insert(VimOptions::chord(it->shortcut, 0), {action, action});
                suffix = display(it->shortcut);
            }
            const auto decorate = [action, suffix] {
                if (!action->text().contains('\t'))
                    action->setText(action->text() + '\t' + suffix);
            };
            decorate();
            labels.append({action, connect(action, &QAction::changed, this, decorate)});
        }
        if (!extra.isEmpty()) {
            if (!arrow) {
                arrow = new QWidgetAction(&menu);
                arrow->setObjectName(QStringLiteral("showHiddenActions"));
                auto* widget = new ExpandArrow(menu);
                arrow->setText(widget->accessibleName());
                arrow->setDefaultWidget(widget);
                connect(&menu, &QMenu::hovered, widget, [widget] { widget->update(); });
            }
            menu.addAction(arrow);
        }
        // Qt skips both Show and aboutToHide when no actions remain.
        if (menu.isEmpty()) QTimer::singleShot(0, this, [this] {
            if (!menu.isVisible()) restore();
        });
    }

    bool eventFilter(QObject*, QEvent* event) override
    {
        if (arrow && !expanded && (event->type() == QEvent::KeyPress
            || event->type() == QEvent::Leave || event->type() == QEvent::Hide)) {
            auto* widget = static_cast<ExpandArrow*>(arrow->defaultWidget());
            widget->pointer = widget->pressed = false;
            widget->update();
        }
        if (arrow && !expanded && (event->type() == QEvent::MouseMove
            || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease
            || event->type() == QEvent::MouseButtonDblClick)) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            auto* widget = static_cast<ExpandArrow*>(arrow->defaultWidget());
            widget->pointer = menu.actionAt(mouse->pos()) == arrow;
            widget->pressed = mouse->buttons() & Qt::LeftButton;
            widget->update();
            if (widget->pointer
                && (event->type() == QEvent::MouseMove || mouse->button() == Qt::LeftButton)) {
                if (event->type() == QEvent::MouseButtonRelease) expand(false);
                else if (menu.activeAction() != arrow) menu.setActiveAction(arrow);
                return true;
            }
        }
        if (event->type() != QEvent::KeyPress && event->type() != QEvent::ShortcutOverride) return false;
        auto* key = static_cast<QKeyEvent*>(event);
        if (arrow && menu.activeAction() == arrow && (key->key() == Qt::Key_Return
            || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Space || key->key() == Qt::Key_Right)) {
            key->accept();
            if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) expand(true);
            return true;
        }
        const auto shortcut = keys.value(VimOptions::eventStroke(*key));
        auto action = shortcut.target;
        if (!shortcut.row || !shortcut.row->isVisible() || !shortcut.row->isEnabled() || !action) return false;
        key->accept();
        if (event->type() == QEvent::ShortcutOverride || key->isAutoRepeat()) return true;
        if (action->menu()) {
            menu.setActiveAction(action);
        } else {
            menu.close();
            if (action) action->trigger();
        }
        return true;
    }
public:
    MenuKeys(QMenu& target, Group scope, std::function<Group()> resolve)
        : QObject(&target), menu(target), group(scope), resolveGroup(std::move(resolve))
    {
        menu.installEventFilter(this);
        connect(preferences(), &MLOptionObject::changed, this, [this] {
            if (!menu.isVisible()) restore();
        });
        connect(&menu, &QMenu::aboutToShow, this, &MenuKeys::prepare);
        connect(&menu, &QMenu::aboutToHide, this, &MenuKeys::restore);
    }
};
}

MLOptionObject* preferences()
{
    return cache().option;
}

bool threadComboUsesNewTab()
{
    return threadCombo().tabOnly();
}

int hoverPosition(const char* id)
{
    const auto item = choices(Hover).value(QString::fromLatin1(id));
    return item.hidden ? -1 : item.position;
}

void install(QMenu& menu, Group group, std::function<Group()> resolve)
{
    if (group == Message) menu.setProperty("_matterleast_alignShortcuts", true);
    new MenuKeys(menu, group, std::move(resolve));
}

struct Page::Row : QCheckBox {
    const Entry& entry;
    Group group;
    QKeySequenceEdit* edit = nullptr;
    QWidget* label = nullptr;
    ThemeIconButton* info = nullptr;
    QPushButton* clear = nullptr;
    QToolButton* up = nullptr;
    QToolButton* down = nullptr;
    Row(const Entry& item, Group scope, QWidget* parent)
        : QCheckBox(parent), entry(item), group(scope)
    {
        setObjectName(path(group, entry.id));
        setAccessibleName(ContextMenus::text(entry.title));
    }
};

void Page::arrange(Group group)
{
    int index = 0;
    Row* previous = nullptr;
    for (auto* row : rows) {
        if (row->group != group) continue;
        auto* grid = static_cast<QGridLayout*>(row->parentWidget()->layout());
        if (previous) QWidget::setTabOrder(previous->down, row);
        row->up->setEnabled(previous != nullptr);
        row->down->setEnabled(true);
        grid->addWidget(row, ++index, 0);
        grid->addWidget(row->label, index, 1);
        QWidget* lastControl = row;
        if (row->edit) {
            lastControl = row->clear;
            QWidget::setTabOrder(row, row->edit);
            QWidget::setTabOrder(row->edit, row->clear);
            grid->addWidget(row->edit, index, 2);
            grid->addWidget(row->clear, index, 3);
        } else if (row->info) {
            lastControl = row->info;
            grid->addWidget(row->info, index, 2, Qt::AlignLeft);
            QWidget::setTabOrder(row, row->info);
        }
        QWidget::setTabOrder(lastControl, row->up);
        QWidget::setTabOrder(row->up, row->down);
        grid->addWidget(row->up, index, 4);
        grid->addWidget(row->down, index, 5);
        previous = row;
    }
    if (previous) previous->down->setEnabled(false);
}

Page::Page(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    auto* choice = new QComboBox(this);
    choice->setObjectName(QStringLiteral("contextMenuGroup"));
    choice->setAccessibleName(text("Menu"));
    layout->addWidget(choice);
    auto* pages = new QStackedWidget(this);
    layout->addWidget(pages);
    const auto values = preferences()->value().toMap();
    for (const auto& section : sections) {
        choice->addItem(text(section.title));
        auto* scroll = new QScrollArea(pages);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        pages->addWidget(scroll);
        auto* body = new QWidget(scroll);
        scroll->setWidget(body);
        auto* grid = new QGridLayout(body);
        grid->setColumnStretch(1, 1);
        grid->addWidget(new QLabel(text("Show"), body), 0, 0);
        grid->addWidget(new QLabel(text("Action"), body), 0, 1);
        if (section.group != Hover) grid->addWidget(new QLabel(text("Shortcut"), body), 0, 2);
        QVector<const Entry*> ordered;
        for (const auto& entry : entries)
            if (entry.groups & section.group) ordered.append(&entry);
        const auto& actions = choices(section.group);
        std::sort(ordered.begin(), ordered.end(), [&actions](const Entry* a, const Entry* b) {
            return actions.value(QString::fromLatin1(a->id)).position
                < actions.value(QString::fromLatin1(b->id)).position;
        });
        for (const auto* item : ordered) {
            const auto& entry = *item;
            auto* row = new Row(entry, section.group, body);
            rows.append(row);
            row->setChecked(!actions.value(QString::fromLatin1(entry.id)).hidden);
            auto* title = new QLabel(text(entry.title), body);
            title->setWordWrap(true);
            title->setBuddy(row);
            row->label = title;
            const bool combo = row->group == Message && QLatin1String(entry.id) == Id::OpenCombo;
            if (combo) {
                row->label = new QWidget(body);
                auto* line = new QHBoxLayout(row->label);
                line->setContentsMargins(0, 0, 0, 0);
                auto* suffix = new QLabel(text("(combo)"), row->label);
                suffix->setForegroundRole(QPalette::PlaceholderText);
                suffix->setBuddy(row);
                line->addWidget(title);
                line->addWidget(suffix);
                line->addStretch();
                row->setAccessibleName(title->text() + ' ' + suffix->text());
            }
            const auto moveButton = [this, row, body, scroll](int delta) {
                auto* button = new QToolButton(body);
                button->setArrowType(delta < 0 ? Qt::UpArrow : Qt::DownArrow);
                button->setObjectName(row->objectName() + (delta < 0 ? "/up" : "/down"));
                button->setToolTip(delta < 0 ? QCoreApplication::translate("ContextMenus", "Move up")
                                             : QCoreApplication::translate("ContextMenus", "Move down"));
                button->setAccessibleName(button->toolTip() + ' ' + row->accessibleName());
                connect(button, &QToolButton::clicked, this, [this, row, scroll, delta] {
                    const int from = int(rows.indexOf(row));
                    const int to = from + delta;
                    if (!rows.value(to) || rows.at(to)->group != row->group) return;
                    rows.move(from, to);
                    arrange(row->group);
                    row->parentWidget()->layout()->activate();
                    scroll->ensureWidgetVisible(row);
                });
                return button;
            };
            row->up = moveButton(-1);
            row->down = moveButton(1);
            if (section.group == Hover) continue;
            if (combo) {
                auto* info = row->info = new ThemeIconButton(body);
                info->setObjectName(row->objectName() + "/info");
                info->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/menu-info"));
                info->setIconSize(QSize(16, 16));
                info->setFixedSize(24, 24);
                info->setAutoDefault(false);
                info->setToolTip(text("Set shortcuts on the Open thread and Open in new tab rows, even when unchecked. With one shortcut, the menu shows and runs that action. Otherwise, clicking opens the thread normally."));
                info->setAccessibleName(info->toolTip());
                connect(info, &QPushButton::clicked, info, [info] {
                    QToolTip::showText(info->mapToGlobal(info->rect().bottomLeft()), info->toolTip(), info);
                });
                continue;
            }
            auto* edit = new QKeySequenceEdit(binding(values, row->objectName(), entry), body);
            row->edit = edit;
            edit->setAccessibleName(ContextMenus::text(entry.title));
            edit->setObjectName(row->objectName() + "/key");
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
            edit->setMaximumSequenceLength(1);
#endif
            auto* clear = new QPushButton(text("Clear"), body);
            row->clear = clear;
            clear->setAutoDefault(false);
            clear->setAccessibleName(text("Clear") + ' ' + text(entry.title));
            connect(clear, &QPushButton::clicked, edit, &QKeySequenceEdit::clear);
        }
        arrange(section.group);
        grid->setRowStretch(int(ordered.size()) + 1, 1);
    }
    connect(choice, qOverload<int>(&QComboBox::currentIndexChanged), pages, &QStackedWidget::setCurrentIndex);
    auto* reset = new QPushButton(text("Reset to defaults"), this);
    reset->setObjectName(QStringLiteral("contextMenuReset"));
    reset->setAutoDefault(false);
    layout->addWidget(reset, 0, Qt::AlignLeft);
    connect(reset, &QPushButton::clicked, this, [this, choice] {
        const auto group = sections[choice->currentIndex()].group;
        auto first = std::find_if(rows.begin(), rows.end(), [group](Row* row) { return row->group == group; });
        const auto last = std::find_if(first, rows.end(), [group](Row* row) { return row->group != group; });
        std::sort(first, last, [](Row* a, Row* b) { return &a->entry < &b->entry; });
        arrange(group);
        for (auto* row : rows) {
            if (row->group != group) continue;
            row->setChecked(!row->entry.hiddenByDefault);
            if (row->edit) row->edit->setKeySequence(binding({}, {}, row->entry));
        }
    });
}

bool Page::validate()
{
    QSet<QString> used;
    const bool combo = findChild<QCheckBox*>(path(Message, Id::OpenCombo))->isChecked();
    for (auto* row : rows) {
        if (!row->edit) continue;
        const auto sequence = VimOptions::normalize(row->edit->keySequence());
        if (sequence.isEmpty()) continue;
        const auto key = VimOptions::chord(sequence, 0);
        const bool active = row->isChecked() || (combo && row->group == Message
            && ThreadCombo::uses(QString::fromLatin1(row->entry.id)));
        const auto identity = QString::number(row->group) + '/' + QString::number(key);
        if (sequence.count() != 1 || key == Qt::Key_Escape || key == Qt::Key_Return
            || key == Qt::Key_Enter || key == Qt::Key_Tab || key == Qt::Key_Backtab
            || (key >= Qt::Key_Home && key <= Qt::Key_PageDown)
            || (active && used.contains(identity))) {
            QMessageBox::warning(this, text("Context menus"), text(row->entry.title) + "\n"
                + text("Use one shortcut per visible action. Menu navigation keys are reserved."));
            return false;
        }
        if (active) used.insert(identity);
    }
    return true;
}

void Page::apply()
{
    QVariantMap values;
    for (const auto& section : sections) {
        QStringList order;
        for (const auto* row : rows)
            if (row->group == section.group) order.append(QString::fromLatin1(row->entry.id));
        if (order != defaultOrder(section.group)) values.insert(path(section.group, "order"), order);
    }
    for (auto* row : rows) {
        const auto name = row->objectName();
        const bool hidden = !row->isChecked();
        if (hidden != row->entry.hiddenByDefault) values.insert(name + "/hidden", hidden);
        if (!row->edit) continue;
        const auto key = VimOptions::normalize(row->edit->keySequence());
        if (key != binding({}, {}, row->entry)) values.insert(name, key.toString(QKeySequence::PortableText));
    }
    preferences()->setValue(values);
}
} // namespace Mattermost::ContextMenus
