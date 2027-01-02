# Central navigation tabs

MatterLeast central tabs are a **presentation layer over semantic navigation**.
They do not create another authoritative channel/message model.

## Desktop header geometry

Settings → Appearance → Themes → **Contiguous header layout** controls desktop placement (`appearance/topRightToolbar`).
By default the toolbar sits above the sidebar tabs with a left-aligned avatar
and custom status text. Its height follows the profile avatar size with 10 px
of padding above and below, subject to the interface font minimum.
When conversation tabs are hidden the central row
collapses. Live preview and Cancel move the same controls between layouts.

Enabling the option moves the toolbar to the top right. The sidebar tab strip and conversation row share a baseline.
The sidebar page stack sets the row height, including native tab style spacing.
The native tab base extends behind the toolbar even when tabs are hidden.
Match QTabBar by querying the overlap with a tab option. A positive overlap
limits painting to the bottom strip. A zero overlap uses the full row, as
required by the Windows 11 style.
Only the tabs scroll. The profile avatar fits the compact row and custom status
text appears on the emoji tooltip or the avatar for text-only statuses.
The splitter stays draggable through the row, with its line starting below it.

In both layouts Channels and Activity share one filter below their respective
controls. The filter uses a subtle fill and a focus-only outline. Its bottom
padding replaces the divider without shifting the list. The team selector stays on the Channels page with the strip it
observes. The sidebar Vim outline starts below the tabs and includes the
controls and filter, ending above the persistent footer. Conversation headers
reserve space even without a topic. Their lower edges and Vim outlines align
with the sidebar in top-right mode.

In Vim mode, left-clicking a sidebar or conversation tab focuses its pane,
even when the tab is already active. Resolve the visible list or timeline
after Qt handles a matching left press and release on the same tab. Ignore
drags and abandon the deferred focus change if focus has since moved elsewhere.
Left-clicking a channel or thread header focuses the timeline or visible
pinned list in that pane. Header controls still receive the click.

## Ownership

A tab stores a semantic destination:

- immutable local account ID;
- channel ID;
- optional thread root ID;
- a best-effort post/viewport bookmark;
- display title;
- whether the tab is pinned against ordinary channel-destination reuse.

Ordinary channel/DM/GM tabs share one `ChatArea` per live channel object
within its owning account's Storage, including when a channel appears in
more than one team or category. The central stack owns these pages and its
`ChannelPageHost` indexes and activates them. `ChannelTree` requests activation
and resolves row selection/admission, but no longer owns the page index or
page lifetime. Navigation presents the channel for both mouse and keyboard activation
from the central host's signal. Its deferred callback checks the page and
surface again so a later thread or tab selection wins.
Team context for DM/GM actions lives on the page and remains available when
its row is absent. A real channel leave destroys the page synchronously
before Storage releases the backing channel, even without an attached tree.
A successful leave request removes the original membership and its sidebar
rows even if the WebSocket removal never arrives. If the event wins, a late
HTTP success cannot remove a channel joined again under the same ID. A
failed request leaves the current membership intact and reports the error.
System posts in the timeline do not determine membership.
The permanent central stack has one host shared by its attached accounts.
Detached thread lookup also requires the exact live Backend, not just the remote channel/root
IDs: an unrelated server's top-level window must never be adopted by a tab.

A thread is different because it already has an independent `ChatArea`.
Moving a thread to a tab reparents that same widget from the right-hand thread
stack (or a detached window) into the central navigation surface. Attaching or
detaching it later reparents the same instance again. Do not clone a thread
model merely to change its presentation.

## Invariants

- One visible tab does not consume vertical space: the tab bar is shown only
  when there are at least two semantic tabs. Hiding the bar never hides the
  central destination itself; the normal channel surface remains the visible
  page of the central host.
- When adding a new tab, the tab-bar must remain hidden until the outgoing
  viewport's semantic post-centre bookmark has been captured. Showing a second
  tab first shrinks the current ChatArea, potentially changes its centre post,
  and corrupts both tab revisit and Back history positions. Defer visibility
  only for the new-tab navigation path, then reveal it after activation.
- Tab titles use a leading star for their own unread domain. Channel/DM/GM
  tabs use `ConversationsManager::isChannelUnread()` or a channel mention. Thread
  tabs use their `FollowingModel::Entry::requiresAttention()`, including CRT
  counters and manual unread; they never inherit parent-channel unreadness.
  No known thread entry means no evidence for a star. Channel activity signals
  and `FollowingModel::changed` refresh these projections; reading a thread
  does not acknowledge its parent channel or another thread.
- A canonical destination (`accountId + channelId + rootId`) is unique in the tab model.
  Repeated middle-click, **Open in new tab**, permalink navigation or other
  navigation to the same destination activates the existing tab instead of
  creating a duplicate. This applies equally to channels, DMs/GMs and threads.
- Pinning is a property of the semantic tab entry, not of a `ChatArea`
  widget. The header Pin/Unpin action is also available in standalone thread
  tabs, but not in the right-hand dock or detached windows. By default thread tabs
  are excluded from ordinary channel reuse; the pin flag is persisted and
  restored like any other tab flag. A pinned channel destination cannot be replaced by ordinary
  navigation. If a new channel is opened while its pinned tab is active, a new
  tab is appended; if the target already exists, that existing tab is activated
  as usual. When a thread tab is active, ordinary channel navigation may reuse
  an existing unpinned channel tab but must skip pinned channel tabs. Pinning
  does not prevent explicitly closing or moving a tab.
- Middle-clicking a tab closes that tab. Closing is deferred until the tab-bar
  mouse event completes because closing a thread can reparent its `ChatArea`.
- Docked thread, detached-window thread and tabbed thread are presentation
  states. They must not change backend membership, read-state authority,
  timeline sources, or thread identity. A transition out of a tab owns the
  QWidget reparent atomically: first release the thread from the tab surface and
  clear its tabbed presentation marker, then establish the new dock/window
  parent, and only then remove the semantic tab entry / activate its replacement.
  Toolbar-triggered presentation changes are queued to the next event-loop turn:
  never reparent the ChatArea while Qt is still dispatching the button's mouse
  release/grab sequence. Parent and window flags are changed in one setParent()
  transition so no stale native top-level surface remains behind.
- Browser-like Back/Forward history remains orthogonal to tabs. Tab switching
  may restore a recorded bookmark, but the tab model must not become a second
  post-loading state machine.

## Desktop thread navigation

**Appearance → General → Thread display → Show follow icon next to reply count** defaults to
on. Turning it off hides the bell in existing and new thread summaries.
The reply count still opens the thread. Post actions and the thread header
retain their follow controls, and subscriptions are unchanged.

**Settings → Navigation → General → Threads → Open a thread when clicking a message** defaults to on
(`navigation/openThreadOnMessageClick`). Turning it off disables ordinary
left-click thread opening on message text and background in both desktop themes.
Reply counts, explicit thread actions, keyboard hints, middle-click and
automatic thread opening during navigation remain independent.

**Settings → Navigation → General → Threads → Open threads in the current tab** is off by default
(`navigation/openThreadsInCurrentTab`). When enabled, opening a thread from
a post, sidebar or resolved thread link replaces the active unpinned destination.
The tab shows just the thread. The parent channel can remain cached without
being selected, acknowledged or added to the tab list. Ordinary channel and
thread visits can replace each other. Back and Forward restore the previous
destination and its bookmark. When **Keep the thread pane in the current conversation**
is enabled, Close and Escape on the sole thread tab open the thread's parent
channel, even when the thread was opened directly from Activity. With that
setting disabled, they restore the latest available channel in Back history,
falling back to the parent. Back always follows history.

Existing destinations take precedence. Detached windows stay independent.
A pinned active tab forces a new tab for a new thread. Explicit new-tab
requests still preserve the source tab. When replacing a thread in place,
capture its bookmark and retire its view before changing the tab identity.
The tab index alone cannot detect this transition.

**Settings → Navigation → General → Threads → Open threads in a new tab with middle-click** is on by default
(`navigation/middleClickThreadInNewTab`). It covers post bodies, reply counts,
thread actions and Following/Attention thread rows. Turning it off leaves
middle-click on links, channel rows, thread headers and tab close unchanged.

## Contextual thread pane option

`Settings → Navigation → General → Thread sidebar → Keep the thread pane in the current conversation`
(`navigation/threadSidebarFollowsChannel`, enabled by default) is an optional
presentation policy. With current-tab mode off and this policy enabled:

- Selecting a different central channel, DM or GM closes a docked thread from
  the previous conversation, including its transient post source. This does not
  change thread read state or dismiss detached windows or independently tabbed
  threads.
- When a tab switch retires a contextual dock, its channel tab remembers the
  root, viewport bookmark and actual splitter width in memory. Returning to
  the tab restores both panes as one history visit. A positive saved width
  overrides the usual reading width for that return, subject to the screen
  and splitter limits. A pane that no longer fits uses the normal split.
  Explicit thread targets take precedence. A manually closed pane stays
  closed, and a thread already moved to a tab or
  detached window is never taken back. Inactive tabs retain no dock widgets.
- Normal left-click thread navigation from Following/Attention or a post
  automatically opens its parent conversation in the central pane if the
  currently active channel tab is unpinned and its channel differs.
- A pinned central tab remains intact. The right pane may temporarily show a
  thread from another conversation in that exceptional case.
- Middle-click uses the existing independent tab path and **never** changes
  the central channel merely to establish thread context.
- The policy is keyed by the account-qualified channel ID, so channels and DMs/GMs
  share exactly the same behavior.
- Browser Back/Forward must apply the same contextual policy when replaying a
  docked thread: restore its parent conversation before showing the thread,
  including when channel admission completes asynchronously. The temporary
  parent-channel activation is not an additional browser-history destination.
  Forward to another conversation closes the unrelated dock, even if the
  central stack already points to that conversation. Disabled mode, pinned
  central tabs, detached windows and tabbed threads remain independent.
  Restore the saved thread viewport bookmark after the destination is presented,
  without treating this passive history replay as a new permalink jump.

`ThreadSidebarContextPolicy.h` holds the pure decision rules.
`NavigationUiController` owns presentation/lifetime operations.
`MainWindow::openChannelPostForBackend` owns the asynchronous parent-channel navigation
and retains the semantic destination until the channel is ready.
Opening a dock from the sidebar beside its own parent timeline centres and
flashes the root there without taking keyboard focus from the thread.
When a root permalink automatically opens a docked thread, it uses the same
placement. Activating a message or its reply summary
in the parent timeline instead opens the dock without seeking or flashing
that timeline. Explicit replies remain thread targets. History replay,
independent threads and unrelated central conversations keep their viewports.

The Widgets controller uses exactly the same `ViewNavigationSession::Location`
type as the QtCore model, including account identity in thread-parent selection
and bookmark lookups. Legacy restart snapshots inherit the account ID from
their settings partition. Startup history and all widget integration fixtures use the real Account ID.
The permanent MainWindow admits the connected Backends allowed by its active View.
Binding a View never relabels an account ID or adopts an unrelated startup snapshot.
Semantic requests carry their originating Backend through tab routing, thread
placement and asynchronous channel admission. Admission completion includes
both account and channel IDs. Tab unread changes and dock decisions use the
account of the affected destination, not the window's selected server.

## Opening a new tab

Normal left click follows the configured placement policy. A middle click
is the browser-like modifier for opening the semantic target in a tab without
changing the sidebar selection first. This applies to channel/conversation rows,
Following/Attention channel or thread rows, internal Mattermost links in
message text, and the parent-chat link in a thread header. A middle click on the
thread header opens the root in a parent-channel tab. Left click targets the
same post in the parent timeline through normal channel navigation. Both use
`openThreadRootInChannel()` so the reply count cannot redirect the highlight
back into the thread. Permalinks still pass through
`AppNavigationService` so cold-post
resolution and reply-root loading happen before the tab is presented.

Settings → Navigation → General → Threads → **Automatically open threads when navigating to a root message**
defaults to on. The existing `navigation/openUnreadConversationThread` preference
covers first-unread navigation, permalinks and collection jumps, including
Search, Saved and new-tab links. In classic mode, a root with replies opens its
thread automatically when this setting is enabled. Turning it off keeps the
root in its channel. Reply links still target the thread in classic mode.
Inline mode keeps message links in the timeline. Explicit thread buttons
always open the thread. Direct message-body clicks in the timeline use
their own setting.

### Mattermost web URLs

Ordinary HTTP(S) links in message text are offered to `AppNavigationService`
before any browser fallback. A web URL is considered local only when its scheme,
host and effective port exactly match the configured Mattermost server and its
path is inside the configured server base path on a path-segment boundary. Host
substring matches, a different scheme/port, and lookalike base-path prefixes are
external. Keep this classification centralized; link widgets must not duplicate
origin checks.

Canonical `/<team>/channels/<target>`, `/<team>/messages/<user>` and
`/<team>/pl/<post-id>` routes are semantic navigation targets. Channel targets may
be either the Mattermost channel name or channel ID because server-generated URLs
can use either form. Left-click keeps the ordinary navigation path, while
middle-click uses the corresponding `open*InTab()` path. A same-origin URL whose
route is not recognized still falls back to the browser instead of inventing a
new client-side meaning.

Direct thread-row activation may present a tab before its root body is resident; it does not run the
left-click unread-resume query as a loading prerequisite. The ordinary thread source must bootstrap
that cold identity itself, as described in [Thread source](post-sources/channel-and-thread.md#thread-source).

Ordinary semantic navigation also reuses existing tabs. Once a navigation target
has resolved to its canonical `channelId + rootId` destination,
`AppNavigationService` asks the navigation UI to activate an existing matching
tab before continuing the normal semantic navigation pipeline. For channel,
DM and GM tabs, the **Pin tab** action in the ChatArea header menu marks the current
semantic tab as non-reusable. This action remains available when there is only one
tab and the tab bar itself is hidden. The header menu itself belongs to ChatArea so
it is shared by ordinary chats and every thread presentation; navigation-specific
actions such as Pin tab are injected/synchronized by NavigationUiController rather
than making ChatArea mutate the tab model directly.

The same header menu exposes contextual message search. It opens the ordinary
transient Search collection with a prefilled Mattermost `in:` modifier for the
conversation. Threads use their parent channel/DM/GM scope because Mattermost's
message-search syntax has no thread-root modifier.

A tab bookmark is passive revisit state and must never stand in for an explicit
post target. Explicit post/permalink navigation, including `openPostInTab()`,
activates the destination without restoring an older bookmark, preserves the
resolved post context, and then runs the same `MainWindow::openChannelPostForBackend()`
prepare/lock/highlight path used outside tabs. Ordinary tab switching continues
to restore bookmarks silently, without a highlight animation. Explicit
`open*InTab()` requests remain idempotent for the same canonical destination.

## Transient collection history

Saved, Drafts, Recent Mentions (when exposed), and Search remain singleton
transient central surfaces. They are browser-history destinations, not navigation
tabs. Showing one records its semantic collection kind in the process-local
Back/Forward history while the normal chat tab bar stays hidden.

Back/Forward uses the same presentation path as opening a collection. It
hides the tab strip even when a thread tab covered an unchanged main stack.
It reveals the retained `PostCollectionView` without calling its activation
method again, so returning from a search result preserves the query and results. Reopening the same
collection while it is already current updates the current history position
rather than adding consecutive duplicate entries. Pinned messages are excluded
because that collection is embedded in a specific `ChatArea`, not a standalone
central destination.

Collection history must remain orthogonal to tab pinning and session restoration.
A transient collection never consumes or replaces a pinned chat tab, never enters
`NavigationTabsModel`, and is not written to the restart snapshot.

## Passive sidebar refresh must not navigate

The sidebar is a projection of server categories and conversation search.
Category toggles apply immediately. Each category sends one collapse or
expand request at a time. Further clicks update the desired state. When
the request completes, the client sends any outstanding change using the
current membership. A failed request rolls back only if no newer click
superseded it. The server's echoed category never replaces local edits.
Removing a row leaves the current page, its history and its draft in place.
If the row returns, reconciliation restores the highlight without activating
the page again. Explicit navigation can reopen an existing page by channel ID
while its row is absent.

`SidebarService` supplies membership and order. `ChannelTree` reconciles
rows incrementally, retaining existing items across sorting and category
moves. The search projection hides regular DM/GM rows outside the results
and materializes additional matches from the conversation directory as
needed. The main window applies visibility filters to the rendered tree.
Structural reconciliation waits until any active sidebar drag finishes.

Reconciliation blocks intermediate tree signals and restores the final
selection synchronously because `takeChild()/insertChild()` can temporarily
select a neighbour. `ChannelTreeSearchActivationTest` checks row identity,
selection, actual chat activation, search visibility, removal and return
of the active row, and reuse of the existing page without a row.

## Restart restoration

`NavigationUiController` saves a versioned semantic session through `MLOptions`,
scoped by server URL and login user ID. It records tab order, each tab's pin
state and the active tab, the ordinary central chat, docked threads and the
visible dock selection, and detached threads with their window geometry.
Browser Back/Forward history and transient collection/search surfaces are not
persisted.

Startup waits for channel memberships, team channels and rendered sidebar
category snapshots from the existing startup requests before replaying the
session. If initialization fails, the previous snapshot remains intact until
initialization can complete. Missing/inaccessible channels are skipped.
Channel population responses retain a `QPointer` to their original team;
replacing the team snapshot invalidates outstanding responses, including their
startup-counter completion. A late response must not mutate a replacement team
with the same ID or access the removed QObject. The startup counter is reset
for each new team snapshot. Qt 5.15.3 exposes this race in successive session
fixtures because HTTP completion order differs from newer Qt versions.
Presentation moves reuse the usual tab/dock/window ownership paths. The
snapshot is debounced after navigation/viewport changes and saved synchronously
when saving the main window or quitting; widget teardown must not replace it
with an empty session.

A viewport bookmark stores a post identity, never an estimated ordinal. A view
at the newest edge stores no post bookmark and resumes at the live edge.
Cold bookmarks resolve their bodies through `PostRepository` and use the quiet
viewport navigation path, without permalink highlighting. While a bookmark is
being resolved, it remains the saved identity and suppresses viewport read
acknowledgement of an incidental initial position. User scrolling or explicit
post/newest navigation cancels that pending restoration. Failed bookmark loads
leave the chat usable at its normal initial position.

## Extension point

A future collection feature should first decide whether it is a retained
transient destination or a true tab target. Retained transient destinations join
the typed Back/Forward history described above. A genuine tab target requires a
new `NavigationTabsModel` destination kind and explicit pin/reuse/session rules;
do not smuggle collection widgets into channel-tab entries or add another
top-level tab widget.

Navigation services are owned and discovered through their live Backend/MainWindow QObject children.
A process-static map keyed by raw owner addresses must not retain services after owner destruction:
a later session or integration fixture can reuse the same address.

Record sidebar channel navigation on successful page activation. A mouse release
can also toggle a category or finish a drag without opening a channel.
Deferred recording must still refer to the same channel page and central
surface, so a later thread activation keeps its place and history.

## Shared View presenter

The navigation controller can bind an exact account-qualified View session and
admit several authenticated Backends into one central surface. Tab restoration
reconciles destination deltas rather than replacing the tab bar or its model.
An unavailable account retains semantic tab/bookmark state without presenting a
chat from a different account. A new View does not inherit another View's tabs.
The old single-account settings format is never written for a shared View.
Account startup data and notification routing are independent of the window.
The unbound navigation snapshot tests retain the legacy restart format until
account-qualified View persistence is implemented. Their readiness gate lives
in the test fixture, not MainWindow; all Backends attach through the same
account registration path.

## Durable View snapshots (2026-11-25)

The AccountManager restores versioned `navigation/views/<viewId>` snapshots
before opening connections. These snapshots contain account-qualified tabs,
pins, semantic post-relative viewport anchors, Back/Forward, the right-hand
thread and detached thread window geometry; they contain no credentials,
Backend or QWidget pointers. A dated migration imports the former
`navigation_session/<server-user-hash>` v1/v2 snapshots into the active View
only after verifying the saved account's server/user identity. Legacy keys are
retired only after a healthy write of the new snapshots. Disconnected accounts
retain their semantic destinations and detached windows are admitted when the
corresponding account catalog becomes available. Detached windows for the same
thread in different Views remain distinct presentation objects.

The old unbound restart fixture path is temporarily retained until its tests
are rewritten to use the same View-owned persisted format. It is not used by
production windows. The QtCore snapshot test also links the dated migration
implementation to exercise the actual import path.

Semantic route resolution in `AppNavigationService` uses an optional frontend binding: the existing-destination activator is scoped to a weak QObject owner, and external links are emitted as data. Desktop `MainWindow` binds those signals to its existing presentation controller and browser adapter. The resolver does not include Widgets or launch a browser itself. Failed channel membership checks and post or thread lookups report through `navigationFailed` only while the request generation is current.

### Comfortable width of the right-hand pane
With automatic window resizing enabled, opening a dock in a normal window
preserves the actual current channel pane width W. The added dock width is
the smaller of W and the configured Bubble reading width including pane chrome
(subject to the dock minimum). Add the splitter handle and preserve the sidebar
width via its zero stretch factor. Do not move the main window. Where the
window system exposes global frame coordinates, cap the frame to the horizontal
space remaining on the original screen to the right of its left edge. On
Wayland, where global window positions are unavailable, use the original
screen's available width as the best portable cap; the compositor controls
placement. The limit is captured before the dock is shown and excludes native
frame extents when applied to the client width. If growth is limited, keep the
channel as close to W as possible while respecting the dock minimum; give any
surplus space to the channel, not the thread. The top-level layout's minimum
size takes precedence if the available space is too small.

Closing the dock shrinks a normal window to the actual width of the
remaining channel pane, even after manual splitter movement. Never enlarge
on close or shrink below the top-level layout minimum. A manually collapsed
dock does not trigger resizing. Replacing an already expanded dock preserves
manual splitter geometry. Session and View restoration (including deferred
docks) do not request geometry changes, preventing repeated window growth
on restore. Detached and tabbed threads keep their existing behavior.

On Wayland, closing a transient profile can return focus after the dock
has already closed. KWin can include the expanded size in that activation
configure. If the first native resize reverses the exact shrink, reapply
the target once outside resize event delivery. A different size or a new
dock cancels recovery. Test the settled width after focus returns, since an
offscreen test or a synchronous width check misses this transition.

`Settings → Navigation → General → Thread sidebar → Resize window when opening and closing threads`
(`navigation/threadSidebarResizeWindow`, enabled by default) controls
automatic main-window geometry changes. With it disabled, or when the
window cannot be resized (e.g. maximized/fullscreen/minimized or restoring),
dock opening uses the configured chat font and Bubble reading-width
(currently shared by Modern) to derive the comfortable pane width. The
dock gets that width when both panes fit, otherwise the current space is
split equally subject to widget minima. The option is read at each
open/close transition and does not immediately resize an already open window.

- The explicit Open thread affordance (including the reply summary) toggles only an already visible matching dock, with account/channel/root identity checked. Other semantic navigation (permalinks, history, queues, double click, and explicit tab opening) keeps its existing activation semantics. Closing reuses normal dock retirement and records the remaining central page; the existing contextual navigation test exercises repeat, reopen and switch (#507).

- Header copy-link actions (including the desktop title context menu) distinguish the semantic channel from a thread root. Both frontends use the existing universal post redirect permalink for a thread, without requiring the root to be cached or a team slug to be available. Sidebar channel actions continue to copy channel links.

## Local conversation aliases

In **Settings → Appearance → General → Aliases**, choose where aliases appear.
In the channel or thread menu, choose **Add alias…** or **Edit alias…**.
Clear the field and select **OK** to remove one alias. Turning off **Enable aliases**
hides alias actions across all menus. Individual display options leave editing
available. **Underline aliases** adds a dotted line that becomes solid on hover.

Desktop aliases live in the local settings map `aliases/local`, scoped by
stable account ID, channel ID and optional thread root ID. They never replace
server names, post bodies, search keys or navigation destinations. Disabling
aliases keeps saved names intact. The editor saves a
trimmed name, or removes it when an empty edit is accepted. Clear all aliases
covers every local account, including offline accounts, and takes effect only
after confirmation and acceptance of Settings.

Aliases are enabled by default everywhere except the channel header.
Activity rows and tabs prefer the exact thread alias, falling back to the
parent channel alias within the same account. Right-clicking an Activity
thread opens the thread menu. Editing its alias and copying its link both
target that root, even when the displayed alias belongs to the parent.
A thread header keeps its parent link after
the optional thread alias. A thread tab with an alias omits the parent name.
Otherwise it shows the thread icon and “in” followed by the parent name or
alias. Hover reveals the original text even when distinction is disabled.
The thread icon reads selection directly from the tab bar during painting.
Keyboard navigation can block `currentChanged` to avoid re-entering navigation.

The account alias service reads a shared local store. A single edit identifies
its account, channel and optional root. Views repaint matching visible rows
and reuse existing tab attention state. Bulk reset and display option changes
can refresh the entire affected view. Resolving aliases and showing tooltips
use local data only. A thread tooltip uses the Activity first-line preview
(up to 120 characters). When the channel is unavailable, tabs retain their
saved server label, with the thread marker rendered once by the tab bar.

### Retained page icons

Channel pages keep their actions while in the background. Symbolic icons store
the SVG path and palette colors on each action. The icon engine tints the
requested size and mode on demand using the shared, bounded SVG raster cache.
Palette changes still refresh the action icons. Switching tabs requires no
network access for these resources.
