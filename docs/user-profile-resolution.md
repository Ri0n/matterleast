# Lazy profile resolution for post authors

Post bodies can be rendered before their authors exist in `Storage`. `PostWidget` displays a fallback user ID and uses `UserProfileService::ensureUser()` to load the profile via batched `/users/ids` requests.

Profiles are not guaranteed to resolve in the first request: network errors, temporary backend failures and late cache population can leave a widget visible while a user is still unknown. The widget listens to `UserProfileService::profileResolved(userId)` for its author ID and updates the author label and avatar on later arrival, including profile renames. `resolveReferences()` updates `BackendPost::author` as well; changing that pointer alone is not enough to redraw an existing widget.

The widget tracks the profile it actually observes independently of the post's
author pointer. A WebSocket sender label can already equal the resolved name
before avatar and presence signals are connected. Account startup and realtime
recovery recheck unresolved authors. A click on an unresolved avatar joins or
starts a lookup and opens one profile dialog if the same row is still visible
in the original session when the request completes.

When the first successful HTTP response omits requested IDs, the batch loader
retries those missing IDs once after 500 ms. Returned profiles are available
immediately. A subsequent click can retry after the bounded lookup has ended.

A transient unsuccessful `/users/ids` request must not immediately complete all waiters with null; the service retries the *same batch* with bounded backoff before completing callbacks. All IDs in a request stay in the in-flight set until a successful response or final failure. Avatar GET requests also retry with a bounded backoff and retain their in-flight key across retries to prevent a flood when many visible messages share an author.

The backend service's generation invalidates delayed startup, batch flushes and retries at `Backend::sessionEnding` as well as on explicit profile reset. Deferred startup also checks whether the login user still exists. Do not let stale profile or avatar work mutate another account's storage or restart requests after logout.

Direct-message headers and sidebar rows bind presence and avatar updates when
`profileResolved` delivers their peer. The peer ID is the normalized DM name
in Storage. Generic channel metadata events preserve that ID and the
profile-derived label. A newer presence fetch or realtime update invalidates
an older status response for the same user.

`UserProfileRecoveryTest.cpp` covers late profile binding, retries after a
temporary HTTP failure, and ordering when presence changes during a fetch.

- A late or renamed DM peer updates the canonical normalized channel display name in `Storage::addUser()` and emits the existing channel update signal. A header waiting for `profileResolved` also refreshes its label even when the peer object was already bound. The existing late-peer recovery test covers both name resolution and rename (#508).

## Shared presence requests and failure cooldowns

Each session collects status demand for 50 ms and sends at most 200 unique
IDs per request. Overlapping callers share queued and in-flight IDs. A caller
finishes once all of its IDs have completed, including missing results. Status
revisions are reserved when queued so a subsequent WebSocket event wins even
during the batching delay. Retiring the session cancels pending completions.

After the final failed lookup, passive demand for the same profile ID, missing
status or avatar revision waits 15 seconds before it can trigger another request.
The bounded failure caches expire on demand. Clicking an unresolved author can
retry the profile immediately. A new avatar revision has an independent key.

Thread summaries request missing participants without a completion callback.
They observe `profileResolved` for the missing IDs so a later lookup by another
view can fill the row. A lookup can finish synchronously with no user during
cooldown. Refreshing the same unresolved row on completion would recurse.

The thread footer reuses participant labels by user ID. A picture update only
repaints that label, and a late profile is inserted using the existing participant
order. When there are no known local reply IDs the footer uses the server
sample directly. Otherwise the channel list supplies reply order because the
reply ID set is unordered and may include evicted bodies.

## Profile attributes

Opened profiles may request the optional `GET /custom_profile_attributes/fields` and `GET /users/{id}/custom_profile_attributes` endpoints. The shared profile service joins the server's field IDs, honors hidden/always visibility and sort order, and uses the display label where provided. Values are plain text; known select option IDs are resolved from inline metadata. The shared view model holds only the currently observed user's result, drops it on close/session rotation, and fences late replies by the session and observer context. Missing or unsupported endpoints do not prevent rendering the ordinary profile. The local time is computed from the user's reported timezone, never from the viewer's timezone. Unknown timezones are omitted. No requests are issued by timeline delegates solely to populate these fields.

## Sidebar profile recovery

A cold sidebar can seed a provisional DM user by ID with a display name, picture version, presence and custom status. The normal visible-category batch and explicit profile requests still fetch full records. Exact username queries ignore provisional users because an alias can change owners between sessions.

After a WebSocket gap, changes to availability can occur independently of profile timestamps. The service batches presence for known status-bearing users, DM peers and the login user through the existing revision-checked status loader. The separate profile delta refresh is fenced by the session generation and recomputes already observed group names from current members. The account restart test includes a peer going offline while the profile delta is empty.

Desktop Channels also reconciles visible DM presence once a minute while the
tree is visible and its window is not minimized. It batches peers per account
through the same status loader and skips unconfirmed cached memberships.
WebSocket changes still update rows immediately. This check does not download
avatars or profiles and does not change custom status text or emoji.

## Desktop directory names

After login or provider activation, an account with no saved domain setting
probes the single enabled provider asynchronously. Only a verified domain
identity matching the Mattermost username (case insensitive) enables automatic
lookup. An empty saved domain means disconnected. A failed automatic probe
leaves the setting absent for retry on the next login. Directory search and
email matching remain separate preferences.

Storage binds the session directory weakly. Stored users, ID lookups and
partial autocomplete rows read the same account cache. Use getDisplayName(false)
for bulk filtering, and getDisplayName() for visible users. Provisional sidebar
profiles only read cached names. Validated surname-first personal names default
to given name then surname. Explicit format choices and arbitrary display names
are preserved. Local labels must never overwrite server fields. Use
serverDisplayName() or serverAuthorName() for wire text, logs and external
exports. Group titles are projected separately from the stored channel label.

### Kerberos tickets after login

The Linux OpenLDAP plugin monitors the default Kerberos cache once per plugin,
independently of account count. FILE changes and optional krb5-auth-dialog
session bus signals are hints. A local worker check every minute also covers
KCM, KEYRING and missed events. Only a new valid TGT identity or lifetime
triggers the optional credentialsAvailable(domain, login) signal. No ticket
material crosses the plugin boundary. An expired ticket leaves cached names
intact. A matching account can retry automatic activation, while an already
configured domain resumes stale lookups without bypassing name lifetimes.
Explicitly disconnected accounts ignore the event.
