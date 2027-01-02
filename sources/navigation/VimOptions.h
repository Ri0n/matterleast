#pragma once

#include "options/MLOptions.h"
#include "LinkHints.h"
#include <QCoreApplication>
#include <QKeySequence>
#include <QKeyEvent>
#include <QVector>

namespace Mattermost::VimOptions {
inline constexpr int ZoneBorderWidth = 2;
enum Command {
    Down, Up, HalfDown, HalfUp, PreviousRow, NextRow, Back, Forward, Newest, NextTab, PreviousTab,
    Channels, Activity, Sidebar, SidebarTop, Personal, Drafts, Saved, Mentions, Pinned,
    Main, Left, Right, Composer, EditPrevious, Insert, AlternateInsert,
    Find, Follow, FollowTab, FollowSidebar, Cancel, HintBackspace, Count
};

enum Scope { Timeline = 1, SidebarList = 2, Editor = 4, OtherPane = 8,
             Collection = 16, Search = 32, Lists = Timeline | SidebarList | Collection | Search,
             Panes = Lists | OtherPane, Everywhere = Panes | Editor };
struct Binding {
    const char* name;
    const char* title;
    const char* initial;
    int scopes;
    enum Behavior { Window, Local, Movement };
    Behavior behavior = Window;
};

inline constexpr Binding commands[] = {
    {"down", QT_TRANSLATE_NOOP("VimOptions", "Scroll down"), "J", Lists, Binding::Movement},
    {"up", QT_TRANSLATE_NOOP("VimOptions", "Scroll up"), "K", Lists, Binding::Movement},
    {"halfDown", QT_TRANSLATE_NOOP("VimOptions", "Half page down"), "Ctrl+D", Lists, Binding::Movement},
    {"halfUp", QT_TRANSLATE_NOOP("VimOptions", "Half page up"), "Ctrl+U", Lists, Binding::Movement},
    {"previousRow", QT_TRANSLATE_NOOP("VimOptions", "Previous message or conversation"), "Up", Lists, Binding::Movement},
    {"nextRow", QT_TRANSLATE_NOOP("VimOptions", "Next message or conversation"), "Down", Lists, Binding::Movement},
    {"back", QT_TRANSLATE_NOOP("VimOptions", "Back in history"), "Ctrl+O", Everywhere},
    {"forward", QT_TRANSLATE_NOOP("VimOptions", "Forward in history"), "Ctrl+I", Everywhere},
    {"newest", QT_TRANSLATE_NOOP("VimOptions", "Newest message or end of list"), "Shift+G", Lists, Binding::Local},
    {"nextTab", QT_TRANSLATE_NOOP("VimOptions", "Next tab"), "G, T", Everywhere},
    {"previousTab", QT_TRANSLATE_NOOP("VimOptions", "Previous tab"), "G, Shift+T", Everywhere},
    {"channels", QT_TRANSLATE_NOOP("VimOptions", "Focus Channels"), "G, C", Everywhere},
    {"activity", QT_TRANSLATE_NOOP("VimOptions", "Focus Activity"), "G, A", Everywhere},
    {"sidebar", QT_TRANSLATE_NOOP("VimOptions", "Focus sidebar"), "G, S", Everywhere},
    {"sidebarTop", QT_TRANSLATE_NOOP("VimOptions", "Top of sidebar"), "G, G", SidebarList, Binding::Local},
    {"personal", QT_TRANSLATE_NOOP("VimOptions", "Open Personal"), "G, Shift+P", Everywhere},
    {"drafts", QT_TRANSLATE_NOOP("VimOptions", "Open Drafts"), "G, Shift+D", Everywhere},
    {"saved", QT_TRANSLATE_NOOP("VimOptions", "Open Saved"), "G, Shift+S", Everywhere},
    {"mentions", QT_TRANSLATE_NOOP("VimOptions", "Open Recent Mentions"), "G, Shift+M", Everywhere},
    {"pinned", QT_TRANSLATE_NOOP("VimOptions", "Open pinned messages"), "G, P", Timeline, Binding::Local},
    {"main", QT_TRANSLATE_NOOP("VimOptions", "Focus main pane"), "G, M", Everywhere},
    {"left", QT_TRANSLATE_NOOP("VimOptions", "Move focus left"), "G, H", Everywhere},
    {"right", QT_TRANSLATE_NOOP("VimOptions", "Move focus right"), "G, L", Everywhere},
    {"composer", QT_TRANSLATE_NOOP("VimOptions", "Focus composer"), "G, I", Timeline | Editor, Binding::Local},
    {"editPrevious", QT_TRANSLATE_NOOP("VimOptions", "Edit previous message"), "Up", Editor, Binding::Local},
    {"insert", QT_TRANSLATE_NOOP("VimOptions", "Start typing"), "I", Timeline | Editor | Search, Binding::Local},
    {"alternateInsert", QT_TRANSLATE_NOOP("VimOptions", "Start typing (alternate)"), "Shift+I", Timeline | Editor | Search, Binding::Local},
    {"find", QT_TRANSLATE_NOOP("VimOptions", "Find"), "/", Timeline | SidebarList, Binding::Local},
    {"follow", QT_TRANSLATE_NOOP("VimOptions", "Follow"), "F", Panes, Binding::Local},
    {"followTab", QT_TRANSLATE_NOOP("VimOptions", "Follow in new tab"), "Shift+F", Panes, Binding::Local},
    {"followSidebar", QT_TRANSLATE_NOOP("VimOptions", "Follow sidebar"), "Alt+F", Everywhere},
    {"cancel", QT_TRANSLATE_NOOP("VimOptions", "Cancel or leave mode"), "Esc", Everywhere, Binding::Local},
    {"hintBackspace", QT_TRANSLATE_NOOP("VimOptions", "Erase last hint letter"), "Backspace", Everywhere, Binding::Local}
};
static_assert(sizeof(commands) / sizeof(Binding) == Count);

inline QString title(int i)
{
    return QCoreApplication::translate("VimOptions", commands[i].title);
}
inline constexpr int defaultDistance = 60;
inline MLOptionObject* scrollDistance()
{
    return MLOptions::instance()->optionObject<int>(QStringLiteral("navigation/vim/scrollDistance"), defaultDistance);
}
inline MLOptionObject* enabled()
{
    return MLOptions::instance()->optionObject<bool>(QStringLiteral("navigation/vimEnabled"), false);
}
inline MLOptionObject* option(int i)
{
    return MLOptions::instance()->optionObject<QString>(
        QStringLiteral("navigation/vim/") + QString::fromLatin1(commands[i].name),
        QString::fromLatin1(commands[i].initial));
}
inline QKeySequence binding(int i)
{
    return QKeySequence::fromString(option(i)->value().toString(), QKeySequence::PortableText);
}
inline int chord(const QKeySequence& seq, int i)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return seq[i].toCombined();
#else
    return seq[i];
#endif
}
inline int commandKey(int key)
{
    if (key < 0x410 || key > 0x42f) return key;
    const auto russian = QStringLiteral("ЙЦУКЕНГШЩЗФЫВАПРОЛДЯЧСМИТЬ");
    const auto index = russian.indexOf(QChar(ushort(key)));
    return index < 0 ? key : QStringLiteral("QWERTYUIOPASDFGHJKLZXCVBNM").at(index).unicode();
}
// The Russian layout puts a period on the US slash key. Check the
// physical key so a period on an English layout stays independently bindable.
inline bool slashPosition(const QKeyEvent& event)
{
#if defined(Q_OS_WIN)
    return event.nativeScanCode() == 0x35;
#elif defined(Q_OS_MACOS)
    return event.nativeVirtualKey() == 0x2c;
#else
    return event.nativeScanCode() == 61; // XKB AB10
#endif
}

inline int eventStroke(const QKeyEvent& event)
{
    if (event.key() == Qt::Key_Period && slashPosition(event))
        return Qt::Key_Slash | int(event.modifiers());
    if (event.modifiers() == Qt::ShiftModifier && event.text() == QStringLiteral("/"))
        return Qt::Key_Slash;
    return commandKey(event.key()) | int(event.modifiers());
}

inline QKeySequence append(const QKeySequence& prefix, int stroke)
{
    if (prefix.count() >= 4) return {};
    int keys[4] = {};
    for (int i = 0; i < prefix.count(); ++i) keys[i] = chord(prefix, i);
    keys[prefix.count()] = stroke;
    return QKeySequence(keys[0], keys[1], keys[2], keys[3]);
}
inline QKeySequence normalize(const QKeySequence& seq)
{
    QKeySequence result;
    for (int i = 0; i < seq.count(); ++i) {
        const int key = chord(seq, i);
        result = append(result, commandKey(key & ~int(Qt::KeyboardModifierMask))
                                | (key & int(Qt::KeyboardModifierMask)));
    }
    return result;
}

inline QString conflict(const QVector<QKeySequence>& keys, int reverse = Qt::ShiftModifier,
                        const QKeySequence& switchKey = {})
{
    if (keys[Cancel].count() != 1 || keys[HintBackspace].count() > 1)
        return QCoreApplication::translate("VimOptions", "Cancel requires one key combination. Hint deletion accepts at most one.");
    for (int i = 0; i < Count; ++i) {
        if (keys[i].isEmpty()) continue;
        if (switchKey.count() == 1)
            for (int k = 0; k < keys[i].count(); ++k)
                if (chord(keys[i], k) == chord(switchKey, 0))
                    return QCoreApplication::translate("VimOptions", "%1 conflicts with %2.")
                        .arg(title(i), switchKey.toString(QKeySequence::NativeText));
        if (i == Cancel || i == HintBackspace) {
            const int key = chord(keys[i], 0);
            const int mods = key & int(Qt::KeyboardModifierMask);
            if ((!mods || mods == reverse)
                && LinkHints::isHintKey(key & ~int(Qt::KeyboardModifierMask)))
                return QCoreApplication::translate("VimOptions", "%1 conflicts with %2.").arg(title(i), title(Follow));
        }
        for (int j = 0; j < i; ++j) {
            if (keys[j].isEmpty() || (i == HintBackspace && j != Cancel)) continue;
            // Composer-only commands and pane-only movements never compete.
            if (!(commands[i].scopes & commands[j].scopes)) continue;
            bool clash = keys[i].matches(keys[j]) != QKeySequence::NoMatch
                || keys[j].matches(keys[i]) != QKeySequence::NoMatch;
            if (i == Cancel)
                for (int k = 0; k < keys[j].count(); ++k)
                    clash |= chord(keys[j], k) == chord(keys[i], 0);
            if (clash)
                return QCoreApplication::translate("VimOptions", "%1 conflicts with %2.").arg(title(i), title(j));
        }
    }
    return {};
}

inline MLOptionObject* modifierOption()
{
    return MLOptions::instance()->optionObject<int>(
        QStringLiteral("navigation/vim/reverseTabModifier"), int(Qt::ShiftModifier));
}
inline Qt::KeyboardModifier modifier()
{
    return Qt::KeyboardModifier(modifierOption()->value().toInt());
}
inline QString modifierTitle()
{
    return QCoreApplication::translate("VimOptions", "Reverse tab choice");
}
inline char reservedHintLetter(const QKeySequence& shortcut)
{
    if (shortcut.count() != 1) return 0;
    const int key = chord(shortcut, 0);
    const int mods = key & int(Qt::KeyboardModifierMask);
    if (mods != int(modifier())) return 0;
    const int letter = commandKey(key & ~int(Qt::KeyboardModifierMask));
    return LinkHints::isHintKey(letter) ? char(letter) : 0;
}

inline QString modifierName(Qt::KeyboardModifier mod)
{
    return QKeySequence(int(mod) | Qt::Key_A).toString(QKeySequence::NativeText).chopped(1)
        .remove(QLatin1Char('+'));
}
}
