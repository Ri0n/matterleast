# Profile status actions

Clicking the avatar opens a standard menu for Mattermost availability:
online, away, do not disturb and offline. A separate editor supports
custom status text (up to 100 characters), an emoji selected using the
existing emoji picker, and an expiry duration (30 min, 1/4 hours, today,
this week, or an explicit date/time). Clear custom status and View profile
remain available in the same menu.

The BackendOwnStatus implementation uses Mattermost REST API:
`PUT /users/{user_id}/status`, `PUT /users/{user_id}/status/custom` and
`DELETE /users/{user_id}/status/custom`. It commits new values locally
only after a successful HTTP status; failed updates leave the visible state
unchanged. For every finite custom-status duration, the backend sends **both**
the duration label and an absolute UTC `expires_at` timestamp; Mattermost does
not derive the expiration from the duration label. Fixed durations follow
Mattermost's minute rounding; `today` ends at local midnight, and `this_week`
ends on the last day of the locale's week. An explicitly selected date/time is
sent unchanged. A non-expiring status omits both fields. On success, the local
user cache stores the same expiration that was sent to the server.
Actual server and transport errors produce a nonmodal native desktop
notification, not a QMessageBox. OperationCanceledError is silent: transport
rotation can cancel a mutation after the server has already applied it, so
the client must not present the cancellation as a confirmed failure.
Presence is shown by the avatar badge;
the custom status message appears under the account name.

These actions are independent of team selection, which is rendered only
inside the Channels tab.


## Suggested and recent statuses

The editor shows five Mattermost-compatible presets, matching the official
client: In a meeting (calendar / one hour), Out for lunch (hamburger / 30
minutes), Out sick (sneezing face / today), Working from home (house / today),
and On a vacation (palm tree / this week). Clicking one fills the existing
emoji, text, and expiration controls without submitting the status. Any field
can be changed before pressing OK. The choices remain available below
the input even if the user changes only the emoji or starts typing.

The status message input embeds a **leading emoji QAction** instead of a
second text field. The action draws the selected emoji next to a subtle
vertical divider and opens the ordinary emoji picker. It uses a 30px
line-edit icon metric and a pointing-hand cursor on its clickable button;
a local proxy style changes only the status input, not the application style.
Backspace when the cursor is at the beginning of the message (and no
selection exists) removes the emoji without deleting message characters.
An empty emoji uses a neutral choose-emoji icon; selecting a preset or picker
emoji updates the action. The icon also refreshes when a lazily resolved
custom emoji arrives.

The reusable picker uses the requesting dialog as its native transient
parent (without changing QWidget ownership), then raises and activates its
window after cold initialization. Repeated triggers while opening are ignored
so a slow first show cannot replace the pending callback.

The editor uses layout-managed outer and scroll-content padding,
intermediate-height suggestion rows (38px), and spacing between the Recent
and Suggestions groups. Both groups stay available while selecting an emoji
or editing the status; only exact duplicates of recent statuses are suppressed
among the built-in presets. The compact suggestions scroll area disables the
global edge-jump buttons but keeps its normal scroll bar. The date/time label
and control are hidden together unless an explicit date was chosen.

Recent statuses are **not** a separate local history. The server automatically
adds successful custom status changes to the
`custom_status/recent_custom_statuses` user preference. On opening the
dialog MatterLeast fetches that preference from
`GET /users/{id}/preferences/custom_status`, shows its items ahead of
suggestions, and suppresses any matching preset. Removing a recent item uses
`POST /users/{id}/status/custom/recent/delete`, so the same history is shared
with official Mattermost clients on other devices. The async reply is ignored
if the dialog was already closed; failed removal does not change the list.

## Empty editor semantics

**OK always commits the user's intent.** Emoji-only sends `PUT` with a
non-empty emoji and empty text. Text-only also remains valid. When both
fields are empty, OK closes the dialog and issues `DELETE` to clear the
custom status. Cancel leaves the previous status untouched. The separate
Clear custom status menu action stays available, including for emoji-only
statuses. The menu/header recognize a status as active when either emoji
or text is set. The existing emoji registry renders it in the header.

## Compact sidebar presentation

The navigation header keeps the custom status label visible even though the
account name is hidden; ordinary availability remains on the avatar badge.
When custom status has an emoji and no non-whitespace message, the emoji is
rendered at **three times its standard size**. Unicode glyphs use the scaled
emoji font; custom emoji images use a 48px extent rather than the regular
16px reaction-size presentation. Mixed emoji + message statuses scale only the emoji by 1.5 (normally 24px
for images); the accompanying text and text-only statuses retain the original
font size. Changes in custom status always reset
from the label's original font so switching statuses never compounds scaling.

## Android profile status row

The self-profile exposes the custom status directly in the header: tap the
status or the empty Set a status placeholder to open the existing editor in
place, and tap the trailing X to clear an existing emoji-only or text status.
No separate set/clear buttons remain below the profile fields. Other users'
status rows are read-only and omitted when empty. Offline self profiles keep
the status visible but disable mutations; submission uses the existing
server-confirmed UserProfileModel path. Back/Cancel preserves the saved value.

Ordinary availability uses the header pill as its only self-profile control.
Tapping it opens a BackLayer-aware menu with Online, Away, Do not disturb,
and Offline; a check icon indicates the server-confirmed current value.
Other profiles and disconnected self profiles do not open the menu. The
username and copy action use independent layout slots: the label may elide
but the 44px copy target never overlaps it, even at narrow phone widths.

## Desktop contact status tooltip

Hovering a contact row in Channels displays its custom status text, emoji
and optional local expiration using the native Qt tooltip. Embed the existing
account-scoped sidebar emoji image, or show its shortcode when unavailable. The row's
account and user roles resolve the current cached profile at hover time;
text-only and unresolved emoji statuses remain readable, and an expired or
cleared status never produces a stale tooltip on a subsequent hover. No extra
network request, row decoration or model rebuild is needed. Server-provided
text is escaped before rich-text tooltip rendering.
