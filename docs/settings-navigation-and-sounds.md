# Settings navigation and sound themes

Desktop settings use a left-hand QListWidget and a right-hand QStackedWidget.
Each settings page is scrollable independently; the shared Form keeps a single
editing session. The Plugins page uses the same insertion method. Section
separators are palette-derived dotted lines drawn by the item delegate.
Navigation width follows the current interface font and section labels.
Android now uses a full-safe-area settings section list and nested scrollable pages. A single Form transaction survives section Back; leaving Settings or Cancel rolls back, Save applies across sections. Native Android permission/folder actions retain their immediate OS-owned semantics.

## Sound themes (#516)

- Reuse AccountNotifications' eligibility, freshness, mute and visibility
  checks for incoming messages (DM/GM, Favorites, mentions and Following).
- Reuse PendingPostService::postConfirmed for locally submitted messages;
  never use raw own-post events as a send-success notification.
- Reuse the current ringtone lifecycle for incoming calls; optionally add
  missed-call notification and a separate mention override.
- Provide a theme selector, per-event default/off/custom sound, volume and
  preview. A real call takes precedence over preview.
- Preserve native notification and optional multimedia builds. Avoid duplicate
  native sound, respect DND as supported by the platform and account.
- Desktop first; Android's notification-channel/background delivery rules
  require separate integration, not a second notification policy.

Desktop sound themes: the existing AccountNotifications admission attaches a
single semantic sound event (KTalk > personal mention > mention > Favorites >
message). The server-confirmed mention flag is required; exact username
recognition uses the shared Markdown linkifier and does not change eligibility.
A non-username server-confirmed mention remains a generic mention. Personal
mentions inherit the generic sound by default. A DND account marks its message
notifications silent and does not contribute to the repeated desktop ringtone.
The [per-category notification delivery settings](desktop-notifications.md#message-notification-delivery-657)
can additionally silence an admitted message without changing its selected
sound event or dropping the popup.

Settings use the existing transaction, with Quiet chimes, Minimal tones,
System sounds and Silent; event-specific default/off/custom WAV and a personal
mention inheritance option. Local preview uses staged values, stops on page
change/close, and never interrupts an audible incoming call. Original short
tones are generated on demand as PCM WAV; volume is applied to local and
native file sounds. Custom files are limited to valid PCM16 mono/stereo WAV,
30 seconds and 8 MiB. A process-owned temporary directory retains native-readable
paths, and an indexed cache avoids repeated decoding or synthesis.

Linux desktop notifications delegate playback to the native notification
daemon using sound-file/sound-name/suppress-sound hints when available. Native
notification policy, including OS DND, remains authoritative; no simultaneous
local message playback. Systems without this native capability retain their
existing system notification sound, including Windows tray fallback. Local
preview/custom repeated call audio require the existing optional Multimedia
build; the non-multimedia default ringtone retains its beep fallback. No
changes to Android sound channels or FCM in this stage. Send audio is
triggered only by the watched account's confirmed outbox submission, not by
own-post echoes. Missed call audio is opt-in and uses the existing missed-call
admission. Decline audio is DM-only: the Calls session must observe local
creation and an exact server-confirmed declined call post; a transport failure
alone is not a decline. The optional QObject signal leaves the provider ABI
unchanged; older plugins do not offer this event. Send and missed default to
off, and the system theme uses the existing ringtone while Quiet/Minimal
synthesize distinct ringtone variants.

Local events share the preview player, do not interrupt explicit previews,
and are suppressed during ringing. Account DND silences local events and
updates the audible ring set on status changes; freedesktop notification
Inhibited, where exposed, also suppresses local event audio and ringtone.
Unsupported platforms retain their existing native notification behavior.
Build, native daemon behavior and physical-device validation pending.

The desktop section list uses the live QPalette::AlternateBase background
role for its viewport, separating it from the page without hardcoded colors.

Desktop form sections use native QGroupBox frames for named sections on
multi-field pages (including the three distinct Cache subsystems). A standalone
single setting does not receive a redundant frame. The renderer synchronizes
label columns and integer widths across group layouts, preserving native font
and style metrics and left-aligned compact editors. Layout invalidation and
form updates recompute widths; no fixed pixel width is imposed on numeric
fields. Quick layout and settings semantics are unchanged.
