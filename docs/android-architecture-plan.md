# Android and frontend-independent architecture

Status: Phase A in progress; A2 implementation accepted, A1 target separation ongoing, A3 active. Updated after #453; shared per-viewport timeline state and source replacement fixes pending CI.
Integration branch: `feat/android`. Baseline: master at `0d07e15b29239dd0921d0e5d192f3c2b952e3279`.
This is the task plan and acceptance contract, not a history of individual commits. Update it when decisions or ownership change. Existing subsystem contracts remain authoritative unless explicitly revised here and in the corresponding document.

## Scope and non-goals

Phase A separates application/business logic and reusable presentation from Widgets, without introducing QML at all. Phase B adds an Android-only Qt Quick frontend on top of the same production code. A future CLI/TUI is a design constraint, not a product deliverable. Desktop remains Widgets, including Qt 5 and Qt 6 support, without discovering, compiling, linking, deploying or requiring Qt Qml/Quick (including transitive dependencies introduced by this work). No desktop UI redesign, Qt baseline bump, plugin SDK ABI change, settings migration, cache schema change or dependency upgrade solely for this refactor. Do not rewrite working backend or timeline algorithms. Android UX must be native to the form factor, not a copy of desktop layouts.

## Maintainer decisions and detailed plans (2026-11-29)

- Confirmed Qt5/Qt6 desktop, headless core without QtGui, existing desktop plugin ABI, Android 9/API 28 and arm64-v8a initial baseline (toolchain compatibility still to verify), Calls optional for first usable APK.
- Desktop visual appearance and behavior must remain unchanged; internal model/view/controller refactoring is explicitly expected. No frontend-specific conditional branches inside ChatArea, ChatLogWidget or OutgoingPostCreator. Keep these as desktop implementations; Android QML and Quick adapters together under a separate mobile frontend, future terminal separate. Platform-level conditionals at adapter/build boundaries only.
- LongList: reuse the existing algorithm by extracting generic QtCore geometry/anchor/demand/materialization engine from LongListWidget; desktop and future Quick adapter use it. Do not write a second approximation in JavaScript or replace desktop scroll implementation wholesale. Generic component reusable beyond chat and across projects.
- Sidebar: preserve complex working ordering, incremental reconcile and drag/drop semantics; characterize before migration and require manual review.
- Document every discovery and design change in this dedicated branch as work proceeds, before implementing high-risk changes. Each high/very-high milestone has its own current/target architecture, preserve/do-not-change list, proposed PR sequence and tests. Existing authoritative subsystem docs are linked, not duplicated. Findings are evidence, proposals marked as such; update status/results in place, not an unbounded changelog.
- Prefer MIT for independently authored project-owned new files and rights-cleared existing files; audit historical provenance before relicensing. See [licensing](android/licensing.md). No blanket relicensing.

| Work package | Detailed plan |
| --- | --- |
| A1 | [a1-build-boundaries](android/a1-build-boundaries.md) |
| A2 | [a2-application-lifecycle](android/a2-application-lifecycle.md) |
| A3 | [a3-core-platform-plugins](android/a3-core-platform-plugins.md) |
| A4 | [a4-sidebar](android/a4-sidebar.md) |
| A5 | [a5-conversation-navigation](android/a5-conversation-navigation.md) |
| A6 | [a6-long-list-and-timeline](android/a6-long-list-and-timeline.md) |
| A7 | [a7-composer-post-actions](android/a7-composer-post-actions.md) |
| A8 | [a8-remaining-ui-services](android/a8-remaining-ui-services.md) |
| B3 | [b3-quick-long-list](android/b3-quick-long-list.md) |
| B5 | [b5-mobile-lifecycle](android/b5-mobile-lifecycle.md) |
| B6 | [b6-feature-parity](android/b6-feature-parity.md) |
| L1 | [Cross-project licensing](android/licensing.md) |

## Dependency and lifetime contract

Proposed build graph (names may be adjusted during A1):
- `matterleast-core`: Core/Network/Sql/WebSockets, crypto, credential abstraction, accounts, services, authoritative post/cache state, data-only policies. Must configure, link and execute under QCoreApplication, no QtGui, Widgets, Qml or Quick in its transitive Qt target graph. If an existing dependency cannot satisfy this, isolate it behind a real service boundary; record any temporary exception with removal PR.
- `matterleast-presentation`: reusable QObject/QAbstractItemModel controllers, sidebar/timeline/composer/navigation models, semantic actions, view sessions. Prefer QtCore only; shared graphical formatting/decoding may live in a separate optional QtGui-only support target (not required for headless operation). No Widgets/Qml/Quick, no GUI application singleton. Distinguish a presentation model from authoritative storage; do not duplicate durable state.
- `matterleast-widgets`: existing dialogs, delegates, LongListWidget, desktop shell, tray, desktop rendering and platform adapters. Desktop executable composes these and core. Optional graphical helpers (Qite, syntax highlighter, spell editor) are linked only where needed.
- Android executable and QML module (phase B only): Qt6 Quick/Qml/QuickControls, Android platform adapters and optional Multimedia. No Widgets frontend or desktop plugin implementation in the APK. Do not use a QML engine as a service locator.
- Future console can compose the first two layers with QCoreApplication and its own platform adapters.
Dependencies point down only; no shared service includes a frontend header. QObject properties/signals and model roles are allowed in A and require no QML. Prefer concrete classes with clear ownership and small test seams to interfaces for every class. Platform ports only where capability actually varies (credential access, notification delivery, file/URI access, activity, media, OS integration). Async requests have explicit completion, failure and cancellation; no nested QEventLoop, modal dialog in core, timer-based workaround or unowned callback.
Application-scoped composition root owns AccountManager, PluginManager or its shared runtime, options/config initialization, migrations and application services. Account owns its optional Backend and reconnect state; AccountManager coordinates profile admission and retirement barriers. Views may overlap. On removal, invalidate requests/observers and detach views before Storage reset; no UI object owns Backend. Account + semantic destination + session validity scope asynchronous work and actions. Preserve options formats, keyring scoping, view persistence and profile semantics. Concrete widget/delegate geometry application belongs to frontends; the generic long-list engine owns reusable numeric geometry, viewport intent and range planning, never a chat controller. See A6.

## Baseline audit

Inspected current master source tree, CMakeLists.txt, AGENTS.md, existing post-source/long-list/read-tracking/workspace docs, relevant headers and entrypoint. Full include/link inventory and runtime regression measurements are A1 deliverables, not assumed complete.
- CMake recursively globs almost all production cpp into matterleast-core OBJECT, links Widgets, Svg, qsourcehighlite, spellcheck and optional Qite; top-level Widgets discovery unconditional; old ANDROID branch references obsolete root files. Tests often link that mixed target. plugins and QSourceHighlite subdirectories unconditional. Qite target links Widgets + Multimedia; X11/DBus/native update paths need proper frontend/platform gating. Audit QtKeychain/QCA/miniz dependency lock and transitive targets, not just direct links.
- main.cpp MattermostApplication : QApplication mixes AccountManager/PluginManager/MigrationManager with tray/window/login flow, notification activation, restore and shutdown. AccountManager.cpp already owns retry/replay and network change detection; Linux netlink must be checked for Android rather than copied blindly.
- Backend and many services are already QObject-based. BackendUser stores QPixmap avatar; audit AvatarImage, emoji registry, BackendChannelDisplay, BackendFile, ServerUiService/ServerDialogsMap, presence monitor, storage/config and other dependencies. Avoid converting every QImage to bytes if a separate optional QtGui cache suffices, but core must not construct GUI objects.
- AccountListModel, WorkspaceTreeModel, ViewNavigationSession already exist, mostly QtCore; reuse. AppNavigationService references MainWindow; NavigationUiController and ChannelPageHost manage Widgets. MainWindow split cpp files still orchestrate application workflows.
- ChannelTree : QTreeWidget plus ChannelItem/TeamItem subclasses combines identity, sorting, hierarchy, selection, drag, realtime changes, unread and navigation. AttentionList, ChannelQuickList, SidebarQueueSources and existing policies must share semantic data, not copy it. ConversationsManager and FollowingModel are useful existing boundaries.
- AbstractPostSource/IndexedPostSource, ChannelPostSource/ThreadPostSource, FilteredPostSource and OutboxPostSource are a strong existing source contract. ChatLogWidget owns post-specific presentation, semantic viewport bookmarks, visibility-derived reads and navigation; LongListWidget owns desktop geometry. ChatArea controls composer, thread/channel commands, typing and state. PostWidget/PostStructuredContent and attachment/reaction widgets mix presentation and actions.
- OutgoingPostCreator inherits MessageTextEditWidget and mixes draft/quote/edit/poll/attachments/clipboard/picker behavior. PendingPostService, PostCreateService, DraftService and AttachmentUploadService already exist; reuse them.
- NotificationManager owns tray; AccountNotifications accepts a QWidget callback. UserActivityMonitor must separate OS input observation from presence policy. PluginManager provides QAction/menu and window overlay extensions as well as account-scoped Calls operations. Preserve desktop SDK and signing; separate shared plugin runtime from Widgets extensions.
- Existing AnyKeep examples: src/mobile/AGENTS.md, src/mobile/CMakeLists.txt, androidplatformservices.*, docs/android-build.md, Android build/signing/audit scripts. Reuse patterns for Android-only composition root, platform intents, explicit bundled plugin allowlist, packaging and model tests. Do not import AnyKeep's desktop QML dependency structure.

## Implementation status

| Package | Current state |
| --- | --- |
| A1 | Partial: QtCore model subset and CI accepted (#428); final target separation and full headless closure remain. |
| A2 | Implementation accepted (#430–437, revised Account ownership in #442); manual platform checks deferred to A9. |
| A3 | Active: avatar extraction and stable account-local data/services/source chains accepted (#438–443); server dialog correlation accepted (#444). Plugin runtime/desktop adapter split and removal of legacy Backend reset callback accepted (#445). Encoded avatar residency, Widgets session independence, remaining platform boundaries and real headless linkage remain. |
| A4 | Planned; stable ConversationsManager and FollowingModel provide prerequisites. |
| A5 | Started: semantic navigation/presentation boundary accepted (#445); shared timeline acquisition, retention, recovery and read dispatch accepted (#446); remaining conversation state and view/session independence remain. |
| A6 | Active: shared semantic read dispatch accepted (#446); generic QtCore height index, viewport ranges and anchor arithmetic accepted (#448). Logical state, demand and eviction planning accepted (#449); seek generation, sticky-end intent and persistent viewport lock state accepted (#450). Test suite consolidation accepted (#451). Shared sync/restore priority, geometry visibility, unread queries, sparse availability reconciliation and manual-unread gate accepted (#453). Per-viewport read/checkpoint and semantic navigation state, source replacement fencing and account-owned unread completion pending CI. Remaining shared source binding/Qt Quick adapter, session-independent views and manual desktop regression. |
| A7 | Started: direct account draft binding, shared quote/priority submission and explicit Backend-owned upload/mutation services accepted (#447); remaining editor/view lifetime and upload orchestration pending. |
| A8–A9 | Pending. |
| B1–B7 | Pending; no Android frontend yet. |

## Phase A — frontend separation (no QML)

Each numbered work package is an independently reviewable PR or a sequence of small PRs with the same base branch. Do not force every package into one large PR. All packages keep desktop usable and tests green. A1-A3 establish seams; later extractions may be split/reordered only after recording dependency rationale.

### A1 — baseline and enforceable build boundaries
1. Inventory actual source ownership and direct/transitive Qt includes, link targets, generated moc/uic, global app access, platform APIs, resources and build flags. Map all mixed files/tests to planned owners; capture desktop CI baseline and a manual regression checklist.
2. Organize source directories around dependency boundaries and give each real target a small local CMakeLists.txt, composed with add_subdirectory(). Explicit source lists or local file(GLOB/GLOB_RECURSE CONFIGURE_DEPENDS) are both valid within a homogeneous target directory; avoid a recursive glob across different target trees, and do not maintain a central per-file ownership manifest. Introduce shared core/presentation/widgets targets incrementally; keep old integration test linkage via an explicitly temporary aggregate if necessary. Remove stale Android branch or mark unsupported until B1. Keep legacy desktop output/package/SDK identities.
3. Add a no-Widgets/no-QML compile/link guard for shared targets, with a QCoreApplication test executable that runs without DISPLAY/platform plugin. At first target the extracted subset; expand until full core and presentation are covered. Validate transitive imported target graph, actual binaries and public includes; do not confuse offscreen QApplication with headless. CMake configure of headless-only must not find Widgets/Qml/Quick. Desktop CI remains on existing Qt5/Qt6, with no QML dev modules installed in at least one clean job.
4. Keep dependency gates, generated options, feature macros and optional plugins consistent across targets. Resource init for shared data must work without desktop main. Add integration branch to appropriate push CI, keep PR CI, do not publish nightlies/releases from this branch.

### A2 — application lifecycle, accounts, credentials and activity
1. Extract application startup/restoration/shutdown orchestration from main.cpp, preserve migration order and Config/MLOptions policy. Login candidate creation/submit/cancel, errors, retry/authentication-required transitions belong to shared controller/AccountManager; LoginDialog collects fields and displays state. No modal callback in shared flow.
2. Preserve asynchronous profile suspension, shared accounts between views, reconnect/resync, teardown ordering, credentials and cancellation. Abstract platform credential access only if required; default never stores plaintext tokens. Separate settings data/schema and editing/validation from desktop settings UI.
3. Separate presence/activity policy from OS idle/event sources; preserve desktop X11/Windows behavior and provide deterministic fake/headless activity. Define application active/foreground and explicit visibility input for future Android.
4. Tests: no saved account, restored multi-account with mixed failure, login failure/cancel, exclusive profile switch, overlapping views, disconnect/logout while reconnect or callback pending, network change, shutdown with in-flight requests; verify no hidden window needed.

### A3 — backend and platform dependency cleanup

Plugin menu descriptors, invocation and activation are separated from the desktop QAction/overlay adapter in #445. Backend no longer reaches into PluginManager on retirement. Existing plugin ABI remains; the internal desktop compatibility declarations and final target split still need cleanup.

1. Resolve BackendUser QPixmap and similar avatar/image/emoji data dependencies: store semantic identity/cache data in core; decode/rasterize in graphical support, preserve lazy fetching, cache and notification granularity. Remove direct QWidget/QApplication/QDesktopServices/dialog creation and theme dependencies from services; server OpenDialog events become data + validated action APIs.
2. Separate generic attachment transfer/cache/save/export orchestration from file picker, clipboard, external viewer, URL launch and desktop-specific path choice. Use explicit cancellation, errors and safe account scope. Keep attachment cache reuse and streaming semantics.
3. Extract application-wide non-UI plugin lifecycle and Calls event/state/accessors from Widgets menu/overlay handling. Existing PluginApi interface headers, CMake exports, signatures and desktop ABI must remain compatible; UI extensions adapt existing API rather than polluting common runtime. Optional unsupported features report capability unavailable. Headless core can run without native plugins, Multimedia, AI, X11, DBus.
4. Tests: real core authentication/network/cache/emoji metadata/attachments under QCoreApplication, fake platform adapters, plugin disabled/enabled integration and existing SDK package smoke at milestone (not every PR).

### A4 — sidebar model and actions (high-risk milestone)
1. Introduce a real hierarchical QAbstractItemModel (working name ConversationTreeModel) for current active view, with stable semantic account/team/category/channel identity and incremental row insert/move/remove/dataChanged. Reuse ConversationsManager, existing sorting policies, WorkspaceLayout and FollowingModel. Distinguish semantic identity from QModelIndex and presentation occurrences; do not conflate same IDs across accounts. No model reset/recreation for ordinary changes, no periodic rebuild.
2. Preserve one-visible-account tree exactly; multiple visible accounts group team/category channels by account, merge DM/GM by existing sort policy, preserve preferences, category manual ordering, favorites, mute, unread, filters, team context, virtual destinations and DnD operations. Data roles include IDs, kind, display name, unread/attention counts, status, avatar/emoji reference, category flags and action availability; theme color/icon drawing stays outside.
3. Move server/category/channel/search commands and validations out of item widgets. Desktop QTreeView and delegates consume common model; preserve expansion/selection, tooltips, hover, right/middle click, drag auto-scroll and no accidental open. Keep a temporary adapter only if bounded to a documented removal PR, not a second live tree.
4. Extract shared Following/Attention/Unread queue projections and saved/drafts/recent mentions/search list data with existing ordering and selection-retention rules; reuse per-account subscriptions; no independent read counters.
5. Test with QAbstractItemModelTester where baseline allows, persistent indexes, duplicate remote IDs on separate servers, multi-account view transition, unread/mute/filter/order changes, selected-row removal, moves, drag policy. Compare desktop before/after including memory and event volume for large sidebars. Do not merge this milestone without manual desktop review.

### A5 — navigation and conversation ownership

The semantic navigation/presentation boundary was accepted in #445; the existing Account, PostSource, FollowingModel and ConversationsManager now handle shared source and read operations; full session-independent presentation remains outstanding.

1. Retain ViewNavigationSession and semantic destinations (account/channel/thread, saved/drafts/search etc.), split AppNavigationService routing/resolution from MainWindow, NavigationUiController and ChannelPageHost. Shared navigation commands are semantic; desktop tabs, splitters, reparenting, detached windows, pin layouts and platform Back gestures stay in frontend. Persist existing stable tab IDs/history/bookmarks with no format changes unless justified.
2. Extract remaining conversation state from ChatArea into existing Account, PostSource and service owners first: exact account + channel/thread context, subscriptions, permissions, typing and action availability. Add a per-view state object only if it has a real independent lifetime and no suitable existing owner. View lifetime != backend lifetime. Avoid duplicate network loads on tab/phone page recreation. Keep passive restore vs active navigation distinct.
3. Tests: pinned tabs, per-view history, cross-account permalink/notification, back/forward, detached/docked thread, repeated Following activation, cancellation of late requests, logout while page alive. No new widgets or layout changes.

### A6 — timeline, viewport semantics and read tracking (high-risk milestone)
1. Preserve AbstractPostSource / IndexedPostSource contract and current Channel/Thread -> Filtered -> Outbox chain; do not create second authoritative post list. Introduce a reusable QAbstractListModel adapter/projector exposing identity, availability, pending/error/delivery, semantic row data and exact source transitions. Desktop can consume the same source contract with LongListWidget; do not replace LongListWidget by QListView merely for uniformity. Avoid materializing entire histories or one QObject per unloaded row. Map gaps and synthetic rows explicitly, never invent read evidence or fetch in data().
2. Move non-geometry semantics from ChatLogWidget/PostListWidget: semantic seek/anchor intent, visibility/read policy, tail/manual tracking, unread separator, first-unread lookup, author/day boundaries, selection/action state where shared. The generic LongListCore extracted from LongListWidget owns shared numeric geometry, materialization planning and anchor locks; Widgets and future Quick adapters measure/apply geometry without duplicating the algorithm. Shared semantic bookmark/request vocabulary must not depend on scrollbars. Do not force pixel-based abstractions common.
3. View reports actual eligible post visibility (including lower edge), focus/foreground, tail state and passive-restore status; common controller decides read advancement and server ack. Hidden/inactive/placeholder/partially visible/initial restore cannot produce false read state; Following and Attention share state, preserve manual mark-unread and replay reconciliation.
4. Preserve exact structural signals: layoutChanged only genuine unrepresentable identity remap; optimistic confirmation must keep stable row and anchor, not reset; gap requests coalesce through existing timeline service; bounded residency/cache and leases. No timer hacks.
5. Headless source/model/visibility simulation tests for sparse history, prepend/append, reconnect, local echo/confirm/retry, delete/edit/reaction, filters, seek to unloaded root, multi-window observations, thread unread and passive restore. Desktop manual test long text/image/video, fast scroll, anchor stability, tail, unread and memory/materialization budget; compare baseline.

### A7 — composer and post actions
1. Reuse existing DraftService, PendingPostService, PostCreateService and AttachmentUploadService for draft, reply/quote/edit, send/priority/poll, attachments, validation, retry/cancel and outgoing state. Keep a separate shared editor-state object only if it has a real independent lifetime and no appropriate existing owner. Use existing services and durable DraftStore; no second draft cache or second upload. Text widget/QTextCursor/IME, formatting toolbar, clipboard paste, key shortcuts, picker and drag are frontend. Represent text edits via semantic ranges or commands, define UTF-16/selection and Unicode semantics. Recording service may depend on Multimedia in optional target; UI handles microphone gesture and permission.
2. Extract shared actions for edit/delete/reaction/forward/copy permalink/save/mark unread/follow/poll/server actions; existing permissions, canonical SiteURL, exact account, native/permalink compatibility and async errors preserved. UI confirmation is presentation, not a bypass of core validation.
3. Reuse semantic markdown/link/mention/emoji and structured attachment parsing; split QTextDocument/color/font/theme/rendering into graphical support/Widgets as appropriate. Do not invent new Markdown parser in A unless unavoidable. Headless exposes original/semantic content, graphical frontends may render differently. Shared media metadata/transfer independent of Qite renderer.
4. Tests: draft restoration per conversation/account, switching while uploading, send/optimistic echo/retry, cancel/edit, quote/forward incl attachments, autocomplete/emoji ranking, permissions, voice limits, cache-aware save. Regression tests for formatting/clipboard/context menu stay desktop.

### A8 — remaining dialogs, collections, notifications and features
1. Extract channel discovery, create/edit channel, member/team/user/group lists, profile/custom status, search/pagination, emoji ranking and settings editing state into reusable controllers/models wherever currently coupled to dialogs. Reuse actual services, validate in shared layer; do not abstract a trivial dialog just for class symmetry.
2. Split notification decision/dedup/routing from tray, sound, DBus and taskbar. Use semantic notification target with account/session and user intent; background arrival must never raise desktop window. Platform adapters handle notifications, permissions, clipboard, URL handling and media. Separate incoming call state/commands from CallsWindow; provider can be optional; Android transport port is B6.
3. Separate optional ACP/MCP runtime from AgentThreadChatDialog; desktop feature behavior retained, Android support only after explicit feasibility. Windows updater/tray/seasonal snow remain desktop.
4. Inventory remaining Widgets includes and direct app references; any genuinely desktop-only logic stays in Widgets. Remove temporary adapters/aggregate target and dead paths introduced during A. Update affected subsystem docs in same PR, not only this plan.

### A9 — phase A completion gate
- Clean default desktop Qt5 and Qt6 builds/tests; desktop Qt install with no QML/Quick development modules, no QtQml/Quick dependency in resulting binaries, packaging and SDK smoke. Existing CI jobs and feature gates maintained. Manual regression matrix on Linux and Windows where available; document untested OS/features explicitly.
- Headless-only configuration finds no QtGui/Widgets/Qml/Quick for core + headless presentation, links real production implementation, starts/restores fake-server account, receives websocket events, navigates semantic destination, reads history and sends/observes echo without QApplication. Validate actual link/runtime dependency graph and include boundaries; tests have no display/environment workaround.
- Existing account/profile/view navigation, cache/paging, read state, incremental models, draft and notification behavior preserved. No duplicate live backends, state or persistent caches. Memory and scroll behavior no meaningful regression against A1 baseline; report actual measurement before claiming.
- Review all open exceptions; none may violate the headless or desktop-no-QML acceptance contract. Obtain maintainer desktop review before phase B. A9 marks architectural readiness, not Android release.

## Phase B — Android-only Qt Quick frontend

### B1 — build and device foundation
- Choose Qt6 Android toolchain/NDK/SDK via dependency lock after compatibility audit; maintainer-confirmed initial arm64-v8a primary ABI and API 28 baseline, subject to toolchain validation. Use existing AnyKeep Android build scripts as reference, not copy credentials or assumptions. Decide app/package ID, minimum/target SDK, release distribution/signing with maintainer before publication.
- Explicit Android/mobile target selected by Android toolchain; Qt Qml/Quick/Controls found only in mobile branch, reject unsupported Qt5 Android. QGuiApplication + shared runtime + qt_add_qml_module; no Widgets frontend, no desktop-only plugin/updater/X11/DBus dependencies. Mobile-only QML registrations in mobile C++; avoid QML types/macros in shared model.
- Minimal shell, logging, translations, theme, platform adapter, lifecycle and Android Back. CI build/debug APK and inspect dependency payload; no release publishing yet. Use actual device/emulator smoke as a separate gate. Keep desktop jobs unchanged.

### B2 — accounts, workspace and navigation
- Account setup, login/errors/credential persistence, reconnect and multi-account server/view selection using A models; Android secure storage/Keystore adapter if QtKeychain lacks suitable backend. No plaintext token fallback. App resume/process recreation restore semantic view/account/history without creating another Backend.
- Phone-first stack navigation: server/workspace selector, Channels/DM/Unread/Following/Attention, conversation/thread pages; no desktop splitter/tabs mandated. Back, deep link, notification open, search, tablet behavior later. Explicit page visibility and application state feed shared controller. UI design reviewed separately.

### B3 — virtualized timeline and basic messaging
- Generic QuickLongList wraps the shared A6 engine; choose ListView-compatible or custom lightweight viewport only after prototype proves single geometry ownership, sparse history, variable delegate height, prepend/anchor/seek/tail behavior. Reuse model/source adapter; no Flickable+Repeater of all posts, no duplicate history or fetching from delegate construction. Delegate recycling safe by identity. Report true viewport visibility; hidden/suspended app never acknowledges incidental reads.
- Text/markdown/links/mentions/emoji, reply/thread, editing/deletion, reactions, unread separator, outbox/delivery/retry, draft persistence, local/server history. Test scroll/read/seek semantics against desktop and shared fixture, including keyboard resizing and long messages. Optimize after profiling real device.

### B4 — attachments, media and composer
- Android SAF/content:// file picker, share intents, camera/photo, microphone permissions, async open/export via streams, temporary/cache ownership and cleanup. Do not assume content URI is filesystem path. No broad storage permissions when SAF sufficient. Shared upload/cache/resume; QML media rendering instead of Widgets Qite; voice record with same size/format policies. IME composition, selection, long press, clipboard, accessibility, large font, dark/light themes. Reuse AnyKeep adapter patterns where justified.

### B5 — mobile notifications and lifecycle
- Android notification channels, permission, pending intent with exact account + destination, notification dedup and launch routing. Separate foreground and background policies, network change/resume/resync, secure state persistence, process death and offline transitions. Android can suspend/kill the websocket process; do not promise continuous background delivery. Investigate actual Mattermost push configuration (server/provider limitations, FCM/self-hosted choices) and foreground service restrictions; no unnecessary wake locks, polling or permanent service. Document achievable delivery guarantees and product decision before release.
- Tests: notification permission denied, background foreground transition, process death, VPN/network loss, account switch, notification click, muted channel, unread accuracy, no duplicate connection or notification.

### B6 — feature parity and optional capabilities
- Add saved/drafts/search/recent mentions, category editing, membership and profile/status, polls, forwarding, full settings, emoji/custom server actions using common APIs. Track feature parity matrix; distinguish unsupported feature from bug.
- Calls: audit GStreamer/rtcd transport, Android audio focus/routes, mic/camera permissions, native dependency packaging and screen sharing. Separate provider/GUI; use explicit bundled plugin allowlist only after feasibility and security review. Desktop plugin SDK still supported; Android arbitrary native plugin installation not in scope. ACP/MCP, spellcheck, desktop-specific integrations optional/deferred unless agreed. Unsupported actions absent or clearly disabled. Basic messaging APK can be tested before calls parity; no silent claims of full parity.

### B7 — release readiness
- Real arm64 device plus emulator where feasible; cold/warm start, rotation/resume/kill, multi-account, login and TLS, long history memory/jank, attachment/voice permissions, background limits, upgrade retaining credentials and state; record OS/Qt/ABI and results.
- Review signed APK/AAB distribution choice, persistent signing key secret handling (PR debug key only), zipalign/signature, 16 KiB native alignment/page-size compatibility, Qt/native dependency inventory, size/stripping, exclude release QML tooling using standard deployment; validate platform/TLS/SQLite/image/media plugins. Check licenses, no secrets/debug user data in artifact. AnyKeep's CI and audits are references, not automatically correct for MatterLeast.
- Ensure clean desktop build/package/SDK/no-QML gate still passes. Final integration PR to master only after maintainer approval and green CI; keep Android publication/tag explicit. Document known unsupported features and tested devices.

## Working branch and review process
- All task implementation branches start from latest feat/android and all related PRs target feat/android, never master during integration. Plan document committed directly to integration branch by explicit request. No code changes in initial planning commit.
- Prefer one active dependent PR at a time; independent PRs only where clearly non-overlapping. Name branches android/aN-description or android/bN-description; state phase/acceptance tests, ownership, risks and non-goals in PR. Green required CI before merge; use meaningful squash merge as in AGENTS.md; no gratuitous history rewrite. [skip ci] only for non-build intermediate commits per AGENTS.md. Documentation-only initial commit does not imply tested code.
- Integrate master periodically using ordinary merge commits to feat/android, never rewrite shared history; record conflicts and rerun required CI. Unrelated fixes/releases continue on master and can be brought in by master merge. Urgent fix needed on both: normal master PR first if independent, avoid duplicating commits.
- Track status per work package here as pending/in progress/accepted, with PR link and verification only when useful. Update subsystem contracts with actual changes. At A9 review decide if a separate safe refactor merge to master is desirable; default per request is integration branch remains the target through B7, no merge into master without approval. No nightly/release packaging trigger change that publishes this branch.
- No production code or build changes for this documentation update; before each high-risk implementation, review its detailed plan. Do not conflate proposed class names, target names, SDK versions and UI design with approved final decisions.

## Open decisions before implementation milestones
- A1: exact CMake target names/source placement, QtGui support split, dependency closure and CI job strategy; preserve existing desktop packaging and ABI.
- A4/A6: sidebar model migration shape and timeline adapter details based on real source contracts; require design review before broad structural change.
- B1: Android ID, Qt/SDK/NDK/API/ABI, distribution/signing; B5 push and background requirements; B6 Calls/plugin/AI parity priority; B7 supported Android/device matrix.
- Product parity and phone/tablet layout need separate UX review. CLI is not being implemented.
