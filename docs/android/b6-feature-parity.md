# B6 — feature parity and optional capabilities
Status: implementation in progress; B6.1 major parity paths implemented, CI/device acceptance pending. [Roadmap](../android-architecture-plan.md).

## Existing / preserve
Core controllers from A2–A8, desktop plugins and ABI unchanged. [Calls architecture](../calls-architecture.md), [plugins](../plugins.md), [agent AI](../agent-thread-ai.md). Calls not required for first usable APK (maintainer decision). Do not port desktop windows or enable arbitrary native plugins on Android.
## Target and sequence
B6.1 parity matrix for saved/drafts/search/recent mentions, categories, membership, profiles/status, polls, forwarding, settings, emoji and server dialogs. Build independent QML pages with shared controllers and existing command APIs; mark unsupported capabilities explicitly.
B6.2 Calls feasibility: audit existing GStreamer provider, signaling, account-aware user lookup, Android native packaging/toolchain, audio focus/routes, mic/camera/screen permissions. Decide reuse or separate provider with actual evidence; UI independent of desktop CallsWindow, explicit bundled allowlist if feasible. No required Calls dependency in basic APK.
B6.3 optional ACP/MCP, spellcheck and integrations only after feasibility and priority review. Desktop updater/snow/tray remain desktop. B6.4 device parity tests and update matrix with supported/deferred/missing states. Pending.

## Implementation checkpoint — PR #479

| Capability | Status |
| --- | --- |
| Profiles, presence, custom status / server recent statuses | Implemented, device acceptance pending |
| Sidebar category create/rename/delete/mute/read/sort/reorder/move | Implemented, including manual per-channel up/down and return to default; touch drag still open |
| Public team discovery/join | Implemented with shared paginated public directory and failure reporting |
| Group DM conversion | Implemented using canonical live channel reconciliation |
| Structured attachment and blocks rendering | Shared desktop/core projection; plain button actions, not select/dynamic actions |
| Matterpoll create/vote/results/management | Implemented via shared backend and server UI service; authenticated acceptance pending |
| Server interactive dialogs | Static fields and confirmation; dynamic data sources unsupported |
| Transient server notices | Only current exact account/channel/root; no persistent cache |
| DM/GM hide, team leave | Implemented; preserves existing category placement and membership reconciliation, device acceptance pending |
| Message priority (new root composer) | Implemented, shared wire metadata/outbox; authenticated device acceptance pending |
| User groups | Group directory, member details, custom create/edit with shared confirmed membership transaction; device acceptance pending |
| Advanced settings | Outstanding |
| Native Android notifications/push | Separate B5 gate, not implemented here |
| Calls / bundled native provider | Feasibility and separate integration still outstanding |
| ACP/MCP/spellcheck and other optional capabilities | Deferred until explicit feasibility/priority |
| LongList random-thumb generations, device/performance acceptance | Separate B3/B7 gates |

The previous profile-only Android APK succeeded on 3019fca0. Later intermediate CI runs were superseded by new branch commits; do not treat them as passed. Latest full branch verification and real authenticated device acceptance remain open. No local Qt SDK or network checkout was available in the remote editing environment.

## Audit corrections

- Category order now routes through the common semantic move transaction with confirmed completion, generation fencing and rollback; category default sorting and Direct Messages restrictions are shared with Widgets. Per-channel positional move and merged sorting UI implemented in later commits.
- Profile reads are pure and observation is scoped to the popup; shared preset text deduplication and expired-status policy used by both frontends. Server dialog defaults, selection, bool/text conversion are shared; radio remains unset without a valid default. Quick date/time is still text-based.
- Server dialog trigger correlation carries an opaque originating navigation/activation context through Backend/ServerDialogsMap/ServerUiService. Legacy Widgets signal is unchanged. Ephemeral notices have an exact conversation destination and independent expiry. Per-post pending admission prevents duplicate actions in the active conversation; poll HTTP acceptance is separate from metadata refresh, management waits for server dialogs/authoritative post updates.
- Regression coverage added for scoped trigger arrival orders, form defaults, category defaults/restrictions, preset deduplication and scoped profile subscription. Full authenticated mutation and real device tests remain open. Android APK/Quick and Calls passed on 35fc503e, not yet on this updated revision.

- Loopback integration fixtures now exercise an out-of-order rejected category reorder followed by an accepted newer reorder, rollback of a current rejected reorder, and rejected versus accepted post-action trigger admission. These are transport-level tests, not a substitute for authenticated mobile interaction/device acceptance.

- Qt 5 CI exposed a transport-order assumption in the loopback test: do not wait for a later PUT response while retaining the first. Assert that the newer optimistic state survives the obsolete rejection at callback time, then await the newer acceptance. Qt 6 and Android passed on 2e071b4a; Qt 5 rerun required.

- Conversation list scroll feedback: set a common vertical flick policy (6000 px/s maximum, 1500 px/s² deceleration) for Channels/Unread/Attention; only expandable rows schedule branch synchronization, and hidden queue icons/avatars do not request new images. Keep account-bound avatar provider synchronous for Storage thread safety. Smoke checks policy on both views; physical scroll feel, frame timings and cold avatar cost remain unmeasured.

- Added confirmed account-wide DM/GM hide (not removal from membership/history), using the existing shared preference and visibility projection. New activity supersedes an in-flight hide; corrected normalized DM peer identity on resurface. Unread/Favorites/custom placement keep existing visibility policy. Team leave uses the existing Backend member DELETE with explicit HTTP result; canonical membership remains owned by WebSocket/catalog reconciliation. Quick sidebar confirmation supports merged DMs without choosing a team. Added loopback rejection/acceptance/resurface and team DELETE tests; latest CI and device acceptance pending.

- Quick per-channel position controls use the existing shared semantic move transaction and its new completion callback. Move up/down appears only for manual categories and real adjacent displayed rows; merged DM/GM ordering remains view-owned. Hidden membership is preserved, and removing a channel from Favorites/custom category uses the existing return-to-default operation. Added loopback tests for positional PUT acceptance/rollback. Actual drag-and-drop gesture is still pending.

- Team navigation: Channels header shows the selected team and position; title swipe left/right cycles account-qualified teams, long press opens the existing team menu (including confirmed leave). Add team stays in the hamburger, defaulting to the active account. The Quick proxy filters presentation only: all source teams and account data stay retained; shared DM/GM remains global in a merged View. Unread/Attention stay workspace-wide, chat-title history gestures remain unchanged, and the Forward button remains available. The initial team and same-ID cross-account switch are covered by Quick smoke. Device gesture acceptance pending.

- Public team discovery now fetches all pages in the shared Backend, deduplicates by team ID, reports incomplete results as failures, and detects a server repeating a full page. Quick keeps its existing account-scoped filter and join confirmation. Loopback coverage includes a second page, duplicate boundary entry, second-page rejection and a repeated-page response. CI/device acceptance pending.

- Single-account Channels uses TreeView.rootIndex (available since Qt 6.6; mobile requires Qt 6.8+) to display team categories directly under the toolbar, avoiding a duplicate team title. Merged Views retain the account/team hierarchy alongside the global DM/GM branch. Scroll reset keys on account/team identity, not display label. Smoke checks the selected root and the QML binding.

- Channels filter moved into the toolbar: search icon beside the hamburger, empty focused text field with explicit IME show, close icon replacing Back, and system Back closes/reset search before parent navigation. While searching the toolbar hides the other actions and history/team gestures; leaving Channels resets the filter. Android IME-only dismissal is handled while the filter owns focus. Quick smoke covers open/focus, Back with keyboard visible, close button, reopening and leaving Channels. Also fixed directory fixture parsing of &page (not per_page) and deferred TreeView root synchronization after proxy row removals. Previous APK build succeeded, Quick smoke and desktop pagination test failed at 791eaf7a; rerun pending.

- Combined-view Direct Messages long press now opens the existing sort popup with alphabetical/recent choices. Writes the active View's persisted WorkspaceLayout via AccountManager, not team/server category preferences; stale View IDs and manual sorting rejected. Quick smoke checks account-qualified merged tree, scope and selected sorting. No local SDK; CI pending.

- Message priority: reuse desktop wire metadata via shared QtCore PostPriority helper and PendingPostService. Quick chat hamburger opens a modal Standard/Important/Urgent selector with acknowledgement and urgent persistent notifications; nonstandard priority highlights the send control. Root-only, explicit composer generation scope, reset on accepted enqueue or context change, not persisted in ordinary drafts (same transient policy as desktop). Tests cover canonical metadata, outbox snapshot and offline admission. Incoming acknowledgement/display remains outside this composer scope. CI/device acceptance pending.

- User-group prerequisites: MentionGroupService now reports failed group directory/member requests separately, deduplicates paginated member IDs, rejects repeated or malformed pages and no longer retains a self-referencing shared callback. Desktop group editor disables Save/member edits until a complete member load succeeds. Loopback test covers success, duplicate boundary, rejected second page and repeated page. Mobile group management is connected in the following checkpoint.

- User groups: hamburger opens account-scoped group directory, bounded search (100, same as desktop), paginated member list, read-only directory/archived groups, and staged custom creation/name/mention/member edits. Shared UserGroupEditorPolicy and MentionGroupService update transaction preserve confirmed additions/removals across partial failures in both frontends. Quick keeps only semantic IDs/temporary selections; account session or navigation invalidates the popup model. No local SDK; authenticated group edit acceptance pending.

- Added loopback partial-mutation regression: update metadata + add succeeds, remove fails; the confirmed set includes the added member, and retry performs only metadata update + outstanding removal. Guard the transaction against retired sessions and group editor against reloading staged member changes. Close group UI when leaving Channels, clear account-scoped state on View changes, and render member labels as plain text.

- Architecture debt checkpoint: move group directory and editor state out of MobileUserGroups into application/UserGroupsModel (QtCore only). Desktop UserGroupsDialog and UserGroupEditorDialog now render the same model: shared search generations, member loading, staged selection, mutation completion and validation. Remove old mobile class and desktop duplicate network/state code. Desktop editor is window-modal to keep a single staged editor per directory; separate directory windows remain possible. Policy header moved to application. CI pending.

- Profile debt checkpoint: UserProfileModel is a shared view-owned account-qualified observer and interaction model. Both Widgets and Quick consume the same stored user and session observation, direct conversation admission/resolution and custom-status submission policy. MobileController now only admits an account-qualified profile and routes confirmed destination; popup binds directly to the shared model. Desktop accountless profile still renders the supplied snapshot, no network. CI and device acceptance pending.

- Interactive-dialog debt checkpoint: shared application/InteractiveDialogModel owns field support/normalization, duplicate-name validation, session-scoped token, pending submission, server confirmation, errors and cancellation. Widgets and Quick submit raw field values to this model; mobile controller only admits a scoped server request and invalidates on navigation/suspend. Desktop now retains values on rejection and closes only on confirmed success; cancel while submitting disabled in both. Dynamic data sources still unsupported. Loopback and validation regressions added; CI pending.

- Poll parity debt: one pure PollDraftPolicy normalizes and validates composer input for Widgets, Quick and PostCreateService. Preserve desktop Matterpoll unlimited-votes semantics (0), remove unexplained Quick-only 30-option cap; server remains authoritative. Desktop PostPoll uses the existing shared vote/management admission predicates for both visibility and dispatch; remove duplicate permission button lists. Regression tests cover normalization, duplicate options, vote range and unlimited mode. CI pending.

- Composer debt checkpoint: shared application/ComposerDraftSession owns the view's active ordinary/recovered draft identity, transient quote, stale-scope admission, storage updates, flush and discard. Both Widgets and Quick use it; DraftService remains the sole authoritative cache. Recreating a cleared recovered draft now uses the same durable identity in both frontends. Invalid recovered keys no longer clear desktop editor contents. UI debounce, inline attachment ID rebinding, voice/permissions and rendering remain presentation-specific. Ordinary and thread draft scope/transient quote regression added; durable recovered recreation requires a keychain-backed test. CI pending.

- Composer quote debt: shared application/ComposerQuoteModel owns account/channel-qualified body resolution, residency lease, cancellation generation, cached offline resolution and reconnect retry. Both Widgets and Quick consume it; desktop QuotedReplyController retains only preview/edit-mode UI. No duplicate repository load callbacks. Avoid repeating a failed resolution on every keystroke; retry on new target or session/state change. Test covers same post IDs across accounts and invalid channel ownership. CI pending.

- Ordinary send handoff: ComposerDraftSession::submit now validates the captured draft and owning outbox, accepts unstaged/staged attachments, centralizes root-only priority metadata and consumes only the unchanged selected draft after durable outbox admission. Desktop and Quick call the same path; PendingPostService remains the sole send/upload/retry owner. Desktop retains its immutable retry payload and timer/UI cleanup. Added regression for offline/foreign-outbox/wrong-thread/missing-file rejection and successful draft consumption without touching a sibling thread. Fixed incomplete Backend metatype include in ComposerQuoteModel for Qt5/older Qt6.

- Edit submission uses PostCreateService::EditRequest for both frontends. Capture the interoperability prefix and existing file IDs once; Widgets substitutes its resolved attachment selection, Quick text-only edits preserve the original list. Existing edit HTTP path retained; no additional edit controller or cache. Desktop rejects whitespace-only new messages before locking its editor, consistent with common submission. Added immutable-edit regression.
