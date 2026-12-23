# Navigation tab and exit shortcuts

These window-level shortcuts operate on the [central navigation tabs](navigation-tabs.md)
and the application exit path. They do not create a second navigation model; they
route through the existing tab controller.

| Shortcut | Action |
| --- | --- |
| `Ctrl+F` (platform Find) | Search the focused channel or find text in the focused thread |
| `Ctrl+W` | Close the active central navigation tab |
| `Ctrl+PgUp` | Activate the previous navigation tab (wrap-around) |
| `Ctrl+PgDn` | Activate the next navigation tab (wrap-around) |
| `Ctrl+Shift+Q` | Quit the application |

## Tab shortcuts

`NavigationUiController` owns the tab shortcuts next to the browser Back/Forward
shortcuts. They are created in `setupTabShortcuts()` once the tab bar exists.

- `Ctrl+W` is equivalent to the tab's X button / middle-click: it calls
  `closeTab(activeTabIndex)` and never closes a docked right-hand thread. It is a
  no-op when there is at most one tab (the model's empty-fallback would only
  recreate a tab) and when the current central surface is a collection page
  (Saved, Drafts, Search) rather than a tab, so a background tab is never closed
  while an unrelated page is visible.
- `Ctrl+PgUp` / `Ctrl+PgDn` cycle with wrap-around through
  `activateTab(index)`, which performs the outgoing bookmark save and incoming
  restore. They are no-ops when there is at most one tab. Unlike `Ctrl+W`,
  cycling is allowed while a collection page is visible so it is a way back into
  the tab set.
- Cycling uses `NavigationTabsModel::cycledIndex()`, a pure wrap-around helper.
  An out-of-range `activeTabIndex` (for example `-1` before any tab is active)
  seeds the move from just before the first entry when going forward and from the
  first entry when going backward, rather than restarting from `0`.

## Close thread with Escape

Plain Escape first cancels whole-message selection in the focused visible chat
or, if focus stayed elsewhere after a drag, in the other visible pane of the
same window. Each press clears at most one selection and preserves drafts.

Escape in an idle composer moves focus to its own timeline without changing
the draft. Enter (or keypad Enter) in the focused timeline returns focus to
the composer on key release, so holding the key cannot send the draft.
Selections and other focused controls keep their normal behavior.

Escape outside the composer closes the visible right-hand thread, including
from the main channel timeline or sidebar. If focus is in a thread tab, that
tab closes instead; a detached thread closes only its own window. When only a
central thread tab is shown, Escape closes that tab. Closing uses the thread
header's close action and preserves drafts. Popups, modal dialogs, inline
Find, link hints and active composer operations (completion, recording,
editing or quoted reply) take precedence.

## Find shortcut

The main window picks the visible conversation that owns keyboard focus. If focus
is outside a conversation it uses the central conversation, or the ordinary
message search when a collection is visible. A detached thread has its own
window-level Find shortcut. Docked and tabbed threads share the main shortcut.
Find in thread in the thread menu opens the same inline control. Enter starts
the query or advances to the next match. Escape from the control closes it.

## Exit shortcut

`Ctrl+Shift+Q` is the final Quit action in the sidebar menu (after a separator),
with `Qt::ApplicationShortcut` and
`QAction::QuitRole`. It calls `qApp->quit()`, the same path as the tray Quit
action, so `QApplication::aboutToQuit` saves the main-window and navigation
session state and the tray "hide on close" behavior is not triggered.

On Unix desktops, SIGINT (terminal Ctrl+C) and SIGTERM enter the same normal Qt quit path via a nonblocking self-pipe and QSocketNotifier. The POSIX handler writes a byte only; `aboutToQuit` and the existing destructor save navigation sessions in the GUI thread. A second signal of the same kind can force termination if shutdown is stuck. SIGKILL and crashes cannot guarantee a final checkpoint.

Account disconnection belongs to the Servers tab; the sidebar menu does not
contain a global or implicitly selected-account Logout action.

## Message link hints

Press Alt+F in a channel or thread to label visible links in message bodies.
In a channel, visible interactive messages also get a thread-opening hint,
anchored to the reply-count chip when visible or otherwise to the message body
(including roots without replies). Type the letters on the yellow badge to
activate the same link or thread action as a click.
M (Ь on the Russian layout) toggles message menu hints. Type a teal label to
open that message's context menu in either a channel or a thread. T (Е) toggles
the thread subscription once membership is known.
Backspace removes the last letter. Escape cancels without closing the chat.
I (Ш on the Russian layout) exits hint mode and focuses that conversation's
composer without typing the key or altering its draft.
The Keyboard shortcuts settings page can change or clear this binding.
The shortcut uses the Find focus policy, including detached threads. Keyboard
focus stays with the editor. Up/Down, PgUp/PgDn and the mouse wheel scroll
within hint mode; labels and any typed prefix reset while the viewport moves.
An empty viewport still allows scrolling for more targets. Clicking or leaving
the window cancels the mode.

The frontend supplies an ordered snapshot of visible targets. The standalone
navigation/LinkHints.h selector assigns prefix-free codes and matches Latin
and Russian home-row input. A terminal frontend can supply its own visible
targets, draw matching suffixes and dispatch the selected index. Widgets
validates the original visible anchor, position and href or post identity
before activation. No hidden history is loaded to construct hints.

## Keyboard shortcut registry

Settings → Keyboard shortcuts edits the same command catalog used by Help →
Keyboard shortcuts (Ctrl+/). Changes are staged until acceptance. An empty
binding disables the command. Reset restores defaults in the editor. Duplicate
bindings, bare typing keys, multiple chords and reserved editing/history keys
are rejected. The shared QtCore catalog owns stable IDs, descriptions and
desktop defaults. The Widgets layer handles QKeySequence, settings and dispatch.
Media viewer and call controls remain local to their respective windows.

Ctrl+K focuses the Channels filter and selects the current query. Enter applies
the filter immediately and opens the first matching conversation. With a
selection in the message editor Ctrl+K inserts a link, as does Ctrl+Alt+K
regardless of selection. Ctrl+Shift+K opens the account conversation picker.
Alt+Up/Down cycles through expanded channel rows in tree order. Adding Shift
includes unread rows inside collapsed categories without expanding them. Hidden
rows are excluded and account identity is preserved. Ctrl+U attaches a file
in the focused conversation. Ctrl+Shift+A opens settings. Ctrl+1 through
Ctrl+9 select tabs by position. Ctrl+Tab and Ctrl+Shift+Tab supplement the
existing page-key bindings.
