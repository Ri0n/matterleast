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

Desktop implementation (first stage of #516):

- Sound settings are transactional and shared through MLOptions. System preserves the
  existing default incoming ringtone; Quiet and Soft supply original synthesized
  PCM tones, and Silent disables theme-default events. Explicit custom files
  override the theme; zero volume disables every sound. Sent and Missed default
  to off.
- One event is selected after notification admission: KTalk, mention, Favorite,
  ordinary message, in that order. The server's current mention list identifies
  recipients but not mention sources; personal mentions currently inherit the
  mention sound. A distinct personal override needs authoritative source data.
- Freedesktop notifications receive sound-file or suppress-sound hints. The
  notification daemon owns playback (including its interruption policy).
  Daemons that ignore sound hints and the native tray fallback retain OS sound
  behavior; no parallel message player is started to compensate.
- The desktop player owns ring, confirmed-send, missed-call, declined-call and
  preview playback. Account DND suppresses sound; local playback also checks
  the notification daemon's Inhibited property when available. Platforms not
  exposing this state cannot guarantee system-wide DND for local playback.
  Preview uses draft settings and stops on settings exit; a real ring wins.
- WAV files are bounded to 10 MiB, PCM 16-bit mono/stereo, 8–192 kHz.
  Prepared volume-scaled files are process-local temporary files, retained
  for asynchronous native playback. Qt Multimedia remains optional.
- A decline sound requires a locally created call, identified by the live
  creator call_start followed by its first matching session join. The exact
  terminal call post must confirm declined. Duplicate WebSocket and REST
  outcomes share the same one-shot guard. Incomplete creation evidence,
  reconnect, local dismissal, and non-DM declines do not produce a tone.
  The optional provider signal does not change the published plugin ABI.

Android still uses its existing native notification channels; integration of
theme overrides and decline audio there is pending. Physical playback, visual
validation and CI results are pending.

The desktop section list uses the live QPalette::AlternateBase background
role for its viewport, separating it from the page without hardcoded colors.

Desktop form sections use native QGroupBox frames for named sections on
multi-field pages (including the three distinct Cache subsystems). A standalone
single setting does not receive a redundant frame. The renderer synchronizes
label columns and integer widths across group layouts, preserving native font
and style metrics and left-aligned compact editors. Layout invalidation and
form updates recompute widths; no fixed pixel width is imposed on numeric
fields. Quick layout and settings semantics are unchanged.
