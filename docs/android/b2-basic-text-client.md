# B2/B3: first real text client

Status: initial Android text client accepted and merged in #473; B2/B3 parity work continues.

- `MobileController` composes the existing AccountManager, Account, SidebarChannelSources, Storage, DraftService and PendingPostService. No second protocol implementation or durable history. Login uses Account::login and the platform keychain; no plaintext fallback. Account selector and Qt Quick TreeView now consume SidebarTreeModel and the existing SidebarChannelSources reconciliation. Personal opens or creates the self DM. Full multi-account merged views, queue destinations, persisted expansion and search are still pending.
- Opening a channel acquires the real Account::createPostSource chain (including the shared outbox); the view owns it and destroys it on close, membership revocation, or session retirement. Acknowledges retirement only after source release. This first slice closes the chat on session retirement; offline view retention and reconnect parity are follow-up work.
- `MobileTimelineModel` uses LongListCore for numeric geometry, height measurement, visible range, bounded demand and anchors. Its QAbstractListModel exposes only available rows near the viewport (budget 96); QuickLongList uses Flickable and a bounded Repeater, never one delegate per logical slot. Requests go through AbstractPostSource, missing rows contribute estimated height, no independent page arithmetic. Incremental model reconciliation preserves resident rows by ID, including pending promotion. Generic extraction, comprehensive anchor/remap tests, accessibility and real device performance are not yet accepted.
- Plain-text messages render in classic bubbles, with real author, time, edited and outbox state. The composer uses the existing durable outbox and draft service, clears only after acceptance, and exposes explicit retry. Existing quoted/attachment drafts cannot be silently overwritten. Attachments are represented by a label, not rendered/downloaded. Markdown, threads, attachments and read acknowledgements intentionally deferred; do not mark a channel read merely by opening it.
- Android HTTPS requires Qt TLS libraries in addition to native qca-android. CI checks the pinned android_openssl checkout and includes the ABI-specific ssl_3/crypto_3 libraries in the debug APK. Real TLS and keychain behavior require on-device verification.
- Manual smoke: install the arm64 debug APK, sign into a real server, choose an existing channel, scroll recent history, send unique text, verify the same post on the server/desktop, receive a reply and inspect delivery/error state. Then background/resume and restart. No credentials in CI or source.

- Dependency and Android integration follow proven AnyKeep patterns: same Qt 6.12.0/NDK r27c/API 28, same Android QtKeychain 0.17.0 SHA, same pinned Qt TLS binaries with ABI selection and crypto-before-SSL deployment, and adjustResize manifest for the keyboard. QCA is static and native-only here, unlike AnyKeep's XMPP-specific shared OpenSSL/SASL providers. No duplicate SDK build or plugin packaging is necessary for the existing static MatterLeast integration. The initial APK build succeeded before adding real messaging; the updated APK still needs compilation and device smoke.
- Focused host tests cover bounded tail materialization, sticky-tail measurements/append, and failure demand suppression. Visible bodies now use the existing PostRepository residency leases. Android resume forwards the shared network-change hint, without a background-service promise.

- First visual pass: one explicit dark blue/teal palette, a reusable low-contrast SVG chat tile, avatars using the shared AvatarService and GUI pixmap cache, mirrored message geometry with an unrounded top corner adjacent to the avatar, and Android adaptive launcher icon derived from the existing MatterLeast logo. No per-message duplicate network implementation. Actual appearance, image provider loading and launcher rendering still require device acceptance. Grouping consecutive messages remains separate.

- Iteration: 640×640 periodic scatter (irregular placement and scales, wrapped edge motifs), avatar outer margin/gap 3 dp. Sidebar search delegates to the shared ConversationsManager and filters the shared search-excluded role without changing server order. Category collapse uses the same shared backend operation on mobile and desktop, with failure rollback. Added visible DM/personal avatars and presence, favorite marker and mention dot. Still missing merged multi-account navigation, queue pages and full interaction parity.

## Sidebar header

The original Channels-only visibility check hid both actions on Activity.
Both tabs now share the sidebar menu and the search field. Back clears
search before navigating, and switching tabs clears the departing filter.
The team title and team gestures stay on Channels. When creating a channel
from Activity, the user chooses the team if several are available.

Channels keeps directory search and temporary branch expansion. On Activity,
MobileController uses a case-insensitive literal filter over the existing
queue labels, including thread snippets. Only matching rows can be opened.
Typing leaves the hidden tree, the unread count and the scope of Mark all
as read unchanged. The menu's Search messages action still opens the
separate message search page.

Isolated Qt 6.8.2 checks passed for the header controls and live label
filtering. Quick smoke covers the menu, search scope, Back and tab changes.
Full integration and Android keyboard behavior still need verification.

## Android dependencies in Qt Creator

Configure the Android kit with its Qt installation, SDK and NDK. Android CMake builds enable saved sessions by default and fetch the locked QtKeychain source when an Android system package is unavailable. Desktop package builds still require system QtKeychain by default. `MATTERLEAST_USE_KEYCHAIN=OFF` explicitly disables saved sessions, and `MATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON` requires the matching system package.

For Qt Network TLS, CMake first honors `MATTERLEAST_ANDROID_OPENSSL_DIR`, then checks the Android SDK for both OpenSSL runtime libraries for the target ABI. If the SDK has no complete bundle, CMake downloads the revision in `dependencies.lock.json` into the build directory. CI continues to pass an explicit sparse checkout of the same locked TLS revision. A first configure needs network access for dependencies missing from the SDK and the build cache. In Qt Creator, **Run CMake** reconfigures the Android kit after a failed configure.

The Android target uses Qt policy `QTP0002=NEW`. Pass Android deployment paths in CMake format with forward slashes so Qt can write valid deployment-settings JSON.

## Persistent signing for installable debug APKs

As in AnyKeep, sign the final aligned APK with a persistent keystore supplied via repository Actions secrets. The debug Gradle build is only an intermediate product. Configure `ANDROID_SIGNING_KEYSTORE_BASE64`, `ANDROID_SIGNING_KEY_ALIAS`, `ANDROID_SIGNING_STORE_PASSWORD` and `ANDROID_SIGNING_KEY_PASSWORD`. Use a MatterLeast-specific key and retain an offline backup; do not commit it. The signing script verifies alignment and APK signatures and prints the certificate fingerprint. Missing secrets fail the signing step instead of silently publishing an incompatible APK. Fork PRs build but do not sign or publish installable artifacts. Previously installed APKs signed with a transient runner key cannot be updated with the new certificate; reinstall once (local data will be removed on uninstall). Subsequent APKs must use the same key to retain update compatibility.

- Startup regression: sidebar roles are declared on a plain Item wrapping ItemDelegate, since AbstractButton.display is FINAL. The Android workflow now also builds the real Qt Quick frontend for Linux and loads its embedded Main, login and preview pages with an isolated profile. A green APK build alone does not prove that QML loads successfully. The smoke job does not yet exercise live authenticated sidebar rows.

- Android login ANR: device logcat identifies repeated ColumnLayout polish loops and 97% CPU in the Qt main loop. Replace login ColumnLayout with a simple Column whose width follows the viewport; field widths/heights do not depend on text. Retain the specialized keyboard hints. The host smoke test now keeps the login page alive while changing field text, focus and window height across frames before showing preview. Android IME behavior still requires device verification.

- First-run navigation: wait for the saved account catalog, then open login directly if it is empty; existing accounts retain their account list and explicit Add server action. Keep the login page alive during submission, remove the developer preview button from the normal UI, and let the smoke test verify automatic first-run navigation. Header content uses the ToolBar content geometry and horizontal padding.

## Android CI and package footprint

Baseline (run 47176070437, artifact 15760449095): 309.6 seconds from runner setup to artifact, 69,979,810-byte artifact ZIP. NDK setup ~31s, Qt setup ~48s, configure ~25s, native compilation ~133s, Gradle packaging ~58s, signing/upload ~8s. Pin Ubuntu 24.04 and Python 3.12, use the exact preinstalled NDK when available (otherwise retain setup-ndk), install only host build prerequisites, restore bounded compiler caches separately for Android and Linux Quick, and reuse the Gradle distribution and dependency cache. Split configure, compile and packaging to measure improvements. Fetch only the locked arm64 TLS subtree. Explicit Basic imports select the style at compile time instead of dynamic QQuickStyle selection; automatic Qt deployment stays enabled. Report the largest APK entries and native library sizes to guide further reductions. Keep debug symbols, package identity, signing, ABI and minimum Android version unchanged for now. Cold and warm runs must be measured before claiming improvements; device validation is still necessary.

- Login visual refinement after device feedback: larger toolbar title and first-run headline, 20 dp form margins, 16/17 px label/input typography, 52 dp fields and a centered 220 dp maximum-width Sign in action. The simple Column geometry remains unchanged.

- Mobile sidebar presentation: reuse desktop ChannelIcons (QtGui only), the existing bookmark/edit/heart resources and RecentMentionsIcon. Public/group rows share the desktop group glyph, private rows use the lock, Personal and DM retain user avatars. Section headings have their own surface, a leading animated SVG chevron and full-row touch target. Leaf icon slots align regardless of tree nesting. The startup smoke checks every icon resource/provider entry. Fix invalid job-level runner context in Android CI cache paths; both caches remain separate. Device verification of the authenticated sidebar is still needed; Saved/Drafts/Recent Mentions navigation remains unimplemented.

- Chat polish: remove the 78% bubble cap, use a single centered title bar with back and conversation menu icons, and replace Refresh/Latest with a floating unread-edge arrow. Count and first-unread index use shared ConversationsManager/AbstractPostSource semantics; measured visible authoritative lower edges advance only a local badge cursor, not server read receipts (partial/full read persistence remains a separate task). Existing older-page requests are triggered on reaching the top. The menu exposes implemented shared mute and copy-reference actions only. Composer uses a compact send icon and subdued vertically centered placeholder. Device acceptance and full desktop menu/read parity remain outstanding.

- Servers screen now consumes the actual desktop WorkspaceTreeModel, including compact singleton profiles, named profile/view groups, live connection markers, active-view highlighting, connect/disconnect and display-alias editing using AccountManager. Account labels are shown once; existing icons are reused. After catalogLoaded, bind the selected account of the persisted active view before showing the page, leaving transport restoration to ApplicationStartup. Profile/view switching uses the existing manager; simultaneous multi-account conversation rendering and full layout/credential editing are not yet implemented in QML.

- Startup smoke also loads a credential-free two-profile catalog, verifies restoration of the second profile's selected account, and renders the actual Servers tree after Back.

- Device spacing review: place the single toolbar within ApplicationWindow's safe content area rather than the header slot (Qt 6.9+ automatically insets content, not custom headers). Use 48 dp targets, equal top/bottom padding, 64 dp normal toolbar and 76 dp login toolbar. Inset the entire category control symmetrically, not just its background; round search and section surfaces to 12 dp and align their side margins at 8 dp. Smoke test checks the toolbar's actual content height and equal vertical insets. Values are selected from the supplied Telegram visual reference, not copied source constants; phone rendering still needs confirmation.

- Android Back follows Qt 6.12's window-level `Back` shortcut rather than relying on a close event; dismiss the keyboard or open popup before navigating, leave the root Back unhandled, and suppress auto-repeat. The conversation popup uses desktop copy/bell icons and compact rounded touch rows. Reuse MessageFormatter from the GUI-only shared graphics target, with a small QML Markdown adapter; raw HTML remains disabled, inline images show alt labels rather than loading arbitrary URLs, and explicit link taps open only HTTP(S). Built-in emoji and the shared text/code/list/link formatting are available; custom emoji, inline media and the complete desktop actions list still need mobile integration. Smoke covers safe Markdown rendering and Back shortcut wiring, not native gesture delivery.

- Compact normal toolbar after device review: 56 dp instead of 64 dp, keeping 48 dp touch targets and symmetrical 4 dp vertical padding. Login toolbar remains 76 dp; floating chrome and system status bar styling are unchanged.

## Acceptance of #473

All four workflows passed at 2ed4136; maintainer verified real-device sign-in, conversation navigation, message sending, avatars, Markdown and visual appearance. Accepted as the initial client, not full B2/B3 parity. Native Back, multi-account merged views, reconnect/read parity and long-history performance still require targeted validation.

- Removed the obsolete BubblePreview page, navigation property and compiled QML resource. Host smoke creates the real MessageBubble directly with test text/media and verifies its layout before exercising the real Servers tree. The accepted media viewer integration is preserved. See B3 resume/checkpoint slice for new navigation and suspension behavior.

- B3 thread slice: open a root's thread directly from the bubble, reuse the same timeline/composer/media gallery, keep channel and thread draft/outbox/read destinations distinct, return to the parent's semantic bookmark on Back. No new protocol implementation. See B3 details for remaining thread parity.

- Mobile post action menu and typing overlay are connected to the existing desktop services; see B3. No new REST endpoints. The new menu uses long press and existing icons, with confirmation for deletion and REST-confirmed edits. Existing media gallery and normal tap handling are preserved.

- Saved, Drafts, Recent Mentions and all-team message search now open real virtualized mobile collection pages. Shared PostCollectionPager drives network result pages for both frontends; drafts are read from the existing sorted DraftService snapshot and reconciled by key. Collection rows reuse the timeline message/media presentation, are not read-acknowledged, and open their source via the existing AppNavigationService. Saved removal is in the long-press menu, without duplicate jump/remove buttons. Recovered/attachment/quoted draft editing and full team-scoped search controls still need parity. The host smoke opens the real collection page and verifies Back navigation.

- Activity filters previously lived only in the phone controller. Both clients now use the [same application preferences](../unread-mode.md#activity-tab-issue-277) for Following, Channels and Muted. Quick reads them before projecting counts and persists changes immediately. The smoke test recreates the controller with all three defaults inverted. Physical restart verification remains pending.

- Unread and Attention pages use SidebarQueueSources directly, including desktop projection order, mute policy, and Following/Channels/Muted filters. FollowingNavigation resolves entry cursors and thread resume; mobile consumes the same semantic navigation signal. The shared Sidebar → Threads preference can disable automatic thread opening when a conversation row resolves to an unread root with replies; explicit thread navigation remains unchanged (see [Following activation](../following.md#conversation-activation-contract)). This is the currently selected account projection; merged multi-account Channels/queues remain to be connected. Long presses on Saved rows suppress the ordinary tap; the initial collection request is issued only once.

- Composer parity slice: ordinary attachment/quote drafts can be edited without dropping metadata; local readable files are selected with Qt Quick FileDialog and queued by PendingPostService, including attachment-only messages. The selected conversation is checked when the picker returns. Android content-provider import and quote-only draft staging remain outstanding; no claim of device acceptance.

- Composer audit: one draft snapshot supplies message, ordered paths, quote and a generation-fenced composer context. Empty quotes are transient; once text/files exist the existing DraftService persists the reference. A quote lease prevents eviction of a resident body, and restored quotes use the shared PostRepository. Recovered entries are edited by their distinct recovery identity, never by overwriting the ordinary draft; sending removes only the accepted entry. Android Back leaves a recovered editor for the collection. Inline attachment ordinal removal preserves remaining references (regression test). Native content-provider import and device testing remain outstanding at this revision.

- The file picker now imports local and Android content URI selections off the UI thread into durable app-owned paths using AttachmentUploadService. Send waits for import completion; stale selections cannot attach to a different chat or recovered draft. The existing draft/outbox stores retain ordered paths and own their eventual cleanup. Android document-provider and restart acceptance remain pending.

- Reaction parity slice: row payloads preserve exact Mattermost emoji names and counts/own state. Message chips toggle through Backend::reactToPost; picker and per-server ranked buttons ensure-added through the same operation. The shared EmojiRegistry supplies Unicode or trusted local images, and the existing CustomEmojiService handles debounced remote search and explicit Custom browsing; no eager catalog download. Quick uses a virtualized picker grid. Collection chips are informational. Device rendering and full picker UX still require acceptance.

- Forwarding: Widgets and Quick now consume the same core local-destination projection, label/order rules and privacy boundary. Mobile captures the immutable ForwardSource, supports comment and existing permalink/copy setting, submits through PostCreateService and waits for REST acknowledgement. A source/destination membership check is enforced in the operation as well as in the picker. Remote user search/new DM creation UI remains pending. The Linux Quick smoke now creates actual offline conversation pages, verifies draft isolation and rejects stale editor contexts, and renders reaction chips. Device validation still pending.

- Forwarding now searches remote users through the existing UserProfileService and supports new direct conversations. Both frontends share the candidate projection; remote search is debounced, generation-fenced and restricted to public-channel sources. PostCreateService still owns target creation and delivery.

- Raw Markdown formatting: extract UTF-16 range wrap/line-prefix semantics into ComposerMarkdown, used by desktop and Quick; no rich-text mirror. Mobile exposes a compact horizontal formatting strip and saves the completed edit once. Link editing, live preview, inline image insertion and full IME/undo acceptance remain outstanding.

- Mention and channel-reference completion now shares ComposerAutocomplete (bounded local candidates, independent user/group requests, public channel directory, stale-session/query fencing) between Widgets and Quick. Generic token-range detection is shared with InteractiveTextEdit. Quick replaces the complete token, respects selection/IME, and debounces discovery. DM/GM uses the last visited team within the selected account when available; no fabricated user autocomplete team/channel pair. Device acceptance pending.

- Composer link insert/edit, shortcode emoji insertion using the existing reaction picker, and debounced text Markdown preview added. The preview intentionally uses the sanitized MobileMarkdown renderer and does not yet render local inline attachments. Fix autocomplete link failure by moving its existing translation unit from Widgets to core (single compilation, not a second copy).

- Voice messages reuse VoiceMessageRecorder in a shared optional multimedia target outside the headless core. Quick requests microphone permission, presents recording time and explicit Send/Cancel, and retains finalized audio in DraftService before sending through the existing outbox. Account/channel switch, session retirement and backgrounding cancel capture, and late finalization cannot send in a different composer. Device permission/codec behavior still requires acceptance.

- Combined Views: Quick uses the same SidebarAccountRoots/SidebarChannelSources merged DM/GM projection and SidebarQueueSources across all accounts in the active View. Team/category and queue activation and avatar retrieval carry the local account ID; selecting another account within the View retains the shared projection. Search applies to every visible account. Collections remain account-scoped and open on the owner of the selected virtual destination. Smoke covers colliding remote team IDs and cross-account collection routing; device acceptance remains pending.

- File parity: retain ordered non-image/video metadata, show individually actionable audio and binary attachments; play audio through the existing gallery transport controls. Replace MobileVideoSource with a general MobileFileSource that streams only explicitly opened originals, reuses saved account-local files and preserves remote filename safely. Save uses the common atomic local-file copy helper (also desktop), or explicit Android document-provider export. Provider output cannot be guaranteed atomic, and real file provider / external app opening acceptance remains pending. Collections use their own account attachment service for media rather than forcing navigation to the source message.

- Audio/video Save uses the already downloaded source rather than a second request. Native dialog returns and export completion are fenced to the original file and owner. The existing mixed-media test now expects an actual file row, not the old attachment placeholder.

- Shared structured post projection: parse only a quote fallback matching the reply property, and share authorizedPermalinkPreviews between Widgets and Quick. Withheld server embeds are not fetched. The Quick payload carries quote, forwarded-copy label and authorized preview snapshots. Delegate activation follows in the next slice.

- Structured reply and server permalink previews now render as clickable bounded cards in the real timeline and collections. Forwarded-copy labels use local account author data. Navigation revalidates the originating row, retains account scope and cancels on conversation changes. Full interactive embedded attachment previews, cold quote body refresh and device acceptance remain pending.

- Pinned messages use the existing BackendChannel snapshot and the same dense collection delegate; explicit refresh and unpin use the shared backend endpoints. Guard the pinned REST callback against retired sessions and channel deletion and report actual completion. Offline cached pins remain visible; Back returns to the owning conversation and restores its draft/bookmark. Quick smoke exercises cached pins and return navigation.

- Quick channel/member directory: a single fixed-height sparse VirtualListModel adapter consumes PublicChannelDirectory or ChannelMemberDirectory. The directory owns pagination, search, permissions and role mutation; Quick retains only bounded presentation rows and viewport demand, no separate user/channel cache. Account-qualified team selector supports merged views. Browse/open/join, member search and editable member roles are exposed. Missing rows do not instantiate placeholders; failure needs new viewport demand or Retry. Existing public-channel join API is success-only, so this initial slice uses a bounded UI completion timeout; explicit error reporting is the next change. Device and live permission acceptance pending.

- Channel information popup exposes purpose and rendered Markdown topic, topic editing via the existing shared editChannelHeader operation, Favorites in the explicit team context, and confirmed leave for team channels. Shared membership DELETE now supports a completion callback without taking canonical membership ownership away from WebSocket/catalog reconciliation. Every mutation fences completion to the original conversation and session. Directory page extension preserves the previous viewport instead of following the end of a speculative count. Device acceptance remains pending.

- Incoming inline image attachments: extract the shared Mattermost file-path recognizer from MessageContentWidget to MessageFormatter. Quick projects the parsed document into safe rich-text fragments and authorized attachment tiles at their original positions; repeated references render in place, while the bottom gallery excludes inline IDs and gallery navigation still uses original media order. Unknown/non-image/file:// URLs remain alt text, never QML image sources. Qt's fragment boundaries can alter formatting around images in tables/quotes; device comparison remains pending. Smoke tests cover repeated references, code examples, unknown and local URLs and gallery index mapping.

- Composer can insert an already imported image at the selected UTF-16 range using the shared LocalAttachmentMarkdown marker. The current draft path/ordinal and message are revalidated, and no local filesystem path enters the Markdown. Existing outbox resolution and removal/reindexing are reused; preview still uses a safe alt label for local draft images. The Quick smoke inserts and removes an inline attachment in the real offline editor, rejects stale text/path, and verifies received inline media does not duplicate in the gallery. Strip image objects even before rich fragment serialization (including complex table selection).

- Draft preview uses the same parsed rich-text/image projection with the shared local marker grammar and a separate ordinal allowlist. The controller resolves only the current draft's exact path/index/context; stale paths and arbitrary URLs fail. MobileAttachmentImage reuses its bounded raster decoder on an asynchronous local QFile stream, rejects SVG by actual format, and generation-fences result delivery. The preview invalidates when attachment order/context changes. Local preview and remote images share the decoder without exposing filesystem paths in wire Markdown. Device rendering and memory acceptance pending.

- Composer visual feedback: reuse the desktop's paperclip, emoji, microphone, link and list SVGs plus the existing eye glyph directly from `img/`. Main composer actions and formatting toolbar share a flat QML action style: no persistent button backgrounds, transient rounded press feedback, accent for checked formatting/preview and disabled icon tint. Maintain touch targets (44–48 dp main row) and keep the previously accepted send arrow; no new SVG or platform emoji microphone. Preserve all callbacks and desktop behavior. Smoke checks shared resource paths and flat idle backgrounds; CI/device verification pending.

- Composer feedback (corrected): show the horizontally scrollable formatting toolbar automatically only while the message editor has active focus and the software keyboard is visible. Hide it on keyboard dismissal or focus loss, reclaiming its layout height. No redundant Aa toggle. Formatting buttons retain Qt.NoFocus so taps do not steal editor focus. Markdown preview remains explicitly toggled with the eye action. Smoke exercises the real focus binding with simulated keyboard visibility on the offscreen platform; native Android IME behavior still needs device verification.

- Composer row follows the requested mobile layout: emoji at the left, editor in the flexible center, paperclip immediately before the microphone/send slot on the right. Keep the attachment callback and touch target unchanged. Device visual acceptance pending.

- B6 profile first slice: account-qualified profile popup from message avatars and My profile in the selected account's Channels menu. Shared retained Storage, avatar/emoji presentation, profile/status demand, and backend-confirmed presence mutation. Popup is closed on account/session change; stale results cannot modify a reopened presentation. Cached offline profile is read-only. Custom status is displayed; editing/history and other profile entry points remain pending. CI/device verification pending.

- Profile continuation: custom status editor uses shared emoji picker and BackendOwnStatus expiry/validation/clear semantics. Standard durations and preservation of an existing explicit expiry are available. New explicit date/time selection and shared server recent history/presets remain pending. Presence demand follows profile resolution rather than issuing an empty status request for an unknown author.

- Custom status editor now supports explicit local date/time, suggestions, server recent status retrieval/removal, and profile-to-DM navigation via existing direct-channel storage/REST. Recent selection fills the editor without saving; removal refreshes server history after success. No new network implementation. CI/device verification pending.

- Profile entry points added to the DM header and member directory. Existing explicit expiry is retained without losing seconds if the displayed local value is unchanged. DM navigation cancellation begins when the popup starts closing.

- Sidebar long-press category administration uses canonical ConversationsManager state/operations for create, rename, delete, mute, mark-read and move. Merged direct conversations require explicit team selection when ambiguous. No duplicated category storage. Order/sorting and authenticated device verification remain pending.

- Structured post cards: common desktop attachment Markdown/block fallback moved to core; Quick timeline/collections reuse the sanitized Markdown presentation. Simple current-post button actions dispatch through the existing Backend post-action API; selection actions, poll metadata and server dialog presentation remain outstanding. CI/device acceptance pending.

- Message footer device feedback: thread bubble (shared message-balloon.svg) and add-reaction smiley (shared emoji.svg) are flat when empty, thread counts and reaction counts share compact rounded tiles. One wrapping action flow, timestamp bottom-aligned with reduced bottom padding; tap toggles shared local full timestamp. Direct add opens the existing emoji picker, disabled for non-authoritative/deleted posts. Unicode reaction raster uses a transparent premultiplied image instead of Quick's color-glyph atlas; custom emoji image pixels are unchanged. Smoke checks affordances, matching radii, timestamp toggling and alpha surface; actual Android emoji rendering and compactness require device verification.

- Back navigation: central main-window event filter, keyboard first, dismiss one top layer or internal substep, then conversation/collection/account navigation. A closing or busy modal consumes Back instead of falling through. All menus and ComboBoxes participate, including dynamically loaded pages; native file pickers retain OS handling with visibility fallback. Root Back on Qt 6.12+ backgrounds the task; older Qt consumes it to prevent process exit. Desktop root window close remains available. Smoke sends actual Back/Escape key events, native gesture delivery needs Android device verification.

- Back regression expanded: actual duplicated key press/release sequence dismisses one nested dropdown; keyboard precedence, category substep, in-flight poll guard, legacy close fallback, hamburger, collection/account/root/login navigation. Item-based Quick surfaces share one main-window key path. Native dialogs retain OS handling. In-flight composer import/recording and mutations consume Back; dismiss autocomplete/Markdown preview before leaving chat. Real Android gesture/IME acceptance pending.

- Chronological navigation: swipe right on the title for previous history entry, left for next; show a Forward arrow when available. System Back remains parent navigation; it preserves the departed destination for Forward. Uses shared ViewNavigationSession including channels, threads, pinned/saved/draft/search collections and conversation list, no independent Quick history stack. Root Servers is outside per-workspace history. Search query and semantic chat position restored; no collection scroll offset yet. Device gesture acceptance pending.

- History regression checks real Forward button after system Back, new-branch invalidation, Back/Forward through the conversation list, retained editor drafts, and search query replay without a duplicate initial search request. Temporarily unavailable offline history entries are retained; known removed entries are skipped. A canceled title drag does not navigate. Root Servers is still outside this workspace history.

- Device feedback: remove transient pressed-row background in Channels, Unread and Attention lists so a touch starting a scroll does not flash a chat row. Keep category surfaces, unread/mention indicators and click/long-press behavior. No change to menu/button feedback.

- Personal access token parity: the mobile login form selects password or PAT explicitly, clears the secret on mode changes and uses the existing masked sensitive-data field for both. Keep the username required, matching Widgets and the existing per-server/login keychain identity. PAT is assigned to BackendLoginData::token and verified by the shared Backend GET users/me flow; no password login request, credential store or auth implementation is duplicated. Account::login continues to own identity validation, duplicate detection and secure credential persistence. Existing Quick smoke exercises switching modes and the real sign-in action against a loopback server that rejects the synthetic token; real PAT authentication, restart and token revocation on Android require device acceptance.

- Sidebar visual feedback: draw the shared Channels/Unread/Attention outline and separators above all three segment fills, including the active segment. Place the category disclosure chevron in the leading icon slot; keep the favorite glyph, full-row toggle/drag behavior and independent trailing actions unchanged. Existing Quick badge smoke checks the foreground frame. Device visual acceptance pending.

- Quick custom status badges: project the existing account-owned user status (including normalized emoji name, text and expiry policy) through channel/thread/collection payloads. Observe only resident timeline authors and loaded collection authors with the shared projected-user watcher; ordinary presence changes do not reproject message payloads. Status images use the row account registry, not Markdown or a second cache. The same badge consumes sidebar roles, preserves the nickname and header width, and respects the custom-status animation mode and viewport gating. Model and Quick smoke tests cover live status changes, expiry, delayed emoji resolution, clearing and cross-account DM scope; CI and physical-device acceptance pending.

- Android 17 visual report: some mixed Unicode emoji messages acquire oversized line geometry and some sidebar entries retain their trailing action but lose their name/icon. Quick renders known Unicode grapheme clusters as cached local raster images with explicit inline/jumbo dimensions, using the same painter as reaction glyphs; it does not modify semantic message or channel data. Sidebar labels have fixed row-compatible geometry. Smoke assertions cover bounded inline bubble and emoji-prefixed sidebar label dimensions and filtering; exact affected font/OS combination and visual acceptance remain unverified.
- Mobile membership changes use the same account/team-scoped category refresh as Widgets. A confirmed new channel is not necessarily present in the retained category snapshot; CategoriesChanged reconciles the refreshed server state. Authenticated channel creation requires device acceptance.

## Sidebar startup

The account catalog restores the active view but initially selects its first
account. Quick now remembers the last team explicitly selected by a title
swipe or menu choice in each view. MobileController stores the local account
ID and team ID together in MLOptions under a view-specific key. On restart
it asks AccountManager to select that account within the current view only.
Explicit server navigation takes priority and connection startup is unchanged.

Keep the saved choice pending until the matching team appears in the sidebar.
A partial catalog or unavailable team uses the existing bounded wait and
fallback without overwriting the preference. The first touch, mouse press,
wheel or key press cancels the delayed switch, including when the fallback
belongs to another server. The input continues to Quick. A new choice or
opening a conversation also supersedes pending restoration. Quick smoke recreates the
manager and controller for single and merged views, including identical
team IDs on different servers and late catalog arrival. CI and physical
Android restart verification are pending.

Quick uses the [shared account snapshot](a4-sidebar.md#restart-and-reconnect) during saved login, so the selected space can appear before the server responds. The application asks each account to flush pending changes when hidden or suspended. The local collapse preference participates in reconciliation, and batched profile completions share one avatar revision per event-loop turn. Quick smoke covers an unchanged refresh and removal of a top-level team. Device verification with slow catalog responses remains open.

### Channel bookmarks

Channel bookmarks are shared server data, separate from saved searches and
personal saved messages. In the conversation menu, Add bookmark creates the
first entry. An empty list takes no space. Quick uses a horizontal touch list
under the channel header with a separate add button. Long press edits or
removes a bookmark. Widgets offers a context menu, drag reordering and overflow.

The visible channel requests the authoritative list on binding, reconnect,
bookmark events and successful changes. Hidden views defer invalidations.
A session or channel change clears rows and invalidates asynchronous completions,
including document imports. The server enforces mutation permissions. Missing
or disabled endpoints expose no actions. A 501 disables further probes for the
session. A 403 applies to one channel. Only explicitly named emoji use the
account registry. Attachments and third-party images are never prefetched. Android imports provider files off the
GUI thread using the existing attachment limits.

BackendMultiServerLoginTest exercises the list and write routes, event refresh,
sorting, filtering, and link/file dispatch with synthetic data. Manual checks
include narrow layouts, Android Back and a channel switch during file selection.

Bookmark titles and custom statuses use the same emoji field in each frontend.
Quick opens the shared picker inline. Back cancels selection without losing the
draft. Widgets uses a leading action and Backspace at the start clears the emoji.
The emoji name stays separate from the text. Only changed bookmark fields go
into PATCH, including an explicit empty name to remove an emoji. Quick smoke
covers picker cancellation, and the Widgets test checks the saved payload.

### Markdown pages

The shared BookmarkPage controller opens UTF-8 .md attachments on demand (256 KiB
editor limit). Quick presents a Back-aware editor and Widgets uses a tabbed dialog.
Both render through the chat Markdown formatter. Only explicit Save publishes.
Every bookmark upload uses the bookmark query flag. Page content goes directly
into multipart data. Editing patches just the file ID. An ownership change can
replace the bookmark ID, so follow the server's original_id and updated result.

Re-read the list before upload and immediately before PATCH. Merge independent
line edits against the opened version and require review. Overlap keeps both
versions until the markers are resolved. The server has no conditional PATCH,
so the final read/write race remains. An interrupted upload may leave an
unreferenced file. Encrypted local drafts and five recent snapshots are scoped
to server, signed-in user, channel and bookmark. Without a usable local key,
state stays in memory until the conversation binding changes. One new-page
draft is available per channel. There is no shared revision log.

BackendMultiServerLoginTest covers page uploads, draft recovery, ID replacement,
merging and conflict refusal. Device checks should include Back, keyboard
composition, file export and switching accounts while a page loads.

MessageBubble and the page preview share MessageMarkdownBody, including quote
cards, mentions and emoji. The page has no post attachments and leaves external
image loading disabled. Widgets uses MessageContentWidget with the topic's link
bindings and the normal message code controls. The bookmark preview test opens
a page from the bar and verifies the code text, copy control and channel link.

## Unverified account retries

Failed sign-in used to discard new accounts. Reopening an editor could also
restore a password or token after the form was dismissed. Account now stores
only one configuration per local ID. Save and Sign in commit edits, even if the
request fails or is cancelled. AccountManager owns identity checks and storage
invalidation. Both Quick sign-in paths select the account through AccountManager
on success so exclusive profiles switch together.

Keep the local ID for retries. Only the active form keeps the entered secret.
Discard the field and its undo history on dismissal and on changes to the
server, login or credential type. Plain TextInput.clear() can be undone after
reopening the dialog, even if the text was already blank. Servers reopens
with non-secret settings and the most recent in-memory diagnostic.
Ask for confirmation before removing a disconnected account from all views.

Quick smoke covers loopback rejection, retry on the same ID, discarding secrets
on dismissal, confirmed removal, offline save, catalog reload, exclusive
profile switching and cancellation after a server change. An offscreen host
check with a mock controller verified credential reset, including undo, and
confirmation using the actual forms. Device checks for the keyboard, Back
and restart remain pending.
