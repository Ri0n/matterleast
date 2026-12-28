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
header's close action and preserves drafts. Closing the docked thread or
active thread tab focuses the visible central timeline in both keyboard modes. Popups, modal dialogs, inline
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
anchored to the visible inline reply balloon or reply-count chip. Without a
visible thread button the hint uses the message body, including on roots
without replies. Type the letters on the yellow badge to
activate the same link or thread action as a click.
M (Ь on the Russian layout) toggles message menu hints. Type a teal label to
open that message's context menu in either a channel or a thread. Shift+F (Shift+А) toggles
the thread subscription once membership is known.
Backspace removes the last letter. Escape cancels without closing the chat.
I (Ш on the Russian layout) exits hint mode and focuses that conversation's
composer without typing the key or altering its draft. In Vim mode this
starts typing even if `gi` already focused the composer in normal mode.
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
the filter immediately and opens the highlighted conversation. In Vim
mode the configured channel switch shortcut works across all main window
zones, including typing with selected text. With Vim mode disabled, Ctrl+K
inserts a link when the composer has a selection. Ctrl+Alt+K inserts a link
in either mode. Ctrl+Shift+K opens the account conversation picker.

In Channels and Activity, Escape in the filter applies pending text immediately
and focuses the list. Up and Down also work while typing, keeping the cursor
in the filter and highlighting results without opening them. Each new query
highlights the first matching conversation, skipping group headings.
When all matching Channels rows are collapsed, Enter in the field opens
the first match without expanding its group. Immediate rejection (including a stale channel row) keeps the query
and any still-valid highlight. Dispatching an asynchronous membership or
post lookup counts as acceptance. A later failure leaves newer searches alone. Escape in the list clears
the query before any thread-close action. With no query, Escape in the field
simply returns focus to the list. Vim hints also work on filtered rows.
Opening a result with Enter or a hint clears the query. Cancelling hints or
opening a context menu leaves it intact.
Alt+Up/Down cycles through expanded channel rows in tree order. Adding Shift
includes unread rows inside collapsed categories without expanding them. Hidden
rows are excluded and account identity is preserved. Ctrl+U attaches a file
in the focused conversation. Ctrl+Shift+A opens settings. Ctrl+1 through
Ctrl+9 select tabs by position. Ctrl+Tab and Ctrl+Shift+Tab supplement the
existing page-key bindings.

## Desktop Vim mode

Settings → Navigation → Vim mode enables modal keyboard navigation. It defaults
to off. Every command and the reverse-tab modifier can be rebound there.
Record up to four key combinations in order. Commands may share a prefix
but a complete command cannot also start a longer one. Clear removes a
binding. Cancel requires one combination and must remain available during
a sequence. Erase last hint letter takes at most one combination and defaults
to Backspace. Reset restores all Vim defaults. Accepting settings updates
dispatch and Keyboard shortcuts help. The ordinary shortcut catalog, post
menu accelerators and Alt+F hints remain independent.

The channel switch shortcut takes precedence in every main-window zone.
Settings reject Vim sequences containing that shortcut. Each window installs
its Vim event filter only while enabled. Sidebar hints discard stale targets
immediately and rebuild visible rows once per burst of view changes. The
sidebar views own destination resolution for both mouse and hint activation.

The keys below are defaults.

A highlight outlines the active sidebar, central timeline, right-hand thread
or composer. The sidebar outline includes the user block, filter and tabs
and ends at the bottom of the active list. The composer outline encloses the full panel, including its
action buttons, staged attachments and pinned formatting tools. The floating
formatting toolbar stays beneath the outline on every appearance. Keyboard
focus stays in the editor. The caret is hidden in normal mode and reappears
when typing starts. A thread in a central tab occupies the main zone. Type sequences
one key at a time. Escape cancels an unfinished sequence.

| Keys | Action |
| --- | --- |
| j / k | Scroll down / up by the configured distance (1–1000 logical pixels, default 60, rounded to at least one row in item-based trees) |
| Up / Down | Align the nearest message bottom above / below the viewport bottom, step through collection rows, or browse sidebar conversations |
| Ctrl+D / Ctrl+U | Scroll down / up half a viewport |
| Ctrl+O / Ctrl+I | Go back / forward in the window’s navigation history |
| G (Shift+G) | Jump to the newest message in the focused channel or thread, or the end of the loaded collection or sidebar list |
| gt / gT | Cycle tabs forward / backward and focus main |
| gc / ga / gs | Focus Channels / Activity / current sidebar tab |
| gg | Focus the current sidebar list and scroll to the top |
| gp | Open pinned messages in the focused channel when pins are available |
| gP / gD / gS / gM | Open Personal / Drafts / Saved / Recent Mentions using the sidebar footer account and focus the main pane |
| gm / gh / gl | Focus main / move left / move right |
| gi | Focus the composer in normal mode |
| Up | From an empty normal-mode composer, edit your latest loaded message in that conversation and start typing |
| i / I | Start typing in the composer or return from Search results to the query editor |
| / | Find in the focused conversation or select the filter text in the current sidebar tab |
| f / F | Follow a visible target / prefer a new tab |

On the standard Russian layout, both the physical US slash key (period)
and the slash typed with Shift+Backslash match a Vim `/` binding.

Message steps use the focused timeline, skip presentation rows and stop at
the ends. Half-page and message steps are independent of the pixel setting.
Settings and key dispatch use the same command scopes. Edit previous message
can reuse a pane-only shortcut such as Find or Previous message. Commands
available in both scopes still conflict with either binding.

In Channels and Activity, arrow navigation starts at the active row or falls
back to the first visible conversation. The hover-style keyboard highlight
is independent of the active selection and is shared by search in both modes.
Enter and Follow select the row when it opens in the current tab. A rejected
open preserves the selection, highlight and filter. Escape clears the highlight outside
search. Moving to another pane or sidebar tab also clears it.

In Channels and Activity, unused keys no longer select rows by name or
activate them. The sidebar filter still accepts text, and window shortcuts,
Tab and idle Escape retain their normal behavior.

Clicking the composer starts typing. Escape leaves typing, then returns from
the composer to its timeline. Idle Escape retains the ordinary thread-close
behavior. Ctrl+U retains its attachment action while typing.

Message Search opens with a dashed outline around the query editor. Escape
dismisses an open completion popup first. With the popup closed, Escape
keeps the query and focuses the results. Enter accepts a completion or,
when no completion is active, submits the query and focuses the results.
From results, `i` or `I` returns to the query by default. Holding
either key leaves the text intact. Idle Escape in the results goes back.

Vim Follow uses the Alt+F alphabet. If the channel switch shortcut uses a
hint letter with the reverse-tab modifier, main-window labels omit that
letter. Changing either binding dismisses active Vim hints.

Vim Follow places the message menu hint just left of the author name or,
for grouped messages, the first visible line of text.
Message hints fit the line height and stay aligned with their own row even when the interface font is larger than the chat font.
Link, mention and thread button hints sit to the right of their targets. At the viewport edge they move below or above the target.
The thread button hint opens the thread directly, including the balloon on an inline reply. **Follow** (f) uses the
configured presentation. **Follow in new tab** (F) opens a new tab.

Message header hints open the message menu. Select Open thread (T) for
the configured presentation or press
Shift+T for a new tab. Shift+F toggles the subscription. These are the
default menu shortcuts and can be customized independently of Vim mode.

Cancel (Escape by default) leaves pinned messages and returns to the channel timeline.
Drafts, Saved, Recent Mentions, Search and pinned messages support the same scrolling, row stepping
and pane navigation as the timeline. G moves to the bottom of the loaded list.
Follow gives separate hints to the title jump, message menu, thread balloon
and inline links. **Follow in new tab** on a draft title opens its conversation in a tab,
restores the exact draft and focuses the composer for typing. Composer and
Find bindings do not apply while browsing these lists.

Sidebar rows and body links open directly. For targets that support tabs,
hold the **Reverse tab choice** modifier (Shift by default) on the final
hint letter to swap the tab behavior. Usernames open profiles and external
links retain normal browser handling.

The navigation controller owns modal routing. Hints only inspect visible
widgets and rows. Revalidate position and destination identity before dispatch
because timeline and sidebar updates can replace a row during a sequence.
