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

Status: settings navigation implemented; event playback, theme assets and
sound controls tracked in #516. Build and visual validation pending.

The desktop section list uses the live QPalette::AlternateBase background
role for its viewport, separating it from the page without hardcoded colors.

Desktop form sections use native QGroupBox frames for named sections on
multi-field pages (including the three distinct Cache subsystems). A standalone
single setting does not receive a redundant frame. The renderer synchronizes
label columns and integer widths across group layouts, preserving native font
and style metrics and left-aligned compact editors. Layout invalidation and
form updates recompute widths; no fixed pixel width is imposed on numeric
fields. Quick layout and settings semantics are unchanged.
