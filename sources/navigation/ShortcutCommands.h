// SPDX-License-Identifier: MIT
#pragma once
#include <QCoreApplication>

namespace Mattermost::Shortcuts {

// Stable IDs and descriptions are shared. Frontends choose their own bindings.
enum Command {
    Help,
    Preferences,
    Find,
    Hints,
    Attach,
    Quit,
    Switch,
    Direct,
    Previous,
    Next,
    PreviousUnread,
    NextUnread,
    CloseTab,
    PreviousTab,
    NextTab,
    PreviousTabAlt,
    NextTabAlt,
    Tab1,
    Tab2,
    Tab3,
    Tab4,
    Tab5,
    Tab6,
    Tab7,
    Tab8,
    Tab9,
    Link,
    Bold,
    Italic,
    Strike,
    InlineCode,
    CodeBlock,
    ShowToolbar,
    HideToolbar,
    Count
};

struct Descriptor {
    const char* id;
    const char* group;
    const char* title;
    const char* desktopDefault;
};

inline constexpr Descriptor commands[] = {
    {"Help", QT_TRANSLATE_NOOP("Shortcuts", "Window"), QT_TRANSLATE_NOOP("Shortcuts", "Keyboard shortcuts"), "Ctrl+/"},
    {"Preferences", QT_TRANSLATE_NOOP("Shortcuts", "Window"), QT_TRANSLATE_NOOP("Shortcuts", "Open settings"), "Ctrl+Shift+A"},
    {"Find", QT_TRANSLATE_NOOP("Shortcuts", "Window"), QT_TRANSLATE_NOOP("Shortcuts", "Search the current conversation"), "Ctrl+F"},
    {"Hints", QT_TRANSLATE_NOOP("Shortcuts", "Window"), QT_TRANSLATE_NOOP("Shortcuts", "Show link and thread hints"), "Alt+F"},
    {"Attach", QT_TRANSLATE_NOOP("Shortcuts", "Window"), QT_TRANSLATE_NOOP("Shortcuts", "Attach a file"), "Ctrl+U"},
    {"Quit", QT_TRANSLATE_NOOP("Shortcuts", "Window"), QT_TRANSLATE_NOOP("Shortcuts", "Quit the application"), "Ctrl+Shift+Q"},
    {"Switch", QT_TRANSLATE_NOOP("Shortcuts", "Channels"), QT_TRANSLATE_NOOP("Shortcuts", "Find a channel or link selected text"), "Ctrl+K"},
    {"Direct", QT_TRANSLATE_NOOP("Shortcuts", "Channels"), QT_TRANSLATE_NOOP("Shortcuts", "New direct or group message"), "Ctrl+Shift+K"},
    {"Previous", QT_TRANSLATE_NOOP("Shortcuts", "Channels"), QT_TRANSLATE_NOOP("Shortcuts", "Previous channel"), "Alt+Up"},
    {"Next", QT_TRANSLATE_NOOP("Shortcuts", "Channels"), QT_TRANSLATE_NOOP("Shortcuts", "Next channel"), "Alt+Down"},
    {"PreviousUnread", QT_TRANSLATE_NOOP("Shortcuts", "Channels"), QT_TRANSLATE_NOOP("Shortcuts", "Previous unread channel"), "Alt+Shift+Up"},
    {"NextUnread", QT_TRANSLATE_NOOP("Shortcuts", "Channels"), QT_TRANSLATE_NOOP("Shortcuts", "Next unread channel"), "Alt+Shift+Down"},
    {"CloseTab", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Close tab"), "Ctrl+W"},
    {"PreviousTab", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Previous tab"), "Ctrl+PgUp"},
    {"NextTab", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Next tab"), "Ctrl+PgDown"},
    {"PreviousTabAlt", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Previous tab (alternate)"), "Ctrl+Shift+Tab"},
    {"NextTabAlt", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Next tab (alternate)"), "Ctrl+Tab"},
    {"Tab1", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 1"), "Ctrl+1"},
    {"Tab2", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 2"), "Ctrl+2"},
    {"Tab3", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 3"), "Ctrl+3"},
    {"Tab4", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 4"), "Ctrl+4"},
    {"Tab5", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 5"), "Ctrl+5"},
    {"Tab6", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 6"), "Ctrl+6"},
    {"Tab7", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 7"), "Ctrl+7"},
    {"Tab8", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 8"), "Ctrl+8"},
    {"Tab9", QT_TRANSLATE_NOOP("Shortcuts", "Tabs"), QT_TRANSLATE_NOOP("Shortcuts", "Go to tab 9"), "Ctrl+9"},
    {"Link", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Insert link"), "Ctrl+Alt+K"},
    {"Bold", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Bold"), "Ctrl+B"},
    {"Italic", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Italic"), "Ctrl+I"},
    {"Strike", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Strikethrough"), "Ctrl+Shift+X"},
    {"InlineCode", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Inline code"), "Ctrl+Alt+C"},
    {"CodeBlock", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Code block"), "Ctrl+Shift+C"},
    {"ShowToolbar", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Show formatting toolbar"), "Ctrl+Up"},
    {"HideToolbar", QT_TRANSLATE_NOOP("Shortcuts", "Message editor"), QT_TRANSLATE_NOOP("Shortcuts", "Hide formatting toolbar"), "Ctrl+Down"},
};
static_assert(sizeof(commands) / sizeof(commands[0]) == Count);

inline QString title(const char* text) { return QCoreApplication::translate("Shortcuts", text); }

} // namespace Mattermost::Shortcuts
