# Desktop notification policy

MatterLeast checks desktop notification eligibility in
`AccountNotifications::notify()`, not in the sidebar presentation. The
`NotificationManager` only delivers notifications already approved by that
policy. There is one manager per application tray, not one per account
window. Each actionable target retains the exact originating connection
through a guarded QObject pointer. A disconnected session's old notification
cannot navigate a replacement session or a server with the same remote IDs.
Incoming-call dismissal and answer handling use that same session identity.

## Message notification delivery (#657)

Settings → **Notifications** has a per-event Popup and Sound column. Sound
requires Popup. The event settings control delivery, while Sounds still
selects a tone, preset, volume and global/per-sound suppression.

- Direct/group root messages use their independent rule.
- Public/private root messages use the first enabled matching rule in this
  order: channel mention, favorite channel, all unmuted channels.
- Thread replies use the first enabled matching rule in this order: thread
  mention, standalone thread tab, server-backed followed thread. Synthetic
  root-mention markers do not count as followed threads.
- A disabled inclusion rule does not veto an enabled broader rule. A
  popup-only rule **does** override the sound of a broader audible rule.
  Each incoming post produces at most one delivery request.
- Favorites are read through `ConversationsManager::isChannelFavorite()`, not
  materialized sidebar rows. A standalone thread tab is an exact account/channel/root
  semantic navigation tab, including inactive Views of the currently connected
  profile, whether pinned or unpinned. A docked thread alone is not such a tab.
  Opening a thread tab does not modify server Following or pin any posts.

Each new `notifications/delivery/*` integer is read on notification arrival:
0 off, 1 popup only, 2 popup and sound. Missing/invalid values preserve the old
notification inclusion preferences (or legacy `notifications/channelRootMode`
defaults). By default, DM/GM, mentions, favorite channels and standalone thread
tabs get popup and sound; followed threads get popup only; other channels
are off. A legacy disabled followed-thread option remains disabled, and the
new standalone-thread-tab rule is independent of Following. Explicitly saved desktop
delivery settings are preserved. Existing sound-theme choices, DND, own-post, muted-channel,
freshness, and exact-focus suppression remain authoritative.
Settings apply on OK; opening and cancelling the dialog does not migrate or
overwrite values.

Desktop builds with Qt Multimedia play themed and custom message sounds
through the shared local audio service. Incoming calls take precedence.
The freedesktop adapter suppresses native sound for local playback and silent
notifications; the explicit System sounds theme delegates sound to the OS.
The Qt tray fallback on Windows/macOS does not expose per-popup sound
suppression, so native sounds may still occur depending on system settings.
Android retains its existing notification controls and legacy admission.


## Reconnect replay and notification freshness

Mattermost's reliable WebSocket resume may replay `posted` events after
network recovery, including posts that are days or months old. Such events
still reach the backend for timeline/read-state reconciliation, but they are
**not** new desktop messages. Before displaying a popup, `AccountNotifications`
checks the original post's server `create_at` (milliseconds since epoch):

- Posts more than **five minutes** old are never shown as desktop popups.
- Missing timestamps and posts dated more than **one minute in the future**
  are also excluded.
- Already materialized post IDs are deduplicated at the WebSocket event
  handler; a repeated `posted` event does not become a new `onNewPost` signal.
  No separate cache of IDs is created for desktop notifications.
- A post at or behind the confirmed server read cursor is silent, **even if
  it arrived recently**. Channel root messages use the membership
  `last_viewed_at`; CRT replies use their independent followed-thread
  `last_viewed_at`. When CRT root-only unread is disabled, the channel
  watermark also covers replies. Unknown cursors (0) never hide a live post.
- The notification cursor does not include optimistically marked local views;
  it advances only from membership responses or server view acknowledgements,
  and explicitly moves backwards after a server-backed Mark as unread.
- Unexpectedly old WebSocket `posted` events are logged with their post ID,
  channel ID and original timestamp, without logging message bodies, so the
  actual source of historical events can be investigated.

This gate does not discard history, alter server read state, or suppress
unread/Attention synchronization. The timestamp displayed by a desktop
notification service describes when the popup was created, not necessarily
when the underlying Mattermost post was written.

## Unchanged suppressions

- The global muted-channel and own-post suppressions still apply to replies.
  Unread counters, Attention and read tracking remain separate from notification
  eligibility.
- A notification is suppressed only if its **exact channel or thread**
  is actually visible in a focused top-level window. Merely having the parent
  channel selected, a hidden thread tab, or an unfocused MatterLeast window
  does not suppress a notification. Docked and detached visible threads
  follow the same rule.

## Tests

`RootNotificationPolicyTest` covers legacy defaults, delivery precedence,
migration fallbacks and popup-only sound selection; `AccountWorkspaceEditTest`
covers standalone tab identity, pin/unpin, close and active profile scope.
`ApplicationFontTest` covers the aligned checkbox columns, staged Save/Discard
and disabled unsupported sound controls.

## Linux desktop identity

The Qt desktop-file name, freedesktop notification icon, and
`desktop-entry` hint all use `io.github.Ri0n.MatterLeast`, matching the
installed `.desktop` file. The previous `mattermost-qt` notification identity
was stale after renaming. Running an uninstalled build from a source checkout
can still log a desktop-portal registration warning because there is no
corresponding installed desktop entry; that warning alone does not establish
that notifications were filtered by the application's policy.

Routine membership join/leave churn is not a desktop notification.
`AccountNotifications::notify` checks `shouldShowMainTimelinePost`, excluding
routine membership posts unless they explicitly concern the current user.
This does not change mention policy or muted-channel suppression.

## Taskbar attention and window focus

Incoming notifications must never raise or activate MatterLeast windows.
Desktop notifications remain eligible while the user works in another visible
window, including a detached MatterLeast thread. Incoming posts can also
highlight the taskbar when MatterLeast is inactive and its main window is
visible or minimized.

Qt's Wayland backend implements `QApplication::alert()` by sending an
`xdg_activation_v1.activate` request. KWin can honor that request and raise
the window, depending on focus-stealing prevention and activation state.
If the first reply after opening a link activates MatterLeast, the next
reply arrives while MatterLeast is already active and skips the taskbar
request.
[Qt Wayland implementation](https://github.com/qt/qtbase/blob/v6.10.2/src/plugins/platforms/wayland/plugins/shellintegration/xdg-shell/qwaylandxdgshell.cpp#L573-L592)
[KWin activation decision](https://github.com/KDE/kwin/blob/v6.6.6/src/xdgactivationv1.cpp#L90-L107)

On Wayland, `NotificationManager` sends a D-Bus
`com.canonical.Unity.LauncherEntry.Update` signal with the `urgent` flag
for MatterLeast's desktop entry. Plasma's task manager uses this flag to
highlight the taskbar item without involving the compositor. The manager
clears the flag when the application becomes active or the application
notification manager is destroyed. Panels that lack LauncherEntry support, builds without Qt DBus, and
desktops without a matching installed entry still get the usual notifications
and tray badges. [Plasma taskbar attention state](https://github.com/KDE/plasma-desktop/blob/v6.6.6/applets/taskmanager/qml/Task.qml#L596-L602)

On the Qt `xcb`, `windows`, and `cocoa` backends, the manager uses
`QApplication::alert()` for the main window only. Those backends implement
attention with a dedicated window hint, taskbar flash, or Dock bounce.
Backend selection uses Qt's actual platform plugin, so XWayland clients
running with `xcb` still use the X11 attention hint.

Notification-driven window activation requires a click. The notification's
default action or fallback tray click emits `NotificationManager::activated`
for a post target, which opens MatterLeast and navigates to the post or thread
in its owning account. Passive taskbar urgency is sent to the actual top-level
application window even if the originating account presenter is hidden.
`NotificationMessageOwnerTest` exercises the actual shared manager's tray
fallback click routing, expired session guards and cross-account call ID collisions.

## System tray unread badges (issue #278)

The tray icon is a presentation of existing read/attention state, not a new
notification trigger and not a second unread counter.

A **single bottom-right badge** is shown, by priority:

1. **Red numeric badge** — `AccountTrayBadgeMonitor` counts entries requiring
   attention across all monitored accounts, including those outside the
   current Activity view. The displayed count is capped at `99+`.
2. **Blue dot** — there is no personal attention, but at least one tracked,
   non-muted public/private channel has unread messages, according to
   `ConversationsManager::isChannelUnread()`. DMs/GMs, untracked and muted
   channels do not independently trigger the blue dot.
3. **No badge** — neither condition applies.

Red and blue badges are **mutually exclusive**. Both sit at the bottom-right
of the application icon and have a narrow *transparent cutout* around their
rounded shape. The cutout uses `QPainter::CompositionMode_Clear` to remove
alpha from the underlying icon; no tray/panel background color is guessed.
The badge painter supports multiple icon resolutions and device pixel ratios.

`AccountTrayBadgeMonitor` aggregates live accounts independently of the
selected view. Removing an account also refreshes the aggregate. Clearing
the red badge reveals the blue dot if an ordinary channel remains unread.

The Dock and taskbar use the same numeric attention count. Zero clears the
number even when the tray still shows a blue dot. The system controls number
formatting. On macOS and Windows this uses Qt 6.5+ application badges.
Windows replays a pending count when Explorer creates the taskbar button.
Linux builds with Qt DBus send LauncherEntry count updates independently
of urgency, so focusing a window clears urgency without marking messages read.
Panels without badge support still have the tray indicator.

`ThemeIconWidgetsTest` tests badge priority, eligibility, alpha-cutout,
red/blue exclusivity and high-DPI rendering. This is independent of the
desktop notification preference modes described above.

Build integration: the main application discovers the new
`TrayBadgePainter.cpp` via CMake's recursive source glob. Test targets
compiling `IconUtils.cpp` directly (currently `theme-icon-widgets-test` and
`sidebar-item-delegate-test`) must also link `TrayBadgePainter.cpp`.
Otherwise Qt 5's test executable link fails even though the app builds.

## Incoming call ringtone

- Desktop call sound is selected from the actual Widgets target's Qt Multimedia build option, not the source-tree generated build-config header (which can be overwritten by another build directory). QSoundEffect waits for Ready before playback and logs resource availability, status, and playback transitions. A multimedia error emits a diagnostic and a single fallback beep instead of repeating the beep every 2.6 seconds. Non-multimedia builds retain their existing system beep fallback. Device output and DND behavior need manual acceptance (#497).

## Sound events

An admitted notification carries one SoundEvent with its original account target. Classification never grants notification eligibility. The native freedesktop sound capability selects a file or system theme name, or suppresses sound, in the same Notify call; the application does not also play a local message tone. Unsupported native delivery retains the existing platform sound policy. See [sound themes](settings-navigation-and-sounds.md) for settings, call audio and current platform scope.

## Desktop conversation overrides

On desktop, use Notifications in a category or conversation menu to set a
local message delivery exception. Use defaults removes the explicit mode.
Always notify with sound and Always notify without sound admit new root
messages even when the general rules exclude them. Default notifications
without sound keeps normal eligibility, including the legacy silent setting.
No message notifications blocks message delivery. For replies, exceptions
only modify already eligible threads. They never subscribe to unrelated
threads. An explicit choice remains an exception even when today's global
default happens to produce the same result.

ConversationsManager stores modes and pause deadlines by account, scope
and remote ID. It rebuilds inherited rules on membership changes. A chat
mode takes precedence over a category mode. Across categories the order is
off, silent defaults, always popup, always audible. Pauses combine using the
longest active deadline. Permanent mute remains server-owned where supported,
including category mute. The Direct Messages category uses a local indefinite
pause. No local override bypasses mute, pause, freshness, read, own-post,
focus, DND or global sound controls. Only the existing silent preference
and pauses affect call alerts.

Settings → Notifications → Exceptions lists active local rules across
configured accounts. Choose a row to edit delivery and pause. Leaving a
row with inherited delivery and no pause drops it from the list. Delete
exception clears both fields. OK commits edits and Cancel discards them.
Server-side mutes are managed separately in the original context menu.

Opening Exceptions resolves missing conversation names within the owning
account. A direct chat may need its peer profile even when the channel is
already loaded. A channel metadata lookup does not add sidebar membership.
Each active conversation rule can retain its last known label for offline
display. Live names take priority. Deleting the rule removes the saved label.
Names are presentation data only. Delivery and editing always use the original
account, scope and remote ID.

For older rules without a label, the editor can read matching channel names
from the account's sidebar snapshot after checking the saved server and user
identity. This read neither starts a session nor populates Storage. If no
name is available offline, the row shows the disconnected state and ID.
An open editor retries when the account connects. Catalog and profile updates
also backfill names for later offline use.
