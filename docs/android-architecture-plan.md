# Android and frontend-independent architecture

Status: Phase A integrated into master in [#472](https://github.com/Ri0n/matterleast/pull/472), 12/12 CI jobs passed. Phase B starts from that merge. Desktop RSS/sanitizer and broader device acceptance remain outstanding.
Integration branch: `feat/android-quick` (merged into master in #498; subsequent work targets master). Baseline: master at `a415161508c3d70547f1746543ed5d63cb07b72a`.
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
Application-scoped composition root owns AccountManager, the frontend presentation coordinator, PluginManager or its shared runtime, options/config initialization, migrations and application services. Dependency direction and ownership are distinct:

- Backend is a reusable Mattermost protocol client, not a messenger controller. It accepts the endpoint and credentials, owns HTTP/WebSocket connection state, retry/backoff, event continuity verification, resynchronization and network request cancellation. It may use protocol data/cache contracts (including supplied Storage), but has no knowledge of Account, AccountManager, open conversations, unread ordering, presentation/navigation, graphics or multimedia decoding/playback. Media operations at this boundary transfer bytes. Recovering an event gap is Backend's responsibility; report recovery or failure to consumers.
- Account owns its stable local identity, configuration/credential access, observed connection state and user status, at most one Backend object, Storage, durable caches, conversation/read/draft/outbox models and account-scoped application services. It decides whether to connect and supplies credentials; it does not implement networking, retry timers or event recovery. Account composes and wires services to Backend, not the reverse. Account-scoped services/caches receive Account& where they need account context; prefer signals and Account-side command routing, with a current Backend getter for operations that need direct protocol access. Pure data or protocol caches need not depend on Account. Backend must neither manage nor clear these external services or retain them through compatibility getters.
- AccountManager owns the account catalog and coordinates profile admission, identity uniqueness and configuration. It requests connection/disconnection through Account and observes account state; it does not own connection algorithms, open chats or frontend state.
- An application-level frontend coordinator (working name PresentationManager) knows AccountManager and the concrete frontend. It owns the registry of open conversations across accounts, semantic navigation/view state, platform-specific presentation objects and graphical caches, including decoded avatars/media. Reuse NavigationUiController, ChannelPageHost and ViewNavigationSession where appropriate rather than creating parallel registries; introduce a shared interface or abstract base only for an actual shared desktop/Android contract. Account emits semantic events, never manipulates the frontend. Views may overlap; destination identity is account ID + channel ID + optional thread root ID, not a Backend pointer. Visible/read evidence flows from the frontend to account services, not via Backend queries about open chats.

Lifetime and cancellation: reconnect/resync preserves Account, Storage, models and frontend objects. Keep the existing Backend only while it is actively recovering or has recovered a consistent, usable protocol session (verified event replay or authoritative state reconciliation, not merely a reconnected WebSocket). Backend owns the retry/recovery policy and reports terminal failure when it gives up. On terminal recovery failure or explicit disconnect/profile suspension, Account releases Backend and its transport resources; preserve account identity, credentials and retained data for a later connection attempt. Explicit disconnect stops automatic recovery until a new connection intent is admitted. A later attempt constructs a new Backend. No fixed retry budget is mandated here. Stop and invalidate the old session, disconnect its scoped subscriptions and cancel outstanding callbacks before destroying it; do not create a second Backend while the first awaits deferred deletion. Prefer explicit ownership over QObject child enumeration. Use QObject receiver contexts for grouped Qt connections and transport cancellation/generation guards for callbacks, including already queued deliveries. Permanent account/model subscriptions survive session transitions. Explicit logout/account removal or a verified identity change may invalidate account data; coordinate presentation release before clearing referenced Storage. No UI object owns Backend. Account + semantic destination + session validity scope asynchronous work and actions. Preserve options formats, keyring scoping, view persistence and profile semantics. Concrete widget/delegate geometry application belongs to frontends; the generic long-list engine owns reusable numeric geometry, viewport intent and range planning, never a chat controller. See A6.

## Baseline audit

Inspected current master source tree, CMakeLists.txt, AGENTS.md, existing post-source/long-list/read-tracking/workspace docs, relevant headers and entrypoint. Full include/link inventory and runtime regression measurements are A1 deliverables, not assumed complete.
- CMake recursively globs almost all production cpp into matterleast-core OBJECT, links Widgets, Svg, qsourcehighlite, spellcheck and optional Qite; top-level Widgets discovery unconditional; old ANDROID branch references obsolete root files. Tests often link that mixed target. plugins and QSourceHighlite subdirectories unconditional. Qite target links Widgets + Multimedia; X11/DBus/native update paths need proper frontend/platform gating. Audit QtKeychain/QCA/miniz dependency lock and transitive targets, not just direct links.
- main.cpp MattermostApplication : QApplication mixes AccountManager/PluginManager/MigrationManager with tray/window/login flow, notification activation, restore and shutdown. AccountManager.cpp already owns retry/replay and network change detection; Linux netlink must be checked for Android rather than copied blindly.
- Backend and many services are already QObject-based. BackendUser stores QPixmap avatar; audit AvatarImage, emoji registry, BackendChannelDisplay, BackendFile, ServerUiService/ServerDialogsMap, presence monitor, storage/config and other dependencies. Avoid converting every QImage to bytes if a separate optional QtGui cache suffices, but core must not construct GUI objects.
- AccountListModel, WorkspaceTreeModel, ViewNavigationSession already exist, mostly QtCore; reuse. AppNavigationService references MainWindow; NavigationUiController and ChannelPageHost manage Widgets. MainWindow split cpp files still orchestrate application workflows.
- ChannelTree : QTreeWidget plus ChannelItem/TeamItem subclasses combines identity, sorting, hierarchy, selection, drag, realtime changes, unread and navigation. ChannelQuickList and the mobile Activity view share SidebarQueueSources. The terminal also reads the separate Attention rows from this source. ConversationsManager and FollowingModel are useful existing boundaries.
- AbstractPostSource/IndexedPostSource, ChannelPostSource/ThreadPostSource, FilteredPostSource and OutboxPostSource are a strong existing source contract. ChatLogWidget owns post-specific presentation, semantic viewport bookmarks, visibility-derived reads and navigation; LongListWidget owns desktop geometry. ChatArea controls composer, thread/channel commands, typing and state. PostWidget/PostStructuredContent and attachment/reaction widgets mix presentation and actions.
- OutgoingPostCreator inherits MessageTextEditWidget and mixes draft/quote/edit/poll/attachments/clipboard/picker behavior. PendingPostService, PostCreateService, DraftService and AttachmentUploadService already exist; reuse them.
- NotificationManager owns tray; AccountNotifications accepts a QWidget callback. UserActivityMonitor must separate OS input observation from presence policy. PluginManager provides QAction/menu and window overlay extensions as well as account-scoped Calls operations. Preserve desktop SDK and signing; separate shared plugin runtime from Widgets extensions.
- Existing AnyKeep examples: src/mobile/AGENTS.md, src/mobile/CMakeLists.txt, androidplatformservices.*, docs/android-build.md, Android build/signing/audit scripts. Reuse patterns for Android-only composition root, platform intents, explicit bundled plugin allowlist, packaging and model tests. Do not import AnyKeep's desktop QML dependency structure.

## Implementation status

| Package | Current state |
| --- | --- |
| A1 | Partial: QtCore model subset and CI accepted (#428); final target separation and full headless closure remain. |
| A2 | Implementation accepted (#430–437, revised Account ownership in #442); manual platform checks deferred to A9. |
| A3 | Active: avatar extraction and stable account-local data/services/source chains accepted (#438–443); server dialog correlation accepted (#444). Plugin runtime/desktop adapter split and removal of legacy Backend reset callback accepted (#445). Retained account emoji registry and account-owned semantic navigation accepted (#455). Encoded avatar residency, Widgets session independence, remaining platform boundaries and real headless linkage remain. |
| A4 | Implementation merged in #463, full desktop verification pending: QtCore team projection, account-owned drop transactions and incremental QTreeView-backed Channels tree; widget-era row subclasses and row-to-view shim removed; QtCore team, account-root and merged-conversation reconciliation implemented; account-scoped event source extracted; model owns occurrence indexes and activity updates; backend-aware semantic snapshot reconciliation and live presence moved out of widgets; duplicate category refresh callbacks removed; common account/session/profile subscriptions for Channels and queues; all three sidebar views now use the incremental QtCore tree model and shared queue projection policy; desktop drag/hover geometry isolated in the delegate; shared structural intent queue and thread/conversation activation; GM title hydration removed from paint; shared semantic user/status and category roles; explicit model-owned team creation and scoped queue row insertion; stale drop rejection; CI passed; complete performance comparison and desktop acceptance pending. |
| A5 | Server mirror routing and editor verification are recorded in [A5](android/a5-conversation-navigation.md#server-mirror-routing). Started: semantic navigation/presentation boundary accepted (#445); shared timeline composition, recovery and read dispatch accepted (#446; obsolete source parking removed in #458); stable read/outbox/repository bindings and explicit per-view team context accepted (#454); account-owned navigation accepted (#455); cached reaction presentation, mandatory Account context, persistent materialized views and offline navigation implemented in #458; cleanup CI and manual review pending. |
| A6 | Active: shared semantic read dispatch accepted (#446); generic QtCore height index, viewport ranges and anchor arithmetic accepted (#448). Logical state, demand and eviction planning accepted (#449); seek generation, sticky-end intent and persistent viewport lock state accepted (#450). Test suite consolidation accepted (#451). Shared sync/restore priority, geometry visibility, unread queries, sparse availability reconciliation and manual-unread gate accepted (#453). Keep per-view navigation/read coordination in the frontend until a concrete second consumer justifies shared state. Account-owned unread completion, stable service bindings and source replacement fixes accepted (#454); session-independent views merged in #458; retained idle thread sources and coalesced tail validation merged in #464 (CI and manual thread switching passed); broader desktop regression remains. |
| A7 | Started: direct account draft binding, shared quote/priority submission and explicit Backend-owned upload/mutation services accepted (#447); ranked emoji presentation bound to retained registry and missing-session send guard pending CI; editor lifetime separated in #458; shared upload batch and poll acknowledgement, immutable edit fallback and explicit poll dialog context implemented, CI pending; durable clipboard/voice file handoff implemented, ordinary local attachment drafts and restore implemented, CI pending; shared save/pin/reaction and forwarding actions implemented; startup managed-file cleanup implemented, CI and desktop acceptance pending. |
| A8 | Active: AccountNotifications decision and invitation state separated from desktop delivery, window urgency and sound; existing activity and incoming-call service boundaries retained; sparse public-channel directory and search moved from TeamChannelsListDialog into a shared source; paired user membership search and sequential member mutation extracted into existing services; member directory and role state extracted into a shared source; user/DM/GM discovery projection and creation rules extracted from the picker; shared channel name policy applied to creation and conversion; optional ACP/MCP thread session lifecycle extracted from the desktop dialog; central conversation activation decoupled from sidebar projection and category loading; DM/GM recent ordering refreshed on confirmed HTTP and realtime message activity. CI pending. |
| A9 | #458 and #468 merged; real headless runtime and local desktop source allocation verified in CI. [Final audit](android/a9-final-audit.md) identifies remaining retirement, internal API, dependency-gate and avatar-residency work; full desktop acceptance pending (#460). |
| B1–B7 | Android frontend implemented and usable; signed APK and bidirectional Calls tested. Remaining feature parity, cold push/device matrix and desktop acceptance are tracked in the linked plans. Integration into master proposed; combined-tree CI pending. |

## Phase A — frontend separation (no QML)

Each numbered work package is an independently reviewable PR or a sequence of small PRs with the same base branch. Do not force every package into one large PR. All packages keep desktop usable and tests green. A1-A3 establish seams; later extractions may be split/reordered only after recording dependency rationale.

### A1 — baseline and enforceable build boundaries
1. Inventory actual source ownership and direct/transitive Qt includes, link targets, generated moc/uic, global app access, platform APIs, resources and build flags. Map all mixed files/tests to planned owners; capture desktop CI baseline and a manual regression checklist.
2. Organize source directories around dependency boundaries and give each real target a small local CMakeLists.txt, composed with add_subdirectory(). Explicit source lists or local file(GLOB/GLOB_RECURSE CONFIGURE_DEPENDS) are both valid within a homogeneous target directory; avoid a recursive glob across different target trees, and do not maintain a central per-file ownership manifest. Introduce shared core/presentation/widgets targets incrementally; keep old integration test linkage via an explicitly temporary aggregate if necessary. Remove stale Android branch or mark unsupported until B1. Keep legacy desktop output/package/SDK identities.
3. Add a no-Widgets/no-QML compile/link guard for shared targets, with a QCoreApplication test executable that runs without DISPLAY/platform plugin. At first target the extracted subset; expand until full core and presentation are covered. Validate transitive imported target graph, actual binaries and public includes; do not confuse offscreen QApplication with headless. CMake configure of headless-only must not find Widgets/Qml/Quick. Desktop CI remains on existing Qt5/Qt6, with no QML dev modules installed in at least one clean job.
4. Keep dependency gates, generated options, feature macros and optional plugins consistent across targets. Resource init for shared data must work without desktop main. Add integration branch to appropriate push CI, keep PR CI, do not publish nightlies/releases from this branch.

### A2 — application lifecycle, accounts, credentials and activity
1. Extract application startup/restoration/shutdown orchestration from main.cpp, preserve migration order and Config/MLOptions policy. Account handles credential retrieval, login intent and observed authentication-required state; Backend performs authentication, connection/retry and protocol recovery. LoginDialog collects fields and displays state. No modal callback in shared flow.
2. Preserve asynchronous profile suspension, shared accounts between views, reconnect/resync, teardown ordering, credentials and cancellation. Abstract platform credential access only if required; default never stores plaintext tokens. Separate settings data/schema and editing/validation from desktop settings UI.
3. Separate presence/activity policy from OS idle/event sources; preserve desktop X11/Windows behavior and provide deterministic fake/headless activity. Define application active/foreground and explicit visibility input for future Android.
4. Tests: no saved account, restored multi-account with mixed failure, login failure/cancel, exclusive profile switch, overlapping views, disconnect/logout while reconnect or callback pending, network change, shutdown with in-flight requests; verify no hidden window needed.

### A3 — backend and platform dependency cleanup

Plugin menu descriptors, invocation and activation are separated from the desktop QAction/overlay adapter in #445. Backend no longer reaches into PluginManager on retirement. Existing plugin ABI remains; the internal desktop compatibility declarations and final target split still need cleanup.

0. Correct the ownership/dependency boundary above before further widget extraction: remove Backend's application-service constructor parameters, compatibility getters and external service teardown; relocate retry/replay recovery from Account/AccountManager to Backend; remove open-timeline and UI state from the account/transport boundary; give session subscriptions and callbacks a bounded cancellation scope. Verify standalone Backend use and single-object ownership, including cancellation/reentrancy and reconnect with retained data.
1. Resolve BackendUser QPixmap and similar avatar/image/emoji data dependencies: store semantic identity/cache data in core; decode/rasterize in graphical support, preserve lazy fetching, cache and notification granularity. Remove direct QWidget/QApplication/QDesktopServices/dialog creation and theme dependencies from services; server OpenDialog events become data + validated action APIs.
2. Separate generic attachment transfer/cache/save/export orchestration from file picker, clipboard, external viewer, URL launch and desktop-specific path choice. Use explicit cancellation, errors and safe account scope. Keep attachment cache reuse and streaming semantics.
3. Extract application-wide non-UI plugin lifecycle and Calls event/state/accessors from Widgets menu/overlay handling. Existing PluginApi interface headers, CMake exports, signatures and desktop ABI must remain compatible; UI extensions adapt existing API rather than polluting common runtime. Optional unsupported features report capability unavailable. Headless core can run without native plugins, Multimedia, AI, X11, DBus.
4. Tests: real core authentication/network/cache/emoji metadata/attachments under QCoreApplication, fake platform adapters, plugin disabled/enabled integration and existing SDK package smoke at milestone (not every PR).

### A4 — sidebar model and actions (high-risk milestone)

[Activity ordering](android/a4-sidebar.md#activity-ordering) stays in the shared
queue projection. Quick and desktop share twelve independently editable
priorities. Show first controls grouping across a single divider.
The shared settings form also orders checked categories first and defers
priority reordering until the numeric edit finishes. The Qt 6 desktop and headless checks cover ordering and staged
settings. Android device verification remains open.

[Restart and reconnect](android/a4-sidebar.md#restart-and-reconnect) reuse account storage and the incremental tree on both frontends. A cold login can project the previous sidebar immediately after identity verification. The server still confirms membership and supplies the current read cursors. Loopback and Quick smoke coverage added. Physical-device startup and reconnect verification remain open.

[Scoped read updates](android/a4-sidebar.md) reuse the shared activity roles for ordinary channel reads in Quick. Category ordering still belongs to ConversationsManager. Isolated scheduler and proxy checks passed. Full application CI and device checks of recent sorting and direct-list updates remain pending.

1. Introduce a real hierarchical QAbstractItemModel (working name ConversationTreeModel) for current active view, with stable semantic account/team/category/channel identity and incremental row insert/move/remove/dataChanged. Reuse ConversationsManager, existing sorting policies, WorkspaceLayout and FollowingModel. Distinguish semantic identity from QModelIndex and presentation occurrences; do not conflate same IDs across accounts. No model reset/recreation for ordinary changes, no periodic rebuild.
2. Preserve one-visible-account tree exactly; multiple visible accounts group team/category channels by account, merge DM/GM by existing sort policy, preserve preferences, category manual ordering, favorites, mute, unread, filters, team context, virtual destinations and DnD operations. Data roles include IDs, kind, display name, unread/attention counts, status, avatar/emoji reference, category flags and action availability; theme color/icon drawing stays outside.
3. Move server/category/channel/search commands and validations out of item widgets. Desktop QTreeView and delegates consume common model; preserve expansion/selection, tooltips, hover, right/middle click, drag auto-scroll and no accidental open. Keep a temporary adapter only if bounded to a documented removal PR, not a second live tree.
4. Extract shared Following/Attention/Unread queue projections and saved/drafts/recent mentions/search list data with existing ordering and selection-retention rules; reuse per-account subscriptions; no independent read counters.
5. Test with QAbstractItemModelTester where baseline allows, persistent indexes, duplicate remote IDs on separate servers, multi-account view transition, unread/mute/filter/order changes, selected-row removal, moves, drag policy. Compare desktop before/after including memory and event volume for large sidebars. Do not merge this milestone without manual desktop review.

### A5 — navigation and conversation ownership

The semantic navigation/presentation boundary was accepted in #445; the existing Account, PostSource, FollowingModel and ConversationsManager now handle shared source and read operations; full session-independent presentation remains outstanding.

1. Retain ViewNavigationSession and semantic destinations (account/channel/thread, saved/drafts/search etc.). Consolidate cross-account open-conversation tracking, view persistence and presentation routing in the frontend coordinator, reusing MainWindow, NavigationUiController and ChannelPageHost responsibilities rather than adding duplicate managers. Separate account-scoped protocol/destination resolution from frontend navigation dispatch. Shared navigation commands are semantic; desktop tabs, splitters, reparenting, detached windows, pin layouts and platform Back gestures stay in frontend. Persist existing stable tab IDs/history/bookmarks with no format changes unless justified.
2. Extract remaining conversation state from ChatArea into existing Account, PostSource and service owners first: exact account + channel/thread context, subscriptions, permissions, typing and action availability. Add a per-view state object only if it has a real independent lifetime and no suitable existing owner. View lifetime != backend lifetime. Avoid duplicate network loads on tab/phone page recreation. Keep passive restore vs active navigation distinct.
3. Tests: pinned tabs, per-view history, cross-account permalink/notification, back/forward, detached/docked thread, repeated Following activation, cancellation of late requests, logout while page alive. No new widgets or layout changes.

### A6 — timeline, viewport semantics and read tracking (high-risk milestone)
1. Preserve AbstractPostSource / IndexedPostSource contract and current Channel/Thread -> Filtered -> Outbox chain; do not create second authoritative post list. Introduce a reusable QAbstractListModel adapter/projector exposing identity, availability, pending/error/delivery, semantic row data and exact source transitions. Desktop can consume the same source contract with LongListWidget; do not replace LongListWidget by QListView merely for uniformity. Avoid materializing entire histories or one QObject per unloaded row. Map gaps and synthetic rows explicitly, never invent read evidence or fetch in data().
2. Move non-geometry semantics from ChatLogWidget/PostListWidget: semantic seek/anchor intent, visibility/read policy, tail/manual tracking, unread separator, first-unread lookup, author/day boundaries, selection/action state where shared. The generic LongListCore extracted from LongListWidget owns shared numeric geometry, materialization planning and anchor locks; Widgets and future Quick adapters measure/apply geometry without duplicating the algorithm. Shared semantic bookmark/request vocabulary must not depend on scrollbars. Do not force pixel-based abstractions common.
3. View reports actual eligible post visibility (including lower edge), focus/foreground, tail state and passive-restore status; common controller decides read advancement and server ack. Hidden/inactive/placeholder/partially visible/initial restore cannot produce false read state; Following and Attention share state, preserve manual mark-unread and replay reconciliation.
4. Preserve exact structural signals: layoutChanged only genuine unrepresentable identity remap; optimistic confirmation must keep stable row and anchor, not reset; gap requests coalesce through existing timeline service; bounded residency/cache and leases. No timer hacks.
5. Headless source/model/visibility simulation tests for sparse history, prepend/append, reconnect, local echo/confirm/retry, delete/edit/reaction, filters, seek to unloaded root, multi-window observations, thread unread and passive restore. Desktop manual test long text/image/video, fast scroll, anchor stability, tail, unread and memory/materialization budget; compare baseline.

### A7 — composer and post actions

Quick passes the active root ID to the shared mention provider. See the
[A7 verification notes](android/a7-composer-post-actions.md).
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

The remaining implementation sequence and acceptance evidence are maintained in [A9 final audit](android/a9-final-audit.md). A9.1 retirement participation, A9.2 graphical API split, A9.3 build/test ownership and gates, A9.4 avatar residency, A9.5 #462 post ownership, then A9.6 desktop acceptance (#460). Do not mark phase A complete until the applicable gates pass.
- Clean default desktop Qt5 and Qt6 builds/tests; desktop Qt install with no QML/Quick development modules, no QtQml/Quick dependency in resulting binaries, packaging and SDK smoke. Existing CI jobs and feature gates maintained. Manual regression matrix on Linux and Windows where available; document untested OS/features explicitly.
- Headless-only configuration finds no QtGui/Widgets/Qml/Quick for core + headless presentation, links real production implementation, starts/restores fake-server account, receives websocket events, navigates semantic destination, reads history and sends/observes echo without QApplication. Validate actual link/runtime dependency graph and include boundaries; tests have no display/environment workaround.
- Existing account/profile/view navigation, cache/paging, read state, incremental models, draft and notification behavior preserved. No duplicate live backends, state or persistent caches. Memory and scroll behavior no meaningful regression against A1 baseline; report actual measurement before claiming.
- Review all open exceptions; none may violate the headless or desktop-no-QML acceptance contract. Obtain maintainer desktop review before phase B. A9 marks architectural readiness, not Android release.

## Phase B — Android-only Qt Quick frontend

### B1 — build and device foundation
- Initial implementation: [B1 foundation](android/b1-quick-foundation.md). Classic incoming/outgoing bubbles are the chosen mobile message presentation; desktop unchanged.
- Choose Qt6 Android toolchain/NDK/SDK via dependency lock after compatibility audit; maintainer-confirmed initial arm64-v8a primary ABI and API 28 baseline, subject to toolchain validation. Use existing AnyKeep Android build scripts as reference, not copy credentials or assumptions. Decide app/package ID, minimum/target SDK, release distribution/signing with maintainer before publication.
- Explicit Android/mobile target selected by Android toolchain; Qt Qml/Quick/Controls found only in mobile branch, reject unsupported Qt5 Android. QGuiApplication + shared runtime + qt_add_qml_module; no Widgets frontend, no desktop-only plugin/updater/X11/DBus dependencies. Mobile-only QML registrations in mobile C++; avoid QML types/macros in shared model.
- Minimal shell, logging, translations, theme, platform adapter, lifecycle and Android Back. CI build/debug APK and inspect dependency payload; no release publishing yet. Use actual device/emulator smoke as a separate gate. Keep desktop jobs unchanged.

### B2 — accounts, workspace and navigation
- [Unverified account retries](android/b2-basic-text-client.md#unverified-account-retries) use a single persisted configuration per local account. Keep submitted secrets in the visible form only. Both sign-in paths select the account through AccountManager after success. Quick smoke covers retry, endpoint replacement, dismissal and removal. Device checks remain pending.
- Initial text-client slice accepted in #473, with green CI and maintainer device review; see [basic text client](android/b2-basic-text-client.md). B2/B3 parity remains in progress.
- Account setup, login/errors/credential persistence, reconnect and multi-account server/view selection using A models; Android secure storage/Keystore adapter if QtKeychain lacks suitable backend. No plaintext token fallback. App resume/process recreation restore semantic view/account/history without creating another Backend.
- The [sidebar header](android/b2-basic-text-client.md#sidebar-header) keeps the menu and search on both Channels and Activity. Activity filters the projected queue locally. Only Channels owns team selection and directory search.
- MobileController restores the [last explicit Channels team](android/b2-basic-text-client.md#sidebar-startup) for the active view. The first user press stops late restoration without affecting parallel logins. AccountManager retains profile admission and connection ownership. The shared account can now publish an identity-matched sidebar before authentication without granting membership. Quick restart coverage passed before the shared startup change. Device verification remains pending.
- [Activity filters](unread-mode.md#activity-tab-issue-277) persist on mobile using the desktop preference keys. The controller restores them before the first badge count.
- The [thread header link](android/b3-quick-long-list.md#retained-channel-on-thread-navigation) opens the root in its parent channel using the shared account navigation service. Back and history swipes retain their existing behavior.
- Phone-first navigation: retain the semantic workspace (sidebar, conversation/thread and collection loaders) as the root item of an application-level Quick StackView. Longer-lived editing forms are ordinary safe-area pages above it, with their own toolbar, scroll body and fixed footer; short context menus and confirmations remain BackLayer popups. Back first dismisses IME, then a popup, then a detail page, then semantic workspace history. Do not recreate the workspace or change shared destination identity when opening a form; suppress hidden workspace read evidence and IME resize. Channel properties, group conversion and channel creation are the first consumers (#577); remaining settings, profile and member forms are follow-up. Short own-status selection remains a separate safe-area dialog with one-tap presets. See B6 for scope and verification.

### B3 — virtualized timeline and basic messaging
- Generic QuickLongList wraps the shared A6 engine; choose ListView-compatible or custom lightweight viewport only after prototype proves single geometry ownership, sparse history, variable delegate height, prepend/anchor/seek/tail behavior. Reuse model/source adapter; no Flickable+Repeater of all posts, no duplicate history or fetching from delegate construction. Delegate recycling safe by identity. Report true viewport visibility; hidden/suspended app never acknowledges incidental reads.
- Text/markdown/links/mentions/emoji, reply/thread, editing/deletion, reactions, unread separator, outbox/delivery/retry, draft persistence, local/server history. Test scroll/read/seek semantics against desktop and shared fixture, including keyboard resizing and long messages. Optimize after profiling real device.
- [Stationary read observation](android/b3-quick-long-list.md#stationary-read-observation) coalesces model updates without restarting the 120 ms timer. Quick smoke and timeline tests passed. Physical Android verification is pending.
- A [fully visible thread](android/b3-quick-long-list.md#stationary-read-observation) can return to sticky bottom after root navigation. Activity reuses the account's individual root reads when choosing the next destination.
- The [unread arrow](read-tracking/scroll-and-resume.md#shared-unread-edge-shortcut) can jump past a tall target on a second press without synthesizing read progress.

### B4 — attachments, media and composer
- Incoming media slice: shared Justified Layout (#475), mobile mixed image/video tiles, swipe gallery and Qt Multimedia transport adapted from AnyKeep. Video is downloaded to a private page-owned temporary file; progressive playback, other file actions, outgoing attachments and device validation remain pending.
- Android SAF/content:// file picker, share intents, camera/photo, microphone permissions, async open/export via streams, temporary/cache ownership and cleanup. Do not assume content URI is filesystem path. No broad storage permissions when SAF sufficient. Shared upload/cache/resume; QML media rendering instead of Widgets Qite; voice record with same size/format policies. IME composition, selection, long press, clipboard, accessibility, large font, dark/light themes. Reuse AnyKeep adapter patterns where justified.

### B5 — mobile notifications and lifecycle
- Android notification channels, permission, pending intent with exact account + destination, notification dedup and launch routing. Separate foreground and background policies, network change/resume/resync, secure state persistence, process death and offline transitions. Android can suspend/kill the websocket process; do not promise continuous background delivery. Investigate actual Mattermost push configuration (server/provider limitations, FCM/self-hosted choices) and foreground service restrictions; no unnecessary wake locks, polling or permanent service. Document achievable delivery guarantees and product decision before release.
- Tests: notification permission denied, background foreground transition, process death, VPN/network loss, account switch, notification click, muted channel, unread accuracy, no duplicate connection or notification.

### B6 — feature parity and optional capabilities
- Quick keeps the original built-in header shades even when Widgets uses the window brush for document tabs. Both resolve saved colors through the [shared catalog](color-schemes.md). See [B6 settings](android/b6-feature-parity.md#settings-and-touch-sidebar-reordering).
- Add saved/drafts/search/recent mentions, category editing, membership and profile/status, polls, forwarding, full settings, emoji/custom server actions using common APIs. Track feature parity matrix; distinguish unsupported feature from bug.
- Calls: audit GStreamer/rtcd transport, Android audio focus/routes, mic/camera permissions, native dependency packaging and screen sharing. Separate provider/GUI; use explicit bundled plugin allowlist only after feasibility and security review. Desktop plugin SDK still supported; Android arbitrary native plugin installation not in scope. ACP/MCP, spellcheck, desktop-specific integrations optional/deferred unless agreed. Unsupported actions absent or clearly disabled. Basic messaging APK can be tested before calls parity; no silent claims of full parity.

### B7 — release readiness

The ARM64 image shares QCA archives with AnyKeep. The Android SDK pin is
independent of the desktop release archives. MatterLeast imports only
qca-android and checks the application link map for accidental inclusion
of qca-ossl, qca-cyrus-sasl and libsasl2. Qt still supplies TLS.

The experimental static SDK builds PIC archives for the Android target and uses the matching Linux Qt tools. Keep the stock release kit available until the single-DSO app passes packaging and device tests. Core must initialize the JVM before Quick, Multimedia and the Android plugins. The SDK generator renames each known JNI hook and rejects unreviewed registrations. Verify the stripped application exports, system-only ELF imports and linker map before APK assembly. The Java launch metadata must select the ABI and load the application without referring to old Qt DSOs. With static Qt, global constructors run before the single JNI entry point. The bundled QtKeychain 0.17 patch uses Android's public Cipher mode constants instead of querying Java during library load. Recheck this patch on dependency upgrades.

Both signed APK variants run the same API 35 emulator check. It force-stops and launches the app twice, waits for non-blank content away from system bars and verifies activity focus. Inspect the captured frames if startup fails. Changes to the static workflow also run on master to seed the SDK cache for subsequent PRs. A cache miss still builds the SDK from source. Check TLS, account storage, file pickers, playback, recording and Calls on Android before switching releases.
- Real arm64 device plus emulator where feasible; cold/warm start, rotation/resume/kill, multi-account, login and TLS, long history memory/jank, attachment/voice permissions, background limits, upgrade retaining credentials and state; record OS/Qt/ABI and results.
- Review signed APK/AAB distribution choice, persistent signing key secret handling (PR debug key only), zipalign/signature, 16 KiB native alignment/page-size compatibility, Qt/native dependency inventory, size/stripping, exclude release QML tooling using standard deployment; validate platform/TLS/SQLite/image/media plugins. Check licenses, no secrets/debug user data in artifact. AnyKeep's CI and audits are references, not automatically correct for MatterLeast.
- Ensure clean desktop build/package/SDK/no-QML gate still passes. Final integration PR to master only after maintainer approval and green CI; keep Android publication/tag explicit. Document known unsupported features and tested devices.

## Working branch and review process
- All task implementation branches start from latest feat/android-quick and all related PRs target feat/android-quick, never master during integration. Plan document committed directly to integration branch by explicit request. No code changes in initial planning commit.
- Prefer one active dependent PR at a time; independent PRs only where clearly non-overlapping. Name branches android/aN-description or android/bN-description; state phase/acceptance tests, ownership, risks and non-goals in PR. Green required CI before merge; use meaningful squash merge as in AGENTS.md; no gratuitous history rewrite. [skip ci] only for non-build intermediate commits per AGENTS.md. Documentation-only initial commit does not imply tested code.
- Integrate master periodically using ordinary merge commits to feat/android-quick, never rewrite shared history; record conflicts and rerun required CI. Unrelated fixes/releases continue on master and can be brought in by master merge. Urgent fix needed on both: normal master PR first if independent, avoid duplicating commits.
- Track status per work package here as pending/in progress/accepted, with PR link and verification only when useful. Update subsystem contracts with actual changes. At A9 review decide if a separate safe refactor merge to master is desirable; default per request is integration branch remains the target through B7, no merge into master without approval. No nightly/release packaging trigger change that publishes this branch.
- No production code or build changes for this documentation update; before each high-risk implementation, review its detailed plan. Do not conflate proposed class names, target names, SDK versions and UI design with approved final decisions.

## Open decisions before implementation milestones
- A1: exact CMake target names/source placement, QtGui support split, dependency closure and CI job strategy; preserve existing desktop packaging and ABI.
- A4/A6: sidebar model migration shape and timeline adapter details based on real source contracts; require design review before broad structural change.
- B1: Android ID, Qt/SDK/NDK/API/ABI, distribution/signing; B5 push and background requirements; B6 Calls/plugin/AI parity priority; B7 supported Android/device matrix.
- Product parity and phone/tablet layout need separate UX review. CLI is not being implemented.

### A9 ownership and recovery (#458)

- Account owns Storage, drafts/outbox, navigation, following, conversation and attachment services and the emoji registry. Backend publishes protocol events; it no longer constructs, receives or exposes retained application services. PostRepository owns admission, cache causality, demand-driven history polling and replay-gap validation. Built-in emoji presentation data is shared; custom emoji metadata is account-scoped and its resolver is session-scoped.
- Conversation identity is Account + channel + optional thread root. Channel/tree/queue/collection/post presentations consume retained account models. Suspension preserves materialized channel/thread widgets, pinned and other collections, editor state and the existing frontend-owned source chain. Frontend destruction releases its source; no parked timelines or Account-to-view destination subscriptions. Inactive thread tabs remain semantic destinations. Logout/expiry and membership revocation invalidate dependent views before their data. Cached navigation and drafts are usable offline; network-only directories/pickers/forwarding close on retirement. User profiles can rebind to the replacement session.
- A verified event gap triggers bounded in-place catalog recovery, with replacement as fallback. Catalog and CRT/category/preference snapshots must be valid and current before application; failures preserve prior snapshots. Leased or later acquired cached post bodies are validated lazily, not by scanning all cold history. HTTP fallback polls open histories and less frequently refreshes closed-channel activity.
- Existing plugin ABI remains unchanged. Session-scoped MCP and dialog callbacks reject retired sessions. Tests use real Account composition, including a common single-account RAII fixture; protocol-only tests remain independent of the frontend. Tests of obsolete source parking and overlapping ephemeral dispatch assertions have been removed/replaced.
- Verification: all CI jobs passed on 402e16f before cleanup. The cleanup revision requires fresh full CI. Manual desktop acceptance, complete headless dependency closure, sidebar model extraction, and remaining platform/UI boundaries are still open. Phase B has not started.

### B2/B3 continuation after media viewer integration

Initial text client #473 and read observation #474 are merged, as is the first media viewer. Next work package implements transport-suspension retention, semantic channel viewport bookmarks and partial read checkpoints using existing services. See [B3 details](android/b3-quick-long-list.md). No device acceptance claimed for the new package; complete B2/B3, B4 upload/composer, B5 notification feasibility and B6 parity remain open.

## PR #477 continuation — current implementation checkpoint

- B3: QtCore VirtualListModel and generic QuickLongList extracted; compared against desktop resident retention and exact sticky-end invariants, added shared eviction planning, one-batch height measurement and stale delegate revision fencing. Tests added; complete persistent seek lock parity, device timing/performance and physical visibility confirmation are not yet accepted.
- B2/B4: merged account views, collections including pinned messages, thread subscription, rich composer, reactions, voice and ordinary attachments, structured quote/permalink cards are implemented in the branch. Authenticated device acceptance and remaining channel/user administration, inline attachments and structured post actions are outstanding.
- B5: suspend checkpoint and foreground gating implemented using existing runtime; no native notification delivery or background push yet. Notification feasibility and process-death acceptance remain separate gates.
- Latest full green before these changes: 950bbbd9. The later structured preview build had a missing const Storage lookup; corrected in e5020b40. New commits require CI and device review. See detailed B2/B3/B5 notes; do not treat implementation status as release acceptance.

### Channel discovery and administration continuation

- Quick now uses PublicChannelDirectory and ChannelMemberDirectory through one bounded MobileDirectoryModel; directory extension retains the old viewport rather than live-tail intent. UserDiscovery provides DM/GM search, participant matching, exact existing-chat opening and creation, and classified member invitations; shared sequential batch and permission resolution are reused. Explicit success/failure callbacks for join/create/leave also benefit the existing backend API. Account-qualified team/account selection is required in merged Views.
- Channel properties are one read-only/editable page (display name, plain-text topic and purpose), with editing gated by effective server roles. Favorites and confirmed leave are separate menu actions. Session/navigation/request generations prevent delayed completion from completing a newer page action. Permission and membership remain server-owned.
- Added Quick adapter integration cases to the existing loopback member-server tests for partial invitation failure/retry and denied join/create. Android APK and Quick smoke succeeded on 47df03db, Quick smoke on 9ed1cf23. Full desktop CI and new channel action revision still require verification; authenticated device acceptance is not claimed.
- Remaining: richer channel/category administration (team join, custom categories, conversion/removal, user details), inline/embedded attachments, notification transport feasibility, Calls, complete LongList seek parity and final device/performance audit.

### Inline attachments and foreground notification continuation

- Shared Markdown file-path recognition, parsed inline image projection and local draft marker insertion/preview implemented. Authorized images render at their Markdown location, gallery keeps original media indices and no duplicate bottom tile. Local preview uses current draft ordinal/path/context and existing bounded raster decoder. Qt fragment formatting around complex tables/quotes and real-device memory/IME acceptance remain open.
- Quick now composes the common AccountNotifications policy, with foreground banner delivery and exact session/view target validation. Background/push and native permission/delivery are not implemented; no persistent background service added.
- Last verified full CI: ee630b35 (all jobs passed). Android APK and Quick smoke passed a681a988; Quick smoke passed f4b90f0e. New notification revision still requires CI and authenticated device acceptance.

### Semantic viewport lock continuation

- Quick retains explicit bookmark/permalink placement through subsequent reflow, resize and structural geometry changes after initial read-gate release. User scrolling, explicit unread/latest navigation and source teardown release the lock. Regression test added; full random-thumb seek generation parity and device timing acceptance remain open. CI pending.

- Channels page polish: global search, new conversation and public channel directory now use the shared header hamburger instead of three full-width buttons. No backend or navigation ownership changes; Quick smoke extended. CI/device review pending.

- Composer visual parity: reuse the original desktop SVGs for attach, emoji, microphone and Markdown controls; use a shared flat Quick action style without idle square backgrounds. No desktop changes, no new graphics assets. CI/device visual check pending.

- Composer formatting toolbar follows editor active focus and actual software keyboard visibility; hidden otherwise. The redundant Aa button stays removed. Preview remains opt-in and the toolbar retains horizontal scrolling on narrow screens. Offscreen smoke simulates keyboard visibility and checks real editor focus; native IME acceptance pending.

### B6 profile continuation

- Quick profile presentation reads the retained account Storage, reuses UserProfileService for profile/presence demand, existing account avatar and emoji registry, and BackendOwnStatus for confirmed availability changes. Open from message avatars or the selected account's Channels menu; close on account/session change and fence writes by account, session, user and dialog request. Offline cached profiles are read-only. No new profile cache or REST implementation. Remaining: custom status editor/history, profile DM action and remaining entry points, device acceptance. Smoke covers retained account-qualified lookup; CI pending.

- Custom status editor added in the same profile popup: common emoji picker, 100-character text, standard durations, existing explicit expiry preservation, clear semantics via BackendOwnStatus. No optimistic local writes; server completion is request-fenced. New explicit date/time selection, presets/recent history and authenticated device tests remain pending. Profile demand now chains presence fetch after lazy user resolution (the common status service skips unknown users).

- Profile continuation: explicit local date/time validated and converted to UTC, Mattermost-compatible suggestions and server-owned recent statuses (retrieve/remove using existing Backend APIs), no local recent history. DM opens an existing retained channel or uses the shared direct-channel creation path; account/session/navigation/request fence prevents navigation after dismissal. Smoke tests invalid/past/future custom expiry. CI and authenticated device verification pending; profile entry points from member/DM header still outstanding.

- User profile entry points now include the direct conversation header and member-directory rows as well as message avatars and My profile. Member directory closes before opening the account-scoped popup. Explicit expiry retains the exact existing wire timestamp when unchanged; dismissal cancels pending DM navigation at the start of the hide transition. Device/CI checks pending.

### B6 category administration

- Long-press team/category/channel sidebar rows opens account-qualified category administration. Reuse ConversationsManager for create/rename/delete/mute/mark-read and moving channels (including explicit team selection for merged DMs). Delete/read require confirmation; result callbacks are fenced by account/session/view and popup request. No additional category storage or REST. Category order/sorting controls and team join remain pending; CI/device acceptance pending.

### B6 structured messages

- Extract existing desktop attachment Markdown and mm_blocks text fallback into a shared QtCore projection. Quick uses it in conversation and collection cards with the existing sanitized renderer; no remote image auto-load. Simple button actions use only validated current authoritative post IDs and advertised button action IDs via existing Backend::sendPostAction; no arbitrary integration URL execution. Poll attachments remain read-only fallback until dedicated metadata/permission support; server-requested interactive dialogs and select actions are not yet supported. CI/device review pending.

- Category sorting and relative category order controls added. Switching to manual sorting uses the shared sidebarManualOrder policy so hidden/capped memberships are preserved; built-in Direct Messages disallows manual mode as on desktop. Structured-card projection smoke covers valid button versus select and path-like IDs. CI pending.

- Team join entry added to Channels hamburger. Shared Backend team directory now reports failed fetch/join and only retrieves the new team after a confirmed successful join (desktop callers remain source-compatible). Quick selects an explicit connected account in merged Views, filters already joined/deleted/non-open teams and waits for server confirmation. The inherited directory request is limited to its first 200 teams; full pagination and authenticated device acceptance remain pending.

- Matterpoll: render real BackendPoll title/options/results in Quick (including read-only collections), not duplicate props attachments. Open an explicit vote popup with server metadata and confirmed vote action + metadata refresh; action must match an existing current poll voting option, not a generic management ID. Backend metadata/action completion is now available to both frontends and preserves trigger routing. Poll management/add option/create and server dialogs remain pending. CI/device acceptance pending.

- Poll creation added to the chat hamburger, with question/options/anonymous/progress/add-option/max-vote settings. Reuse PostCreateService::submitPoll (correlated realtime acknowledgement, no independent command implementation); retain existing draft, enforce empty draft and explicit DM team context. Closing the editor cannot undo a submitted server mutation. Poll management and interactive dialogs remain pending; CI/device acceptance pending.

- Server-requested interactive dialog support uses ServerUiService trigger routing, a single account/session/current-channel token and shared desktop/core field validation and request envelope. Quick supports text/textarea, bool, static single/multiple selection, radio-style choice, dates/datetime and empty confirmation dialogs; unsupported dynamic sources prevent submission. Backend sends through its existing authenticated actions/dialogs/submit path, confirms HTTP/errors without logging payload. Cancel notification honored; navigation/suspend/session change invalidates the token. Ephemeral server messages are displayed transiently, not stored. CI/device acceptance pending; poll management remains to wire.

- GM-to-private-channel conversion uses the existing common-team request and Backend conversion, preserving the live channel object/history via canonical reconciliation. Matterpoll management/add-option actions are admitted only when advertised and allowed by server metadata; end/delete prompt for confirmation, server dialogs route through the new adapter. Smoke covers poll option permission projection and common dialog validation. CI/device acceptance pending. Team/DM hide-removal, advanced settings, native notifications, Calls and final list/device audit still remain.

- B6 audit: ephemeral messages now require exact account/channel/root identity before displaying a transient status. Ignore account-wide fallback in unrelated chats. Popup requests invalidate at hide start; synchronous validation results are accepted during opening. Team join completion rejects retired transport. Detailed feature matrix updated in B6. Current full CI and device acceptance remain outstanding.

- #479 audit fixes: share semantic category reorder transaction/completion, common category restrictions/defaults, custom status presets/dedup/expiry, scoped profile observation, opaque origin for server trigger correlation, destination-scoped timed notices, per-post action admission and separate poll action/metadata results. Shared dialog initial values and normalization, popup opening/closing lifetime guards. Add regression tests for shared policies and scoped trigger/profile lifetime. Latest CI and authenticated UI acceptance pending; broader MobileController decomposition remains a follow-up.

- B3 random thumb seek slice in #479: shared core seek target/range/generation/centering, bounded exact-range demand with supersession, and read/measurement gates. Added delayed source and generic adapter tests. Release-time gesture chosen to avoid request storms; physical device and compatibility earlier-boundary loading still open. Qt5 category regression test adjusted separately.

- Android message footer refinement: common thread/reaction flow, shared desktop balloon/smiley SVGs, empty flat actions, same rounded count tiles, bottom-aligned tappable timestamp using shared full timestamp presentation. Transparent Unicode reaction raster workaround; native device visual verification pending.

- Centralized Android Back handling: main-window key event filter consumes Key_Back/Escape before focus/shortcut dispatch, IME-first priority, presentation-only layer stack for all Quick popups/menus/dialogs/nested ComboBox popups and native file dialog visibility, internal popup substeps, mutation guard, then ordinary controller navigation. Legacy window close fallback is routed through the same policy; Only a genuine root Back on Qt 6.12+ may use the platform's standard moveTaskToBack; older Qt root Back is consumed to prevent exit. Device gesture/IME and platform native dialog behavior still need acceptance.

- Android chronological navigation uses the existing ViewNavigationSession Back/Forward, extended with channel list and pinned collection identities and optional search/team/queue context. System Back still returns to the parent while preserving the departed location for Forward. Title swipe left/right and a visible Forward button use chronological history; no edge/timeline/gallery gesture conflict. History scoped to the current workspace, semantic post bookmarks restored by normal navigation. Recovered draft editing and pending composer mutations block history navigation. CI/device gesture acceptance pending.

- Conversation list scroll feedback: set a common vertical flick policy (6000 px/s maximum, 1500 px/s² deceleration) for Channels/Unread/Attention; only expandable rows schedule branch synchronization, and hidden queue icons/avatars do not request new images. Keep account-bound avatar provider synchronous for Storage thread safety. Smoke checks policy on both views; physical scroll feel, frame timings and cold avatar cost remain unmeasured.

- Added confirmed account-wide DM/GM hide (not removal from membership/history), using the existing shared preference and visibility projection. New activity supersedes an in-flight hide; corrected normalized DM peer identity on resurface. Unread/Favorites/custom placement keep existing visibility policy. Team leave uses the existing Backend member DELETE with explicit HTTP result; canonical membership remains owned by WebSocket/catalog reconciliation. Quick sidebar confirmation supports merged DMs without choosing a team. Added loopback rejection/acceptance/resurface and team DELETE tests; latest CI and device acceptance pending.

- Quick per-channel position controls use the existing shared semantic move transaction and its new completion callback. Move up/down appears only for manual categories and real adjacent displayed rows; merged DM/GM ordering remains view-owned. Hidden membership is preserved, and removing a channel from Favorites/custom category uses the existing return-to-default operation. Added loopback tests for positional PUT acceptance/rollback. Actual drag-and-drop gesture and merged sorting UI are still pending.

- Team navigation: Channels header shows the selected team and position; title swipe left/right cycles account-qualified teams, long press opens the existing team menu (including confirmed leave). Add team stays in the hamburger, defaulting to the active account. The Quick proxy filters presentation only: all source teams and account data stay retained; shared DM/GM remains global in a merged View. Unread/Attention stay workspace-wide, chat-title history gestures remain unchanged, and the Forward button remains available. The initial team and same-ID cross-account switch are covered by Quick smoke. Device gesture acceptance pending.

- Public team discovery now fetches all pages in the shared Backend, deduplicates by team ID, reports incomplete results as failures, and detects a server repeating a full page. Quick keeps its existing account-scoped filter and join confirmation. Loopback coverage includes a second page, duplicate boundary entry, second-page rejection and a repeated-page response. CI/device acceptance pending.

- Single-account Channels uses TreeView.rootIndex (available since Qt 6.6; mobile requires Qt 6.8+) to display team categories directly under the toolbar, avoiding a duplicate team title. Merged Views retain the account/team hierarchy alongside the global DM/GM branch. Scroll reset keys on account/team identity, not display label. Smoke checks the selected root and the QML binding.

- Channels filter moved into the toolbar: search icon beside the hamburger, empty focused text field with explicit IME show, close icon replacing Back, and system Back closes/reset search before parent navigation. While searching the toolbar hides the other actions and history/team gestures; leaving Channels resets the filter. Android IME-only dismissal is handled while the filter owns focus. Quick smoke covers open/focus, Back with keyboard visible, close button, reopening and leaving Channels. Also fixed directory fixture parsing of &page (not per_page) and deferred TreeView root synchronization after proxy row removals. Previous APK build succeeded, Quick smoke and desktop pagination test failed at 791eaf7a; rerun pending.

- Combined-view Direct Messages long press now opens the existing sort popup with alphabetical/recent choices. Writes the active View's persisted WorkspaceLayout via AccountManager, not team/server category preferences; stale View IDs and manual sorting rejected. Quick smoke checks account-qualified merged tree, scope and selected sorting. No local SDK; CI pending.

- Message priority: reuse desktop wire metadata via shared QtCore PostPriority helper and PendingPostService. Quick chat hamburger opens a modal Standard/Important/Urgent selector with acknowledgement and urgent persistent notifications; nonstandard priority highlights the send control. Root-only, explicit composer generation scope, reset on accepted enqueue or context change, not persisted in ordinary drafts (same transient policy as desktop). Tests cover canonical metadata, outbox snapshot and offline admission. Incoming acknowledgement/display remains outside this composer scope. CI/device acceptance pending.

- User-group prerequisites: MentionGroupService now reports failed group directory/member requests separately, deduplicates paginated member IDs, rejects repeated or malformed pages and no longer retains a self-referencing shared callback. Desktop group editor disables Save/member edits until a complete member load succeeds. Loopback test covers success, duplicate boundary, rejected second page and repeated page. Mobile group management remains to be connected.

- User groups: hamburger opens account-scoped group directory, bounded search (100, same as desktop), paginated member list, read-only directory/archived groups, and staged custom creation/name/mention/member edits. Shared UserGroupEditorPolicy and MentionGroupService update transaction preserve confirmed additions/removals across partial failures in both frontends. Quick keeps only semantic IDs/temporary selections; account session or navigation invalidates the popup model. No local SDK; authenticated group edit acceptance pending.

- Added loopback partial-mutation regression: update metadata + add succeeds, remove fails; the confirmed set includes the added member, and retry performs only metadata update + outstanding removal. Guard the transaction against retired sessions and group editor against reloading staged member changes. Close group UI when leaving Channels, clear account-scoped state on View changes, and render member labels as plain text.

## Architecture debt gate before further B6 expansion

- Architecture debt checkpoint: move group directory and editor state out of MobileUserGroups into application/UserGroupsModel (QtCore only). Desktop UserGroupsDialog and UserGroupEditorDialog now render the same model: shared search generations, member loading, staged selection, mutation completion and validation. Remove old mobile class and desktop duplicate network/state code. Desktop editor is window-modal to keep a single staged editor per directory; separate directory windows remain possible. Policy header moved to application. CI pending.
- Next: extract shared profile/status and post/composer interaction models; reduce MobileController to navigation and composition, not merely split source files. Audit Widgets and Quick together and remove replaced implementations; keep Backend network-only. Do not start optional feature expansion before this checkpoint is addressed.
- Shared UserGroupsModel loopback regression covers incomplete load, explicit retry, rejected and accepted staged removal, unknown candidate rejection, read-only directory groups, and model clear. Invalidate directly on Backend::sessionEnding as well as account lifetime changes.
- Profile debt checkpoint: UserProfileModel is a shared view-owned account-qualified observer and interaction model. Both Widgets and Quick consume the same stored user and session observation, direct conversation admission/resolution and custom-status submission policy. MobileController now only admits an account-qualified profile and routes confirmed destination; popup binds directly to the shared model. Desktop accountless profile still renders the supplied snapshot, no network. CI and device acceptance pending.
- Shared UserProfileModel regression checks offline cached DM resolution, same-ID users across accounts, invalid peer status mutation, subscription teardown and synchronous popup closure during confirmed navigation. Conversation in-flight state lives in the model and is canceled on session change.
- Interactive-dialog debt checkpoint: shared application/InteractiveDialogModel owns field support/normalization, duplicate-name validation, session-scoped token, pending submission, server confirmation, errors and cancellation. Widgets and Quick submit raw field values to this model; mobile controller only admits a scoped server request and invalidates on navigation/suspend. Desktop now retains values on rejection and closes only on confirmed success; cancel while submitting disabled in both. Dynamic data sources still unsupported. Loopback and validation regressions added; CI pending.
- Poll parity debt: one pure PollDraftPolicy normalizes and validates composer input for Widgets, Quick and PostCreateService. Preserve desktop Matterpoll unlimited-votes semantics (0), remove unexplained Quick-only 30-option cap; server remains authoritative. Desktop PostPoll uses the existing shared vote/management admission predicates for both visibility and dispatch; remove duplicate permission button lists. Regression tests cover normalization, duplicate options, vote range and unlimited mode. CI pending.
- Composer debt checkpoint: shared application/ComposerDraftSession owns the view's active ordinary/recovered draft identity, transient quote, stale-scope admission, storage updates, flush and discard. Both Widgets and Quick use it; DraftService remains the sole authoritative cache. Recreating a cleared recovered draft now uses the same durable identity in both frontends. Invalid recovered keys no longer clear desktop editor contents. UI debounce, inline attachment ID rebinding, voice/permissions and rendering remain presentation-specific. Ordinary and thread draft scope/transient quote regression added; durable recovered recreation requires a keychain-backed test. CI pending.
- Ordinary explicit draft keys from the desktop Drafts screen are accepted by the same scope check; recovered-only navigation rejects ordinary keys. Desktop restores the ordinary draft after a successful recovered-draft send, like Quick; invalid keys preserve the active editor.
- Composer quote debt: shared application/ComposerQuoteModel owns account/channel-qualified body resolution, residency lease, cancellation generation, cached offline resolution and reconnect retry. Both Widgets and Quick consume it; desktop QuotedReplyController retains only preview/edit-mode UI. No duplicate repository load callbacks. Avoid repeating a failed resolution on every keystroke; retry on new target or session/state change. Test covers same post IDs across accounts and invalid channel ownership. CI pending.
- Fix Android history admission to use shared draft-session recovered state rather than the removed MobileController field (CI found four remaining references in MobileHistoryNavigation.cpp).
- Quick owns the IME commit before capturing a message or edit. A visible preedit counts as composer content. The controller still receives only committed text for the original destination. See [A7](android/a7-composer-post-actions.md) for the Quick smoke coverage and device checks.
- Ordinary send handoff: ComposerDraftSession::submit now validates the captured draft and owning outbox, accepts unstaged/staged attachments, centralizes root-only priority metadata and consumes only the unchanged selected draft after durable outbox admission. Desktop and Quick call the same path; PendingPostService remains the sole send/upload/retry owner. Desktop retains its immutable retry payload and timer/UI cleanup. Added regression for offline/foreign-outbox/wrong-thread/missing-file rejection and successful draft consumption without touching a sibling thread. Fixed incomplete Backend metatype include in ComposerQuoteModel for Qt5/older Qt6.
- Edit submission uses PostCreateService::EditRequest for both frontends. Capture the interoperability prefix and existing file IDs once; Widgets substitutes its resolved attachment selection, Quick text-only edits preserve the original list. Existing edit HTTP path retained; no additional edit controller or cache. Desktop rejects whitespace-only new messages before locking its editor, consistent with common submission. Added immutable-edit regression.

- Architecture audit checkpoint: group reentrancy, stale draft submission, Windows moc and production/test separation addressed; see [B6 audit details](android/b6-feature-parity.md). Controller reduction and dead-code/test-overlap audit remain open; current revision requires full CI.

- Next controller cleanup checkpoint: shared category sorting, unified Quick post-action dispatch and redundant draft forwarder removal; see [B6](android/b6-feature-parity.md). Previous smoke separation revision 2863c94b passed desktop, Android and Calls CI. New revision requires verification; controller audit remains open.

- Thread follow header state unified across frontends, removing independent mobile generation/connection/busy flags and desktop button-owned state; [B6](android/b6-feature-parity.md). Full CI pending.

- Pending navigation consolidation in Quick removes redundant route state and reuses the account navigation request gate; [B6](android/b6-feature-parity.md). Remaining audit: forwarding and composer lifecycle, dead code and test overlap. Previous revision 30708e7a passed all CI.

- Forwarding preflight consolidated in existing PostCreateService rather than introducing a new controller/model. Frontend-specific destination presentation remains local; existing rejection test extended. See [B6](android/b6-feature-parity.md); current CI pending.

- Composer pre-admission recovery and draft transition cleanup recorded in [B6](android/b6-feature-parity.md); current CI pending. Remaining: broader attachment/edit lifecycle review, dead-code/test-overlap audit and device acceptance.

- Desktop edit attachment identity and retry preservation addressed in [B6](android/b6-feature-parity.md); current CI pending.

- Attachment ownership handoff and obsolete attachment-list getter cleanup recorded in [B6](android/b6-feature-parity.md); current CI pending. Remaining: review duplicate tests, draft persistence errors and remaining application ownership boundaries.

- Removed duplicated direct dialog validation from Quick smoke and retained required-field/length coverage in the existing shared-dialog scenario; see [B6](android/b6-feature-parity.md). Other smoke checks exercise frontend adapters or currently unique behavior. Broader overlap audit not complete.

- #479 merged after full CI success. Follow-up [B6](android/b6-feature-parity.md) addresses draft persistence retry and recovery durability; remaining: failure UX, keychain-backed failure test coverage, controller ownership and authenticated device acceptance.
- [B6](android/b6-feature-parity.md): guard ComposerDraftSession lifetime across direct outbox/draft notifications; existing handoff regression now includes composer destruction. CI pending; persistence status UX remains open.

- [B6](android/b6-feature-parity.md): close the draft persistence audit at the current reliability fixes. Additional GUI warnings and dedicated failure-test infrastructure are out of scope by maintainer decision. Resume controller simplification and duplication/dead-code audit.
- [B6](android/b6-feature-parity.md): consolidate conversation callback checks and remove QML projection from ordinary category move/remove admission; retain presentation-specific positional ordering. CI pending.
- [B6](android/b6-feature-parity.md): use shared sidebar model rows for manual channel order and one canonical category lookup; eliminate remaining menu-map roundtrip and duplicate sidebar scope checks. CI pending.
- [B3](android/b3-quick-long-list.md) and [B6](android/b6-feature-parity.md): final scoped audit removes duplicated anchor arithmetic and stale smoke includes; shared core remains the geometry authority. CI pending, real device and performance acceptance still open.
- Scoped controller/list/test audit conclusion recorded in [B6](android/b6-feature-parity.md). Remove unused QML exposure of native openChannel; do not add further abstractions solely for code size. Once #480 CI is green, integrate and proceed to authenticated device acceptance and remaining Android capabilities. Broader A9 and release/performance gates are not complete.

- B6 settings and touch reorder checkpoint: see [B6](android/b6-feature-parity.md). Shared option objects and canonical sidebar move transactions reused; initial touch handle drops and global settings UI implemented. Edge autoscroll, additional frontend-specific settings, authenticated device acceptance and current CI remain open.

- [B6](android/b6-feature-parity.md): shared MIT settings-form component, separate from MLOptions, replaces duplicated application settings UI and plugin-specific renderer. First migration covers shared forwarding/notification/network/cache settings. Remaining specialized and platform-specific controls, device acceptance and CI open.

- B6 settings: ordinary desktop pages now derive from the descriptor page list. Removed old Designer download controls and migrated compile-gated AI/update and desktop navigation/appearance options. Shared emoji default is applied in Quick; desktop font preview and mobile-specific missing consumers remain separate. See [B6](android/b6-feature-parity.md).

- B6: viewport-owned touch reorder with edge autoscroll; Quick uses shared thread timestamp setting and formatter. Desktop CI regression fixed in generic combo binding. Android SAF and live font editor follow-up remain open.

- B6 device feedback: explicit row action and native touch reorder capture; geometry reset avoids Qt QList sized-fill path after front removals. See B6 checklist.

- B6: replace reorder mode with long-press drag and separate row overflow actions. No additional C++ drag implementation or mode state.

- Settings: desktop fonts migrated to generic Form preview/discard and Widgets renderer; Quick chat typography consumer and validation pending.

- B6 settings: portable font editor and per-field preview/discard on both frontends. Mobile chat typography implemented; full interface scaling, code-family override and Android SAF default export remain open. Final CI and device acceptance pending.

- B6: sidebar DnD now animates the actual row preview and opens a structural gap without changing TreeView layout during the drag. Reuse AnyKeep's interaction design, independently authored MIT implementation (AnyKeep source is GPLv3); see B6 checkpoint. CI/device acceptance pending.

- B3/B7 follow-up: remove full timeline refresh from the relative-thread clock timer; reuse resident row reconciliation with the changed timestamp only. Native local notification adapter (B5.2) remains next independent capability; FCM/operator setup and real-device performance measurements remain open.

- B5.2: Android-only local system notifications for existing live WebSocket events; shared policy and authenticated tap route, user-controlled OS permission, bounded process-local tokens, session retirement invalidation. Foreground in-app banner unchanged. Process suspension/death still prevents guaranteed delivery; FCM/operator decision and device validation remain open. See B5 detailed plan.

- B5 / PR #486: on Android 15, a real DM call reproduced a process crash in CallStyle publication on signed `7f3175e`. The signed fix passed background and screen-off delivery, system ringtone, foreground takeover and hangup on the same device. Invite ownership stays shared with desktop. Cold FCM and other device configurations remain open. See [B5 evidence and reproduction](android/b5-mobile-lifecycle.md#incoming-call-delivery-on-android-15).

- B6: Android download destination implemented via SAF persisted document-tree permission, with common ask-location option and explicit Save as fallback. Platform grant separate from portable filesystem path; no storage permission, no provider URI in account cache. Device/CI verification pending.
- B6 (#820): Storage recheck used to inspect only the active folder although the budget covers previous destinations. The shared index snapshots every indexed folder and guards concurrent writes. Android checks existing read access and listing completeness on one worker. QML can request a recheck without a selected tree. Host Qt 5/6 index tests and simulated provider checks passed. Physical device checks remain open.

- Calls port audit: Widgets coupling is in CallsPlugin presentation calls, not the shared authenticated host or GLib media engine. The existing Linux-only CMake target cannot simply be enabled on Android. Added ordered capability extraction, Android SDK/package verification and Quick UI/device gates to docs/calls-architecture.md; implementation remains open.

- Calls Android decision: prefer system WebView WebRTC over bundling GStreamer. Temporary local two-peer diagnostic in separate stacked PR, no production Calls wiring, no new media library. Verify actual phone before SFU/desktop interoperability and shared provider extraction. See docs/calls-architecture.md.

## Master integration checkpoint

Maintainer considers the Android frontend ready for master integration after #496: bidirectional camera video, corrected desktop proportions and Qt Multimedia VideoOutput on Android verified on the physical device. The #496 head passed all 14 CI jobs. This is source integration, not a claim of complete feature parity or a stable Android release. Keep Android APK/Quick and mixed RTCD checks active on master PRs, retain the existing desktop Qt5/Qt6 matrix and release workflows. Remaining B5 cold FCM acceptance, B6 optional capabilities and B7 broader device/upgrade acceptance remain open. Preserve integration history with a merge commit; combined master PR verification is required before merging.

## Post-integration Android polish (2026-12-08)
- [x] Implement dark navigation bar styling for the dark mobile palette, and consistent conversation action menu icons from desktop assets. Device verification pending, especially gesture/three-button navigation with Android edge-to-edge enforcement.
- [x] Replace tap-to-start voice recording with press/release and upward lock gesture; retain common VoiceRecordingPolicy, recorder and upload path. Releasing during asynchronous permission acquisition cancels that request. Device verification pending.
- [ ] Reproduce quote action/compose/send/display against desktop shared ComposerDraftSession and QuotedReplyFormat; distinguish Markdown blockquotes from message replies.
- [ ] Reuse desktop semantic highlighting for tags, mentions, channel/account references, preserving code spans and links.
- [x] Supply the active account EmojiRegistry to shared MessageFormatter; preserve only registry-generated image objects alongside authorized attachment projections. Reuse the existing emoji change notification for visible Quick messages/draft preview; preserve account/offline scope and do not enable arbitrary image URLs. Quick smoke added; CI and device acceptance pending.

- #499 device feedback: first system-bar and recording gesture changes did not fix the reported behavior. Revised native theme and exclusive touch gesture, in-place recording timer, and recorder diagnostics; leave audio-capture diagnosis open until actual device logs/recording confirm it.

- #499 follow-up: inline audio controls shared with gallery video; lazy single active inline player and native Android immersive mode for video only, safe-area gallery layout. Verify real device playback, transient system-bar gestures and return to chat.

- #499 media polish: readable vector transport and compact voice messages, desktop immediate idle audio controls with lazy decoder, common MIME/extension classification; duration unknown until decoder reports it (standard FileInfo lacks it). Keep existing video presentation and avoid per-message probing.

- #499 inline audio follow-up: cache decoder-reported duration in the existing account attachment service, independent of delegate/player lifetime. Bounded, account-isolated, cleared on logout; no model reset, eager decoding or persistent metadata storage. CI/device acceptance pending.

## Remaining parity and user feedback

- #502: audit desktop/Android capability matrix and close remaining daily-use gaps, with real device acceptance. Existing #460 covers desktop regression.
- #503, #507, #508: thread tab pinning, explicit thread-pane toggle, delayed DM title resolution.
- #504, #505: shared color/theme settings and image preview visibility (compare Psi behavior).
- #506, #510, #511: Mattermost hashtag search semantics, bare URL punctuation, own recent messages and favorite search destinations.
- #509: alphabetical small-channel member lists; verify server sorting and pagination.

Start with thread tab pinning and bare-URL punctuation regression fixes; these are independent of larger parity work and share one review/CI batch. Do not revive the closed duplicate attachment-cache PR #501.

- Latest Android feedback: presence badges, segmented selection contrast and hidden diagnostics addressed together; Saved/Drafts/Recent Mentions confirmed working on the intended account, remove unnecessary Refresh UI. Continue #502 parity audit rather than replace working collections.

- #508: canonical DM label refreshed when late user profile or rename arrives; #509: shared member directory locale-aware case-insensitive display-name sort for a full single page (up to 50), deterministic user-ID tie-breaker. Retain existing membership-role endpoint and server paging for large channels; do not add a duplicate `/users` request. #507: explicit desktop message affordance toggles the exact visible dock only. Existing tests extended; full CI pending.

- #512 Android navigation: remove the Forward header button and animate the title swipe with actual adjacent history/team labels and separators. Preserve both Back actions as parent returns, reuse the existing history/session and team navigation. See [A5](android/a5-conversation-navigation.md). Repair the scroll smoke fixture (A4); current CI and physical acceptance pending.

- #513 follow-up to merged #512: member-directory paging now uses server username ordering, with bounded display-name fallback for complete small channels and search results; retain batch role hydration. Shift Android presence badges toward the avatar corner as on Widgets. Existing integration coverage extended; CI/device verification pending.

- #513 also retains the active Quick sidebar instance across chat/collection navigation rather than reconstructing its TreeView. It is hidden while in content, retired at the Servers level and resets on actual workspace/team changes. Existing sidebar smoke covers the chat round trip; CI and physical-device verification pending.

- #506 in #513: shared Markdown hashtag recognition, safe internal route and immediate account-wide search on both frontends. Match Mattermost's default three-character minimum, Unicode letters and ASCII digits, punctuation boundaries, code/link exclusions; preserve exact # query for the existing server search. Non-default server MinimumHashtagLength and email-like hashtag corner cases remain open. Existing formatter and Quick navigation coverage extended; live server and CI verification pending.

- #505 in #513: add a shared persisted automatic image preview option and bounded (1024 explicit choices per account, cleared on logout) in-memory per-post override. Desktop attachment lists use existing compact file rows when hidden, and suppress authorized inline Markdown image requests; a reveal restores the normal justified layout. Quick grid omits hidden image preview delegates (including inline images), retains video tiles, and routes hidden filenames to the existing explicit gallery. Explicit per-post choices take precedence over the global default; no original image download is initiated by hidden previews. Already in-flight previews are not aborted because the account service coalesces requests. Desktop currently rebuilds the affected post's attachment list on toggle, including mixed media rows; do not change the global post model. Existing widget/Quick tests extended; CI and physical-device acceptance pending.

- #504 in #513: use a shared MIT `graphics/AppearancePalette.h` with semantic interface roles and a separate chat decoration struct, inspired by Psi's native theme separation (GPL renderer not copied). Persist `appearance/colorScheme` via the shared settings form with live preview and rollback. Default preserves Qt's desktop platform palette and existing dark Android palette; manual Light/Dark uses the same built-in palettes in Widgets and Quick. Desktop requests native scheme where supported (Qt >= 6.8) and applies explicit palette roles on older Qt without adding a Quick dependency. Native styles may still draw some controls outside the palette. Android uses the existing background artwork and message geometry, changes palette and status/navigation bar colors, and keeps its default independent of the OS. No separate theme plugin registry or desktop bubble layout conversion in this change. Existing tests cover both palette roles and Quick live preview/rollback. CI and physical Windows/Linux/Android visual acceptance pending.

- #513 appearance follow-up: make Color scheme and Time in threads unboxed rows, group all desktop fonts including Code blocks, and keep both emoji defaults together. Gender preference (None/Male/Female) derives complete neutral/male/female families from the generated Unicode catalog, retains exact Mattermost names, collapses family entries in People browsing when preferred, and preserves explicit variants in search and the desktop long-press gender/skin grid. Quick has a temporary gender selector and emits the canonical skin-tone wire name. Emoji without a complete verified family are unchanged; no changes to received emoji or reaction identities. Existing tests extended; CI/device acceptance pending.

- #514: selectable native desktop Modern/Bubble chat themes are separate from the application color scheme. Desktop-only settings and layout; keep existing QML bubbles unchanged. See [chat rendering](chat-rendering-typography.md). CI and visual acceptance pending.

- B6 sidebar parity: live Unread/Attention tab counters from the shared queue
  projections, including count-only mode for hidden queues; see B6 detail.
  No extra polling or read-state owner. Quick smoke and device acceptance pending.

- B7 APK size: ordinary Android CI uses native and Gradle Release builds, with
  manual Debug and operator Firebase variants available from the same workflow.
  Preserve the package ID and project signing certificate. The final APK must
  be ARM64-only, non-debuggable and omit DWARF from the app library. Debug APK
  baseline: 317,836,712 bytes, including 220,702,520 bytes of the app library.
  Release size, device install/upgrade and runtime acceptance remain pending;
  no stable/nightly release publication changes in this slice.

- B7 APK footprint follow-up: all application-owned Quick components select the Basic controls style at compile time, including the shared settings form (previously the sole generic Controls import). Avoid pulling alternative styles through application-owned runtime style selection. No manual dependency exclusion: Qt Quick Dialogs or other Qt modules may still deploy additional styles. Measure actual APK contents before further pruning, and retain existing Quick settings smoke coverage and device acceptance.

- [B6](android/b6-feature-parity.md#ranked-reactions-in-the-quick-picker): ranked shortcuts moved to the reaction picker. The signed arm64 build deployed and launched on a physical device. Interaction verification is pending.

- [B6](android/b6-feature-parity.md#structured-attachment-accents): Quick derives the card accent from structured attachment metadata and the current theme.

- [B6](android/b6-feature-parity.md#markdown-quote-cards): Quick uses the structured attachment card for quotes projected from the parsed post body. Host smoke and signed device deployment passed.

- [B6](android/b6-feature-parity.md#activity-tap-feedback): Activity rows use the controller's pending destination for feedback after a tap, with completion and failure verification in Quick smoke.

- [B6](android/b6-feature-parity.md#follow-threads-from-messages): the message menu and thread header share the confirmed subscription command. Keep follow in the lower group of message actions and out of the bubble footer.

- [B3 directional reflow](android/b3-quick-long-list.md) uses shared measurement anchors and bounds preview demand to the active viewport plus a directional lead during movement. Device validation pending.

[B3 touch delivery](android/b3-quick-long-list.md#touch-delivery): the mobile
entry point opts out of frame-coalesced touch updates and caps the drag
threshold at five logical pixels. Channel and thread timelines apply the
first vertical move past that threshold while Quick retains the grab and
inertia. Host swipe smoke passed, including the first move and handoff.
The signed arm64 Debug FCM build was installed and launched on Android.
The initial drag felt smooth in physical Android testing.

[A6 refresh scope](android/a6-long-list-and-timeline.md#refresh-scope) lets
[B3](android/b3-quick-long-list.md#short-reversals-in-long-histories) reuse
resident message data on short scrolls. Model tests passed, including
coalesced edits. Payload reuse alone left visible stalls on long histories.

[B3 offscreen creation](android/b3-quick-long-list.md#offscreen-message-creation-and-frame-pacing)
keeps layout and residency in the shared model. Quick stages offscreen
bubble creation and limits paint work to a buffered viewport. Host
fling and model tests passed. Android testing confirmed smoother scrolling
deep in history, with occasional longer frame intervals.

B3 thread reading uses independent lower-edge evidence for the root. The shared account tracker owns session-local parent count adjustments. See [read projections](read-tracking/projections-and-acknowledgement.md). Timeline tests passed in CI. Physical Android verification is pending.

### Desktop inline threads

The A6 source and A7 submission paths accept optional inline replies.
The opt-in menu and rendering remain in Widgets. Quick and terminal
continue requesting collapsed channel sources. See the A6 and A7 notes.

The A6 cache now retains independent inline and collapsed newest windows.
The desktop cache and live-sync suites passed with the shared storage changes.

A6 and A7 keep history mode and identity indexing in the shared source stack.
Desktop Widgets owns inline reply presentation and action guards. All ten targeted
Qt 6 desktop suites passed, including navigation, composer and large-index cases.
Qt 5 and Android were not exercised.

A7 follow-up for Android 17: all Quick EmojiGlyph consumers now prefer the existing bounded Unicode raster, including the full picker. Quick smoke coverage added. Affected-device verification pending.

A7 picker density: enlarged glyphs and seven preferred grid rows. Extended the Quick smoke geometry checks. Device verification pending.

### Shared thread subscription maintenance

The shared settings form exposes the optional inactivity threshold in the
existing Threads group. Account FollowingModel owns scheduling and cancellation
on both frontends. No mobile lifecycle task or second client-side subscription
list is needed. See [Following](following.md) and [B6](android/b6-feature-parity.md).

APK updates follow the [B5 lifecycle contract](android/b5-mobile-lifecycle.md#apk-self-update).
The shared updater has no frontend dependency. Android owns installation consent.

The [B5 upgrade integration plan](android/b5-mobile-lifecycle.md#upgrade-integration-plan)
keeps the test driver separate from the mobile entry point and release package.

### Browser SSO
See [B5](android/b5-mobile-lifecycle.md) for browser return and cancellation.
The shared QtCore/Network sign-in code owns provider selection rules and
one-time exchanges. Quick owns form state and Android handles browser launch.

### Shared channel bookmarks

The desktop and Quick clients use the same session-bound ChannelBookmarks
controller for the Mattermost channel bookmarks API. MobileController routes
link activation through the current account. The existing attachment popup
owns file actions. See [channel controls](android/b2-basic-text-client.md#channel-bookmarks)
for visibility, lifecycle and verification.

Markdown pages share the bookmark controller's session fence and upload transport.
The Quick editor and Widgets preview use the same Markdown formatter. See
[page lifecycle and conflict handling](android/b2-basic-text-client.md#markdown-pages).
Qt 6 syntax, QML compilation and isolated merge checks passed. Live concurrent
editing and Android document-provider checks remain outstanding.

- [B6 teamless group mentions](android/b6-feature-parity.md#teamless-group-mentions-502-579)
  aligns active DM/GM group links with the existing QtCore composer context.
  Quick still owns link activation and uses the account group service. Coverage
  includes team changes and missing context. Physical verification remains open.
