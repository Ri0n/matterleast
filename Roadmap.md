# MatterLeast 3.1 integration

- [x] Merge #564 (classic smileys, desktop composer and rendering).
- [x] Merge #565 (first-run sign-in, consistent channel icons).
- [x] Merge #566 (thread root permalink).
- [ ] Verify combined CI and fix regressions.
- [x] Android composer classic smiley conversion, wire serialization, draft autosave and immediate Backspace via hardware/IME deletion implemented; on-device IME and native undo still need verification.
- [x] Restore classic-name glyph presentation in Desktop and Android drafts/editing while preserving canonical Markdown; test round-trip and native Unicode.
- [ ] Verify native undo, complex formatting/serialization and precise escaping; refresh existing rendered messages on option change.
- [ ] Add further user feedback fixes in this branch.
- [ ] Merge into master only after readiness and green CI; retry 3.1 release separately.

## Unified Activity sidebar

- [x] Desktop channel labels and symbolic glyphs use Mattermost's foreground opacity: read 64%, unread/mentioned 100%, muted multiplier 40%. Keep selection contrast and DM avatars/presence unchanged. Light/dark rendering regression coverage added; CI and visual verification pending.

- [x] Add opt-in tray/Activity comparison traces for contributing entries, View scope, excluded destinations and badge aggregate; count only resolvable non-thread destinations in both projections, without changing read authority.
- [x] Queue a coalesced replay when Activity refresh is requested during reconciliation. Add two-account regression coverage for an update during count notification.
- [x] Desktop loading indicator derives from LongListCore pending item reservations, not paired view signals; preserve delayed display and clear on cancellation, source reset, or synchronous completion. Regression test covers synchronous completion and clearing the list.
- [x] Desktop merged team toolbar enumerates scoped account/team roots, uses one selected team per account, persists per-account choice, colors groups, and offers smooth horizontal wheel scrolling without selection changes, direct left-click selection and right-click server/team menus. Keep shared DM/GM branch and singleton team toolbar; compose team visibility with unread/text filters. Extend existing toolbar test with colliding team IDs.
- [x] Qt 5 CI follow-up: capture Activity count notifications using a typed connection rather than QSignalSpy, which cannot decode the unregistered uint32_t alias. Preserve the two-account reentrant regression assertions; rerun pending.
- [ ] Verify CI and reproduce red badge, spinner, and merged team switching on the physical client. The precise runtime source of the original stale Activity entry remains unconfirmed.

- [x] Rename the former Unread tab to Activity on both frontends, including history swipe titles and count updates. Preserve unread counter semantics, stored preferences and model identifiers.
- [x] Android Channels/Activity strip: derive separator count and segment geometry from the actual button count. Extend Quick smoke with a single centered divider assertion; CI and device verification pending.

- [x] Desktop: replace Attention tab with priority group in Unread, independent of additional filters; deduplicate by account and destination. Preserve attention-only desktop tray count.
- [x] Shared model: non-interactive divider between unread and read when both groups exist. During desktop text filtering the separator is hidden.
- [x] Android: remove Attention selector, use shared divider, update history and smoke tests.
- [ ] Verify combined CI and device UI.

- [x] Read DM/GM rows stay in the shared read group, sourced from the existing visible direct-conversation catalog (respect its history limit and hidden-conversation policy); sort by last message activity, not open time. Do not preserve read cursors or count read rows as unread. Desktop and Android open read conversations without an unread-post lookup.

- [x] Desktop composer: route local file URL drops and file-manager paste to the existing attachment workflow, not QTextEdit path insertion; preserve copy-only DnD, ignore directories, and keep normal text/remote URLs in the editor. Add viewport DnD regression test; CI pending.

## Post length limits

- [x] Read per-account MaxPostSize from existing config/client request (legacy fallback 16383); count Unicode code points as Mattermost does. Desktop oversized paste becomes a durable UTF-8 pasted-text.txt attachment; preserve existing text and selection, fall back to normal paste if file creation fails. Validate ordinary desktop submission before sending. Unit tests cover Unicode boundaries and selection replacement.
- [ ] Android oversized paste integration, final wire validation including quote fallback and all scheduled/edit paths, live server validation and attachment file-size checks.

- [x] Use single asterisks for italic in both composer frontends; keep accepting existing underscore Markdown. No underline extension (not supported by Mattermost Markdown). Cover in-word emphasis and keyboard shortcut in regression tests.

- [x] Trim leading/trailing Unicode whitespace from emphasis edit ranges (bold, italic, strike) on both frontends; preserve all original whitespace and internal content, no-op for whitespace-only selections, retain empty-selection typing and code formatting behavior. Regression coverage added; CI pending.

- [x] Drafts sidebar row: account-wide count of non-deleted draft entries (including attachment-only and recovered drafts), bold with count when nonzero on desktop and Android. Live targeted model updates via DraftService; no full tree rebuild or copied/sorted draft list. Regression coverage for count changes across team occurrences; CI pending.

- [x] Desktop Bubble pending delivery: share receipt gutter, font-relative slot size and overlay position with confirmed posts; remove pending-only header items in Bubble. Preserve Modern header/continuation behavior and failure actions. Regression coverage added; CI and visual validation pending.

- [x] CI follow-up: use owned BackendPost test fixtures, verify the Activity read rows/divider and three-tab layout, use the nondeprecated Qt 6.12 drag event constructor, and disambiguate repeated prose/inline-code spans in the Qt 5 Markdown fallback. Full CI rerun pending.

- [x] Desktop chat unread-entry marker: fixed semantic post ID, full-width separator outside bubble/date chrome, replaces first-unread navigation flash; no additional source row or read-state changes. Widget regression test added; CI and visual validation pending. Android parity not included.

- [x] Unread marker lifecycle: clear on timeline departure, resnapshot on entry before viewport read observation, retain while reading; regression test for retained thread re-entry. CI pending.

- [x] Fix unread separator re-entry with stale server counts: use the newer account-level semantic read-through cursor when capturing the entry boundary. Retained thread regression now explicitly verifies the stale-count precondition. CI rerun pending.

- [x] Pending outgoing attachment cards and local media: stable local-only metadata, per-file upload/awaiting-response labels, original reuse on server confirmation, local image decoding off the GUI thread, existing desktop gallery/player/save paths. Tests and CI pending; Android UI parity and visual acceptance remain open.

- [x] Follow-up: Quick local image decode and per-file upload labels, independent of media identities; desktop regression verifies local-only image decoding and independent overlay updates without recreating tiles. CI and device acceptance pending.

- [x] Quiet application logging by default: disable Qt debug/info before both frontends initialize, preserve warning/critical/fatal and native rule overrides; opt in with MATTERLEAST_DEBUG=1 or --debug-log. Remove legacy Backend stdout JSON dumps. Reuse mobile clock SVG in desktop Remind me submenu. Logging regression tests added; CI pending.

- [x] Defer startup outbox-to-drafts recovery until encrypted draft storage is loaded; preserve the backlog during live enqueue and suppress spurious empty-path save warnings without hiding real disk errors. Deterministic delayed-key regression added. CI pending.

- [x] Replace deployment-derived credential-key test inputs and golden digest with synthetic fixtures; explicitly require synthetic reproduction data and sanitized publication metadata. Further historical review remains separate.

- [x] Calls: use the native DM decline endpoint where available, keep group dismissal and revalidated older-server fallback, consume authoritative call completion/status in shared CallsSession. Add account/post isolation and terminal teardown regression coverage. CI and real two-client acceptance pending.

- [x] Calls decline follow-up: retain call_start identity, reconcile the exact terminal call post on media failure, preserve genuine failures without server evidence, and avoid deployment URLs/IDs in Calls HTTP diagnostics. Regression simulates missing terminal WebSocket events; CI/device retest pending.

- [x] Calls terminal UI: larger title and single result, center Call again after confirmed decline, hide inactive media controls; retry checks the original account/channel is idle. Track decline sound in #516. CI/device acceptance pending.

- [x] Calls: permit new invitations and joins while an old result remains open; preserve busy/teardown admission and invalidate stale retry callbacks. Android foreground ring uses native incoming-call channel sound, lifetime and sound policy. Regression tests added; CI and device acceptance pending.

- [x] Rapid calls redial: reconcile channel-only end against the captured invitation ID, defer reuse of retired RTC connection during upstream grace period, suppress leave/reconnect on unsent join, and cover retry/cancellation. Correct headless Calls test header include. CI and real device acceptance pending.

## Favorite searches (#511)

- [x] Persist named, account-qualified search queries and optional team scope in the existing workspace catalog; reconcile local virtual rows inside Favorites. Normalize search page ordering by creation time; add catalog and sidebar regression coverage.
- [x] Merge later search pages chronologically via exact LongListWidget/model row insertion, without reloading existing rows. Server relevance pagination can still reveal newer matches later; no eager search exhaustion.
- [ ] Verify CI and physical-device acceptance, including pagination against SQL and search-engine servers.

- [x] Desktop search star opens a named save/remove popup; restore exact team scope through existing Search page and provide Favorites row context removal. CI pending.
- [x] Android search team scope, named favorite popup, activation via shared Favorites rows and query scope in Back history. CI/device acceptance pending.

- [x] Search form has a separate 8px horizontal inset in addition to the standard 2px page gutter; keep the result timeline unchanged. Headless test assertions now isolate the shortcut insert/remove phase, and Quick smoke resolves the current Loader item rather than a possibly retired QObject. Prior Debian job failed to pull the Docker image; rerun with the next revision.

- [x] Embed the favorite star in the search editor's trailing edge (desktop and Quick), reserve text space and keep the popup anchored to the star. Existing completion-aware editor and search submission unchanged. Add geometry regressions for both frontends; CI pending.

- [x] Use the existing palette-aware sidebar delegate and action-button rendering for saved search and submit magnifiers; Quick submit uses a live theme tint. Record the reusable icon rules in AGENTS.md and test light/dark and selected colors. CI pending.

- [x] Optically balance saved-search sidebar magnifiers at 20px inside the unchanged icon slot; enlarge the embedded star and simplify both bookmark forms to Edit bookmark / Name / Save / Delete, with compact action rows. Fix the Qt 5 CI range-loop-copy warning in the icon regression. CI pending.

- [x] Center the desktop bookmark star using outline/filled SVG masks rendered by ThemeIconButton instead of font-dependent star glyph metrics; keep the editor inset and popup unchanged. CI and visual confirmation pending.

## Server search bookmarks

- [x] Store bookmarks in Mattermost user preferences with one deterministic key per query/team, shared Account cache and durable pending writes/deletions. No migration of the earlier local-only format. Reuse generic Backend preference fetch and WebSocket events; fence snapshots against intervening mutations and retry queued writes on reconnect. Both UI frontends unchanged.
- [x] Add catalog regressions for identity, deterministic keys, stale snapshot/pending overlays, acknowledgments, restart tombstones and no legacy import; exercise real HTTP PUT/POST and WebSocket event handlers using two independent catalogs against the loopback fake server. Repair the desktop star test fixture to use a configured account.
- [ ] Run CI and verify synchronization between physical devices on a real Mattermost instance.

- [x] Fix asynchronous preference acknowledgments capturing a Qt JSON iterator proxy instead of an owning value. Cover superseding an in-flight rename before its acknowledgment, and record the Qt proxy lifetime rule in AGENTS.md. CI and real-device retest pending.

- [x] Correct account isolation regression expectations for deterministic keys (same key in distinct accounts is valid); fix MSVC shadowed-local warning. CI pending.

- [x] Extract reusable session-scoped UserPreferencesSync: one REST/WS cache, coalesced reads, ordered writes, stale snapshot fencing and typed completion signals. Move bookmark wire serialization, flags and sidebar consumers onto the shared stream; retain durable bookmark policy in Account. CI pending.

- [x] Coalesce superseded unsent writes, never acknowledge a superseded key as the latest durable mutation, project sidebar changes per key, and add a held HTTP snapshot / intervening WS event regression. CI pending.

- [x] Unify the sidebar's snapshot and delta preference projection; remove duplicate category decoding and temporary timestamp maps. Preserve monotonic recency, snapshot defaults and per-key deletion. Extend the sidebar integration test to verify that deleting one visibility preference does not reset another.

- [x] Update headless startup isolation regression to expect one shared preference load per account and wait for completion before explicitly refreshing. Preserve authentication/cookie assertions.

## Android daily-workflow parity (#502)

- [x] Establish UI quality requirements in AGENTS.md; consolidate channel property and topic writes into a shared acknowledged changed-field PATCH.
- [ ] Run CI and physical-device acceptance; verify native paste/IME behavior, full wire length validation for every edit/schedule path, and teamless channel mentions where applicable.

- [x] Android channel properties editor (name/topic/purpose), aligned fields, theme icons and fixed Save/Cancel footer. Use exact account/channel target from header or sidebar; preserve unedited fields and keep input on failure. Sidebar member/profile/search and category creation+move implemented; invitations from member directory use its own account/channel. Direct invitation shortcut checks server permissions before opening the scoped picker; device acceptance pending.

- [x] Android bulk insertion uses shared PostLengthPolicy and managed pasted-text storage, preserves prior draft/selection and validates ordinary/scheduled composer length. Unread separator is bound to an authoritative semantic post ID, outside the bubble and without an extra source row; manual unread repositions it. Native IME and visual acceptance pending.

- [x] Reuse account-owned local attachment registration and existing asynchronous raster/video/file viewers; expose per-file upload progress and waiting-for-post-confirmation labels from the shared outbox, show compact progress on media and file cards. Enable team-qualified channel links through the shared linkifier/router. Cross-account profile popup and Message action use the selected account. Teamless channel links remain undefined.

- [x] Extend channel PATCH and Quick smoke tests for changed properties, unread divider geometry and durable oversized paste. CI pending.

- [x] Enforce the account server post limit at the shared final wire boundary for creation/forwarding, editing, scheduling and scheduled updates/Send Now. Store the parsed limit once in account Storage, use both existing config consumers, and retain the last value on empty config. Local rejection is definitive, not a retryable or ambiguous delivery; edit UI keeps input and displays the limit. Extend existing Unicode and native scheduling transport tests. CI, actual server and physical-device acceptance remain pending; file-size checks and native IME/paste remain open.

- [x] Do not reject a composer buffer solely because unresolved inline-image markers exceed the limit; enforce the final resolved wire. Extend the transport regression for expansion/shrinkage and a corrected Send Now after local rejection (no premature schedule deletion). CI pending.

- [x] Shared account-scoped attachment limits: parse MaxFileSize (64-bit bytes) and EnableFileAttachments in the existing client config path; unknown limit is not a guessed restriction. Check the open file before multipart submission, and limit the existing streaming document import and UTF-8 pasted-text storage. Desktop exposes early upload errors without dropping restored attachments; Android captures immutable limits for import workers. Handle proxy HTTP 413 and test exact boundary, changed file, independent accounts, disabled uploads and imported/pasted bytes. CI and physical SAF acceptance pending.

- [x] Fix Quick semantic channel-link and already-read Activity row admission (previously discarded without a pending target). Route same-origin post permalinks inside the app; keep foreign HTTP(S) external. Shared team-qualified generated links work offline and with server URL prefixes. Teamless mentions use explicit mobile conversation team context or a single account team; never select arbitrary teams. Add shared route and Quick navigation/history regressions. Multi-team context-free chooser, desktop error presentation and physical acceptance remain open.

- [x] CI follow-up: initialize UserPreferencesSync for synthetic authenticated ThreadTabsIntegrationTest sessions, including retained-user replacement sessions. This restores the real login invariant without weakening preference transport validation or assertions. Qt 5/Qt 6 desktop rerun pending.

- [ ] #502 next increment: ordinary post editing moves into the existing Quick composer (Markdown, emoji, autocomplete and attachment import). Keep ordinary/recovered drafts separate; retain existing attachment IDs, append new uploads using the shared batch service, guard the edit target against concurrent changes, and retain input on failed acknowledgement. Existing-file removal, connected end-to-end UI acceptance, shared action admission and attachment batch saving remain follow-up. CI pending.

- [x] Fix reply action admission: BackendPost::hidden describes parent timeline topology, so it must not block actions inside the correct thread. Add offline Quick copy regression and shared patch fixture assertions for original attachment retention, new inline references, rejection and confirmed retry. Connected Quick edit acceptance still pending.

- [x] Android ordinary Drafts: add explicit account-qualified trash action and reuse the scheduled confirmation dialog. Delegate deletion to DraftService for ordinary, recovered and offline drafts; smoke covers wrong-account rejection and local removal. Server attachment draft synchronization remains separate.

- [x] Draft sync recovery (#502): recover unpublished dirty text drafts after a complete server list, without overwriting an existing server draft; do not treat a failed team list as an account-wide unsupported API, re-probe on replacement session and resync after realtime recovery. Shared loopback fixture covers missing flush, existing server copy, local attachments and a transient team-list 404. CI and actual-device reproduction pending.

- [x] Android right-swipe actions in Drafts, Saved and Personal: reuse MessageBubble's directional handler with identity/account scope fencing; short, left and cancelled drags do not commit. Drafts and Personal reuse deletion confirmation, Saved only removes the bookmark; keep long-press fallback without permanent draft trash buttons. Physical touch/scroll arbitration and CI remain to be verified.

- [x] Drafts swipe becomes a reversible view-only removal stack: hide staged rows, undo last, confirm all from header, cancel on leaving, scheduled navigation or application suspend. Fence each key by its revision so a newer remote edit cannot be deleted. Reuse ordinary DraftService only on explicit commit; no per-row confirmation. Quick smoke covers multi-stage, LIFO undo, suspend, account isolation and commit. Personal/Saved behavior unchanged. CI/device verification pending.

- [x] Verify staged draft removal on view hiding/navigation and revision change, including header action visibility. Cancel pending view-only changes when the collection is hidden even if the retained model survives.

- [x] Android channel creation: direct New channel header-menu entry reuses the public-directory form; automatically select the only connected account/team in either browse or create mode, retain an explicit account-qualified choice for multiple teams. Menu icon smoke updated. CI and physical-device acceptance pending.

- [x] Android channel details visual follow-up: aligned labeled outlined inputs, multiline placeholders and focus borders, left-aligned action rows with consistent icons, separate summary and explicit palette-aware rounded footer controls; keep existing PATCH and account scope. Scroll body independently of footer. Quick smoke checks editor geometry and visible field backgrounds. Device visual verification pending.

- [x] Channel properties entry regression: prepare requested edit page before popup open, hand off from closed conversation/sidebar menus, defer overview Edit transition until pointer release is complete. Exercise a real pointer click on Edit properties as well as direct opening in Quick smoke. Device reproduction not yet confirmed.

- [x] Supersede separate view/edit channel properties with one permission-aware form. Keep the themed controls, existing closed-menu account/context handoff and acknowledged changed-field PATCH; remove duplicate edit/favorite/convert/leave shortcuts from the form. Preserve read-only viewing and test offline menu opening, stale permission results, styled field geometry and effective role permission. CI and device acceptance pending.

- #577 Android ANR report: Android main-thread trace stalls in QtInputDelegate.keyDown after Back, without a native Qt-thread stack identifying the underlying cause. Stabilize popup geometry independently of content height, keep a single set of plain-text fields (read-only until the matching permission response), prevent initial editor focus, and defer menu handoff and permission request until transitions finish. Add non-identifying lifecycle diagnostics and extend Quick smoke for read-only fields, stale permission, unchanged modal height, wrapped long content, event dispatch and Back; repair an extra closing parenthesis in the earlier smoke test. Markdown topic preview is no longer rendered in this form. CI and physical Android verification pending; this is a defensive fix, not a confirmed native deadlock diagnosis.

- [x] #577 Android page navigation: replace channel properties and group conversion popup with ordinary pages in a retained workspace StackView; retain short destructive leave confirmation, page-scoped requests, safe-area and IME handling, and fixed footer. Prevent hidden conversation read observation. Extend Quick smoke for stack/back/workspace preservation, and fix prior smoke compile error. CI and device validation pending.
- [ ] Migrate other long-form mobile editors to the same navigation stack (settings, profile and member management); review each independently for keyboard, Back, scope and unsaved-state behavior.

- [x] #577 Android follow-up: scoped search starts editing with one trailing space and IME focus; full-screen channel creation with topic/purpose, one server mutation, team scope and failure retention; standalone Set status menu action with one-tap presets/recent statuses, availability, expiry and clear, profile display-only. Update Quick smoke and backend creation loopback coverage. CI and device acceptance pending.

- [x] #577 Android follow-up: return from Search to the originating conversation, background the Android task at navigation root, add poll answer borders and explicit dynamic vote limits (Unlimited and 1…N), and update legacy channel creation regression test. Quick smoke covers search and vote transitions. New CI and device validation pending.

- [x] Android jumbo Unicode emoji and compact singleton image bubbles: reuse QtCore emoji-only classification and graphical Jumbo sizing, measure a single preview using the existing layout. Quick smoke extended; CI and physical-device review pending. Account-scoped custom/image-backed emoji remain in #579.

- [x] #580 Quick smoke follow-up: Android native build passed; Linux QML smoke reported cyclic IME bottom-margin bindings in both channel editor pages and a missing optional video flag in the singleton media fixture. Clamp to the containing item's height, not the dependent layout height, and coerce the optional flag to Boolean. Retain strict QML warning failure and the new geometry regression test. Fresh CI pending.

- [x] 3.1 preparation: address Fedora Qt 6.11.3 encoded bare URL anchor regression without weakening tests or altering explicit links; add focused Fedora Markdown PR verification and diagnostics. #494: foreground call window screen-on flag tied to active visible call, with native lifecycle cleanup and Quick regression coverage. New CI/Fedora verification and physical Android timeout check pending; do not tag until green.

- [x] #494 proximity follow-up: window-owned native proximity lock gated by the existing visible call screen policy and confirmed active Telecom earpiece route; immediate release on other routes and all lifecycle exits. Previous #581 revision 40917b9e passed CI, Android APK/Quick and Fedora Markdown; new revision requires CI and physical sensor/route verification before release. No manual sensor or partial CPU wake lock.

- #581 proximity CI follow-up: standalone Android WebRTC probe failed javac because Telecom's screen observer referenced the Qt-dependent MatterLeastActivity class. Replace the concrete type with the service-local CallScreenObserver interface; Activity implements it, weak reference and main-thread lifecycle retained. No probe stubs or test bypass. Fedora passed on the previous head; fresh CI pending.

- [x] Stable release packaging: add Ubuntu 26.10 amd64 runtime, debug-symbol and SDK DEBs, using distribution Qt 6 in the official Ubuntu 26.10 container on the 26.04 runner. Release opts in to the existing DEB matrix; nightly and regular CI retain their existing targets. Release asset verification requires all three packages. First container build and package verification remain pending.

- #582 CI follow-up: the dependency-lock test correctly rejected the unnecessary libssl-dev package in the Ubuntu 26.10 container bootstrap. Remove it; distribution QCA uses its prebuilt provider, and no OpenSSL headers are needed. Keep the existing dependency contract test unchanged. Fresh CI pending.

## Desktop memory regression (2.7 → 3.x)

- [x] Add manual comparison workflow and isolated Linux desktop startup / selected QtTest sampling; separate optional heaptrack pass.
- [x] Add sampler unit tests, require the selected QtTest workload to actually pass, and trigger the dedicated comparison only on benchmark-related PR changes or manual dispatch.
- [x] First v2.7/v3.0/v3.1 workflow completed successfully; no twofold increase reproduced in startup and selected integration workloads.
- [x] Add kernel per-process peak RSS, explicit short-sample coverage, run-to-run ranges, startup latency, binary identity/build metadata and standalone executable comparison.
- [ ] Validate the extended runner on CI.
- [ ] Optional if a real-session regression warrants it: synthetic server plus revision-independent desktop driver for login, history volume, channel/thread cycles, release and reconnect checkpoints; narrow confirmed regression by commit.

## Stable Android APK variants

- [x] Require standard and operator extra-CA ARM64 APKs in stable release packaging; keep regular CI/nightly unchanged and use variant-specific concurrency.
- [x] Backfill only missing variants from an existing tag without replacing assets; verify uploaded digest and size.
- [ ] Verify CI, signed extra-CA APK and publication for v3.1; verify normal stable release integration.

## Desktop sidebar row height

- [x] Derive a shared row height from the largest decoration (DM avatar including presence badge clearance), action icons and normal/bold font metrics. Preserve hidden team rows, Activity divider and drag geometry. Extend the existing sidebar delegate regression test for normal and enlarged fonts, DM avatars, presence and unread states.
- [ ] Verify CI and desktop rendering.

## Corporate push delivery (#588)

- [x] Record agreed deployment architecture and acceptance gates in [corporate push plan](docs/android/corporate-push.md); reuse configured lab and retain legacy FCM path.
- [ ] P0: validate runtime Firebase initialization, cold delivery and supported multi-project behavior; probe Mattermost/Calls hook eligibility/order without delivery side effects.
- [ ] P1–P2: implement server-owned direct FCM plugin and compatible client registration/verification only after feasibility gates; keep official push and Firebase-free builds independent.
- [ ] P3–P4: physical-device acceptance and administrator/store documentation; evaluate UnifiedPush separately. No public relay or shared server credentials.

## Shared Bubble alignment preference

- [x] Add a default-enabled, Bubble-only live-preview option allowing own messages on the logical trailing edge; disabling it aligns all messages on the leading edge (RTL-aware). Retain the wide-row threshold, author colors, avatar/corner placement and existing widget identity. Extend PostAuthorGroupingTest for live toggles, theme switch and both layout directions.
- [ ] Verify CI and desktop rendering.
- [x] Expose the same preference in Android settings and bind MessageBubble placement and corner to it and the UI direction. Extend Quick smoke for incoming/outgoing, LTR/RTL and live preview; preserve existing gesture and receipt behavior.
- [ ] Verify Android CI and on-device layout.

## Activity toolbar

- [x] Shared View/filter-scoped mark-all-read operation, batch channels and separate CRT acknowledgements; desktop and Quick double-check action with confirmation.
- [x] Generic horizontal QML toolbar shared by Activity and composer.
- [x] Add loopback batch acknowledgement/account-isolation/newer-post regression and Quick narrow-toolbar checks.
- [ ] Verify CI, multi-account real-server bulk read and physical touch scrolling.

- [x] Normalize Activity double-check geometry and enabled/disabled contrast in Widgets and Quick; add raster aspect/DPR and palette-state regression.

## Seasonal Snow animation cost

- [x] Replace continuous sizes and per-frame vector drawing with three radii and lazy 60-degree sprite cache at final DPR; keep the current frame cadence and settings.
- [x] Invalidate only old/new changed sprite bounds and skip irrelevant paints; preserve normal QWidget background propagation, pause and unload.
- [x] Extend existing plugin tests for rotation/cache/DPR and real sparse invalidation.
- [ ] Verify CI and compare CPU utilization on the same desktop/window and intensity with the previous implementation.

- [x] Add versioned optional window visibility host/accessor and a shared event-driven desktop Qt exposure monitor; snow pauses on Hidden/Occluded, resumes on Visible/Unknown without clearing its sprite cache.
- [ ] Verify native X11, Wayland/compositor and Win32 coverage; add platform-specific detection when Qt exposure is insufficient. Test partial overlap, different workspaces, minimize/restore and plugin unload on real desktop.

- [x] Avoid scheduling refresh for unchanged Qt Expose events; add opt-in visibility and snow frame-timer transition diagnostics for the reported Wayland CPU regression.
- [ ] Compare the same warmed-up workload with snow disabled/enabled and monitor transitions on the target compositor; reported 9% to 14% CPU change is not yet attributed to the monitor.

- [x] Experimental Wayland frame-permission pacing through the existing optional desktop host, with single-shot timing and sparse QWidget invalidation; add fake compositor stall/resume/unload test and process-local A/B controls.
- [ ] Measure actual FPS, dirty region and CPU for timer-only, timer+monitor and compositor-paced modes on KWin. Do not attribute the 9% to 13% regression without isolating it.
