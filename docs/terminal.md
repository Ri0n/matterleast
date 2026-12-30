# Linux terminal frontend

Run `matterleast-tui` in a foreground UTF-8 terminal. The Linux client uses
ApplicationRuntime and the shared workspace tree for server management.
A matching cached sidebar or restored connection opens Channels automatically unless you already started
using another screen. On Servers, Enter activates the selected workspace and
opens Channels regardless of connection state. F3 opens Channels for the active workspace.
Ctrl+L resynchronizes dimensions and repaints the screen.

In the channel list, PgUp/PgDn or Ctrl+U/Ctrl+D move by one page with a
single overlapping row. Use Home/End or gg/G for the first and last rows.
Click the right-hand scroll track to jump without opening a channel.
In split mode the track occupies the divider.

Press F1 for grouped shortcuts. Use j/k, PgUp/PgDn or the wheel to scroll
short windows. The channel list and conversation scroll independently under
the pointer, without switching the open conversation.

In wide conversations, short posts share a row with the time and author.
Continuation lines align under the message. Narrow panes and long names use
a separate header. In the channel list › marks the keyboard selection, │ the
open chat, ● unread messages and @ mentions. These markers also work with
`--no-color`.

At 120×24 the conversation gets a frame. With at least 104 columns left after
the channel list and outer edge, a thread opens alongside its parent channel.
The editor stays with the thread when resizing. The background channel receives
no passive read grant. Click a channel, message, reply count, reaction, numbered
file or footer action to use it. Click HTTP(S) links to run xdg-open on the
client host. Use Shift with the mouse for terminal selection where supported.

## Daily commands

Press : outside text entry for the command list, Enter to run, Esc to cancel.
Commands use the open conversation or the server selected in the channel list.
No command invokes a shell.

The chat header reports the live event stream separately from HTTP requests.
During **Retrying** the backend automatically backs off. Use `:reconnect` to
retry immediately for this account. **Connecting** lasts until the stream
is verified. A successful login alone does not imply **Live**. The editor
remains usable during interruption. Sending still uses the normal outbox.
A reconnect never submits the draft or grants a new read intent.
The PTY suite tests a resumed stream, a new stream after a gap, and an HTTP
503 on the first attempt to submit a reply. The shared outbox retries with
the same pending post ID and destination. A server acknowledgement that changes
only a draft timestamp updates the editor's baseline without replacing pending
keystrokes. A change to text, quoted post, attachments or draft identity still
requires reconciliation.

| Input | Action |
| --- | --- |
| a or `:activity`, A or `:attention` | Open the active view's cross-server queue. In Activity, 1/2/3 toggle threads, channels and muted entries. X then y marks the filtered set read. |
| `:views` | Enter toggles an account in the current view. F2 selects another view. |
| `:saved`, `:drafts`, `:mentions`, `:pinned` | Open a collection. Select a row with j/k, open with Enter or load another page with n. |
| `:search words`, `:here words` | Search this account or the open channel. |
| `:find words`, `:next`, `:prev` | Find messages in a thread and navigate matches. |
| `:dm words` | Find people, filter with /, select participants with Space and open a DM or group with Enter. |
| q or `:quote`, s or `:save` | Quote the selected message in this conversation or toggle saved state. |
| F or `:follow`, `:unread` | Toggle following the open thread or mark from the current message unread. |
| `:react name`, `:pin` | Toggle an emoji reaction or pin. The server decides whether the action is allowed. |
| `:edit`, `:delete` | Edit your message separately from drafts, or request deletion after confirmation with y. |
| `:attach /path/to/file` | Import a regular file on the client host into this draft. Esc during import cancels. Sending remains explicit. |
| `:get 1`, `:cancel` | Download a numbered attachment to the host Downloads directory or abort the transfer. |
| `:retry`, `:open`, `:preview` | Select the original message again to retry the last download, open a downloaded image, PDF or plain text file with xdg-open, or preview an image with chafa. |

Up/Down select a suggested @user, ~channel or :emoji and Tab accepts it.
Outside completion, Up/Down move between logical lines. Pasted text
that exceeds the post limit is imported as a text attachment. Typing and
author lookup use the current account. No avatars or media previews are
required for author names.

The wheel moves three terminal rows per notch. While the wheel turns, the
timeline accumulates pending travel from the last animation frame without
restarting the frame timer. Page keys and keyboard movement use the same
short deceleration curve. Set
`MATTERLEAST_NO_MOUSE=1` to leave the mouse to the terminal. Use
`--no-color` or `NO_COLOR=1` for monochrome, `--language ru` or
`--language en` to override the system language, and `--diagnostics`
to report basic terminal capabilities without opening a profile. Sending is explicit.

## Preferences

These commands persist in the terminal profile. External programs run on
the machine hosting the client, including over SSH. Image previews are
on demand, monochrome, limited to 16 MiB, and time out after five seconds.

* `:sidebar 32` sets a preferred width of 22–60 cells. `:sidebar auto`
  restores proportional sizing. Below 100×18 the list and conversation
  use the same area.
* `:theme auto`, `ansi`, `mono` or `ocean` selects automatic, basic,
  monochrome or extended colors. NO_COLOR takes precedence.
* `:bind J j` maps J to the normal-mode j action. `:bind J reset` removes
  this override. Bindings do not affect typing, pastes or prompt input.
* `:title on` shows the filtered Activity count in the terminal title.
  `:notify bell`, `desktop` or `both` signals increases in this count
  while the conversation or channel list is displayed. Desktop alerts
  require notify-send and a session bus. Neither includes message contents.
  Alerts are throttled for 2.5 seconds. Both options default to off.

## Reading

Opening a conversation, moving through messages or pressing m allows one
observation of the visible timeline. Use m to read in place. The terminal
waits up to two seconds for measured rows and a completed foreground write.
Only messages with a visible lower edge contribute evidence. A newer frame,
focus change, overlay, resize or suspension can cancel the observation.
The shared read tracker decides between partial progress and a full read.

An incoming post, restored focus, typing or a passive redraw gives no new
permission. This is intentional for SSH and detached tmux sessions. A terminal
write cannot prove that someone is watching an attached display.

## Writing and delivery

* In a channel or thread press i to edit its draft. Enter inserts a newline.
  Left/Right and Backspace operate on graphemes. Home/End jump to the buffer edges.
  Esc leaves the editor and flushes the ordinary draft, which may sync to Mattermost.
  F7 keeps your text on conflict, F8 loads the other version.
* F4 or Ctrl+S queues the message. Queued means accepted by the local outbox.
  Select a failed message and press r to retry or x twice to cancel locally.
  Cancellation cannot recall a request already sent.
* D opens recovered messages for this destination. Tab cycles recovered and ordinary
  drafts. Check the server before resending. An earlier attempt may have arrived.
* When the backend confirms expired credentials for the open chat, the
  server list selects that account. Press e to sign in again. A single 401
  on a restricted action does not invalidate an otherwise valid session.
* Without a keyring, local drafts can be lost on exit. F10 warns before quitting.
  Draft encryption does not cover the outbox. Pending JSON contains plaintext
  messages and attachment paths on the host running the client. Linux writes
  use an owner-only directory and file. Use a trusted host for SSH sessions.

## Keyboard

* The first launch opens Add account. Use Tab or Enter to advance, Up to go back,
  Backspace to erase a grapheme, Left/Right to switch password and personal token
  modes (clears the secret), F4 or Ctrl+S to sign in. Enter on the secret submits.
  Server names default to HTTPS. HTTP requires a separate y confirmation.
  A failed attempt keeps the configured server and login in Servers. Retry
  in the same form or press e to reopen it. A duplicate leaves this new
  record selected. Closing the form or changing the address or login
  clears the secret.
* F1 shows shortcuts. F2 or Escape returns to Servers. Up/Down selects a row.
  Enter activates the selection and opens Channels. The active view is marked with ●.
* In Servers, press r to rename the selected account, view or profile. Type the
  new title, then Enter to save or Esc to cancel. This changes only the display
  name. Press d to suspend the selected connection without removing its token.
* Use a to add, e to authenticate a disconnected account, c to retry a saved
  session, d to disconnect, l then y to log out. To remove a disconnected
  account from this client, press x, check the address and login, then y.
  Closing the client preserves sessions.
* Ctrl+Z suspends. Return with fg. F10 or Ctrl+C quits. Login secrets are
  discarded when a form is cancelled. Never provide credentials in command-line arguments.
* If the keyring cannot save a session, select that account on Servers (F2),
  press s and review the server and login. Only y saves the token locally.
  Enter or Esc leaves it in memory. Over SSH the file lives on the remote host.
  Anyone with the profile files and machine ID can recover the token.

## Channels and timelines

* F1 or ? shows channel and history shortcuts. Esc closes the help screen.
* F3 opens the active view's channels and direct conversations. Use the arrow
  keys to select or collapse branches. Enter expands a group or opens a channel.
  Use / or Ctrl+G to filter, Backspace to edit and Esc to clear.
  Ctrl+K opens a separate switcher across the active view, including collapsed
  groups. Recent channels come first, followed by mentions and unread channels.
  Type part of a channel or server name, then use Up/Down and Enter.
* Down/Up and j/k select adjacent messages even across a multi-screen post.
  Use the wheel or PgUp/PgDn to read inside a long post. Ctrl+N/P also move down/up. In the channel list h/l collapse/expand or
  open a channel. gg goes to the top of loaded history, G to the end.
  Ctrl+U/D page up/down. Letter commands are inactive during text entry.
* f or Alt+F labels visible channels or thread roots with the desktop hint
  alphabet. Type the label (Russian layout also supported) or Esc to cancel.
  n, Alt+N and Alt+A jump to another unread channel in the active view,
  preferring mentions and direct conversations. Collapsed groups stay closed.
* Up and Down select posts and scroll inside tall posts. PgUp and PgDn move
  by a screen, End jumps to the latest message, u jumps to unread or the end.
  Enter or t opens a thread on a resident root. Escape or Backspace returns to the parent channel while reading a thread.
  Tab switches between list and timeline, F7/F8 navigate the view history.
* F2 returns to Servers. Channel navigation uses the shared account projection
  and post sources. Geometry uses terminal cells and revision-checked batched
  measurements. Opening a thread keeps the parent pane and its position.
  File names are text only. No media viewer or automatic previews.

## Local profiles

`matterleast-tui` selects `default`. Use `matterleast-tui --profile lab-a`
for a second profile. Names must match `[a-z0-9][a-z0-9_-]{0,31}` in full.
Invalid or repeated names exit with status 2 before opening the tty.

Call `StorageProfile::installTerminal` once on the application thread before
constructing settings, resolving paths or requesting secrets. First access to
`current()` freezes the selection. Existing clients retain their original
identities. Never import or probe the desktop profile on TUI startup.

* Qt organization `matterleast-tui` and application `MatterLeastTui-<name>`
  separate MLOptions, app data and caches. Organization fallbacks are disabled.
* Temporary files live under app-local data in `tmp`. Default downloads use
  `MatterLeastTui/<name>` below the downloads directory.
* QtKeychain uses service `io.github.Ri0n.MatterLeast.Tui.<name>` and prefixes
  both session and local content keys with `tui/<name>/`, including legacy lookups.
  The optional local session file is in the selected profile’s configuration
  directory. A verified token moves back to the keyring when writable.
  Logout removes the local copy. This option does not persist draft keys.

Local separation does not isolate server-side changes such as read receipts.
After validating the tty, acquire the profile's AppLocalDataLocation/instance.lock
before any translations, runtime, cache or keyring work. Keep ProfileLock outside
the application lifetime so its children finish under the lock. MLOptions syncs
on each write. Exit 4 means a busy profile, 5 means a storage error. No activation
request is sent to Widgets. Age alone never expires a lock. Qt can recover a dead
local owner. After acquisition, the shared attachment service removes unreferenced
managed files older than seven days, respecting drafts and the outbox.

The storage test holds a simulated desktop owner and two TUI profiles concurrently.
A fourth process runs the production CLI on a PTY. The test checks contention,
normal release, crash recovery, cleanup boundaries and token removal. The desktop
owner uses the desktop identity and lock convention without launching Widgets.

## Build and test

Use a separate build directory and install Termpaint development files (target 0.3.0),
the Qt 6 headless runtime dependencies and LinguistTools.

```sh
cmake -S . -B build-tui -G Ninja -DMATTERLEAST_BUILD_TUI=ON -DBUILD_TESTING=ON
cmake --build build-tui
ctest --test-dir build-tui -L terminal --output-on-failure
```

`terminal-storage` starts fresh processes with a temporary home. To also test
token deletion and content key persistence with an isolated D-Bus session,
install dbus and gnome-keyring and run
`ML_TEST_KEYRING=1 ctest --test-dir build-tui -R '^terminal-storage$' --output-on-failure`.

The Debian 13 amd64 release package is `matterleast-<version>-tui-debian-13-amd64.deb`.
Install with `sudo apt install ./matterleast-*-tui-debian-13-amd64.deb` and launch
`matterleast-tui`. The package can coexist with the desktop client.

The client uses the runtime-only dependency boundary and embedded translations.
Quick, headless-only modes and Calls cannot be combined with this option.
QtKeychain remains supported without a display.

The driver uses one Qt event loop, a separately opened foreground tty, nonblocking
writes and one pending replacement frame. All spans pass through control character
filtering and grapheme clipping measured against the Termpaint surface. At 100x18
or larger the server list stays visible. Below 40x10 resize or quit.
The Linux signal descriptor handles resize, suspend, resume and termination.
Qt logs are suppressed. While the screen is active, stdout and stderr pointing
at the same TTY are isolated from the renderer. Redirected stderr is preserved. The PTY suite exercises
the transport and the application. CI also checks initial layout and redraw with detached tmux.
The split-read fixture exercises repeated 80↔176 column resizes with a thread
editor open, checks for accidental read receipts and bounds resident memory
growth. The transport probe pauses reads before draining pending output.
The disposable Debian CI container tests the installed package through
OpenSSH on loopback. It uses a temporary account, pinned host key and forced
tmux command. The test kills the SSH client during a thread reply, reattaches
at a different width and checks pane identity and exactly one submission to
the synthetic server. This covers SSH transport loss while tmux stays alive.
Mattermost outages and long-distance network conditions need separate tests.

The initial [Ubuntu 24.04 probe](https://github.com/Ri0n/matterleast/actions/runs/50856850110/job/156967949070)
passed with Termpaint 0.3.0-3 and Qt 6. The installed binary linked Termpaint
without QtGui. This verifies the PTY boundary only.
