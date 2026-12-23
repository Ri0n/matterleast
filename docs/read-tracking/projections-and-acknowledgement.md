# Read tracking: projections and server acknowledgement

> Part of [Following, Attention and read tracking](../following-attention-read-tracking.md). Read the landing page first and load this file only when this area is relevant.

## Following and Attention are projections, not read engines

The complete Following queue/activation contract lives in
[Following behavior](../following.md). This document owns only the read-state and
server-acknowledgement aspects shared with Attention.

Both views use the same `FollowingModel::Entry` objects and therefore the same
`ResumeState`, `firstUnreadPostId`, and read-through boundary.

Following is the broader queue. It contains followed threads and unread direct /
group conversations represented by the model. Attention filters that same model
to entries for which `requiresAttention()` is true. A muted parent conversation
does not suppress a real followed thread from Attention; explicit follow state is
stronger than channel mute for that thread's unread projection. Synthetic
thread-shaped entries remain suppressible by mute.

The activation path may choose a destination from the cursor:

```text
FirstUnread -> navigate to firstUnreadPostId
AtEnd       -> present the conversation/thread
Unknown     -> ask the server/current model for a useful resume target
```

That cursor lookup applies when entering/re-entering a semantic destination.
Repeated activation of the same Following/Attention **conversation** row while
that channel is already the active channel is presentation-only: it must keep the
current viewport rather than reinterpret the same row as a "next unread" button.
If the user leaves the channel and activates the row again, the current resume
cursor is resolved normally. Followed-thread navigation keeps its existing resume
semantics because a thread is an ordered unread-reply domain of its own.

The activation path must not clear unread counters or synthetic mention entries.
A selected row may be retained temporarily so the item does not disappear under
the pointer while the model refreshes; retention is UI-only and must not create
an independent read state.

Restoring a saved viewport is also passive navigation. While its cold post
bookmark is unresolved, `ChatLogWidget` suppresses read observations from the
incidental initial viewport; normal lower-edge tracking resumes after positioning
or cancellation. See [restart restoration](../navigation-tabs.md#restart-restoration)
for persistence and cancellation ownership.

This is an important invariant: **Following and Attention must never differ in
what counts as read.** If clicking the same semantic entry in one projection
changes unread state while the other does not, the implementation is wrong.

## Visible Attention feedback when a window gains focus

When the main window is activated (including taskbar restoration), only the
currently visible channel and docked thread panes are inspected. Detached
thread windows are inspected independently when their own window activates.
Hidden tabs, nonmaterialized posts and off-viewport history are untouched and
do not trigger network requests.

Materialized unread posts belonging to the current Attention projection play
the standard three-second post-background navigation animation, without focus
changes or scrolling. A synthetic mention matches its exact root-post ID;
followed threads and DM/GM conversations use their local first-unread or
read-through boundary, falling back to authoritative last-viewed timestamps.
Unknown boundaries must not flash arbitrary historical posts.

After each animation completes, the existing viewport read engine is asked to
re-evaluate the post *if its lower edge remains visible in the active window*.
A partially displayed tall post or an offscreen unread tail cannot acknowledge
an entire Attention conversation/thread entry. An explicitly mentioned root
post has its own synthetic Attention entry, which can be removed individually
after its lower edge was visibly consumed, without marking the whole channel
read. The model retains its existing unread watermark and server acknowledgement
contract; Attention removes acknowledged entries, except for its existing
selected-row retention policy.

Attention animations are owned by the concrete chat viewport, not by a post
that can outlive its current presentation. The temporary animation tracking
context must be invalidated on source replacement and destroyed in
`ChatLogWidget::~ChatLogWidget()` **before** `LongListWidget` or `QWidget`
destroys child post widgets. Connecting a post's `destroyed()` directly to
`ChatLogWidget` is unsafe here: Qt's receiver auto-disconnect happens in
`QObject::~QObject()`, after derived class members (including any `QSet`
used by the callback) have already been destroyed. Late animation completions
must also check the separately invalidated context before consulting the
viewport or read cursor.

## Thread snapshot refresh policy

`FollowingModel` keeps a shared server snapshot of followed CRT threads. Refreshing
that snapshot is not free: `ThreadFollowService::queryFollowingThreads()` first
requests the normal followed page and then requests the authoritative unread
snapshot before merging them. A refresh therefore normally means at least two
HTTP requests per team.

The 300 ms `threadRefreshTimer_` is a **single-shot debounce**, not a periodic
polling timer. It should only be scheduled when an event can make the CRT snapshot
stale, for example:

- initial/team population or WebSocket reconnect;
- follow/unfollow membership changes;
- incoming thread replies or root mentions that may affect Following/Attention;
- completion/failure of an explicit CRT read acknowledgement that needs server
  reconciliation.

## Channel-scoped activity

A local view, a partial checkpoint, its server echo and manual read actions affect one
channel. ConversationsManager updates its unread candidate index before notifying
observers. Activity and the tray resolve those IDs against current storage and apply
the normal read, mute and membership rules. Ordinary category membership is indexed
when categories change. Direct lists still apply their history limit and search rules.

FollowingModel updates only that channel’s conversation row. A channel acknowledgement
can also remove its synthetic mentions through the acknowledged boundary. It preserves
other conversations, manual markers newer than the explicit acknowledgement, and real
followed threads. A channel view does not request a CRT snapshot.

A nonempty channel ID on FollowingModel::changed scopes the notification to that channel.
Account catalog initialization and resets can rebuild all conversation rows. A full
thread snapshot replaces the thread projection independently. Both use an empty ID.
The Channels tree updates existing occurrences. A DM/GM can also displace a conversation
at the visible list limit, so the direct directory may need reconciliation.

If a future event handler schedules a refresh, it should be because the thread
snapshot itself may have changed, not as a generic way to make the sidebar catch
up after any read-state event.

## Thread end and server acknowledgement

A followed thread can only be considered fully read when the lower-edge cursor
reaches its real newest post. For `ThreadPostSource`, being at the last logical
index is not enough while navigation placement is provisional. The last post
must also have an authoritative source position:

```text
read post is source itemCount - 1
AND
ThreadPostSource::isPostPositionAuthoritative(readPost.id)
```

When that condition is true, `observeReadThrough()` reaches `AtEnd`. If the
thread still carries unread replies/mentions, `FollowingModel::markThreadRead()`
performs the Mattermost CRT acknowledgement. The model clears the local unread
state optimistically and uses `readAcknowledgementPending` /
`readAcknowledgementAt` while reconciling the following thread snapshot.

The acknowledgement watermark is a **server-timeline post boundary**. It is taken
from the `readThroughCreateAt` of the authoritative tail that was actually read
(with the entry's server `lastReplyAt` only as a defensive fallback). It must not
be based on the client's wall clock: CRT snapshots compare their server
`lastReplyAt` against this watermark, and even small client/server clock skew
would otherwise make a stale snapshot look like a genuinely newer reply and
resurrect an already-read Attention item.

A stale snapshot at or before the acknowledgement boundary must therefore not
resurrect unread state, while a reply with a later server post timestamp must.

```mermaid
sequenceDiagram
    participant V as ChatLogWidget
    participant M as FollowingModel
    participant T as ThreadFollowService
    participant S as Mattermost server

    V->>M: observeReadThrough(latest lower-edge-visible post, authoritativeTail)
    M->>M: FirstUnread / Unknown / AtEnd
    alt AtEnd and thread still unread
        V->>M: markThreadRead(teamId, threadId)
        M->>M: clear unread locally + watermark = readThroughCreateAt
        M->>T: markThreadRead(...)
        T->>S: CRT read request
        S-->>T: result
        T-->>M: completion
        M->>M: refresh/reconcile thread snapshot
    end
```

## Channel end and server acknowledgement

Normal channel timelines use the same lower-edge cursor. When the cursor reaches
the logical tail of the root-post source, the channel is locally marked viewed
through `SidebarService` and acknowledged to the server through
`Backend::markChannelAsViewed()`. Its channel-view request always advertises
`collapsed_threads_supported: true`, independently of the user's CRT preference:
the server checks that preference itself. Without this capability, Mattermost
can mark **all** followed threads in the channel read when acknowledging its
root timeline. In particular, navigating to a single Activity thread may also
expose its parent channel tail; that channel acknowledgement must not consume
unrelated thread unread counters.

The sidebar is a projection of that shared activity model, not a second read
state. Per-channel `channelActivityChanged` updates one row immediately.
A bulk `channelActivityReset` (for example after CRT mode/counter
reconciliation) must refresh unread **and mention** roles for every currently
materialized channel row. Otherwise the model can already be read while a stale
bold row remains visible; a later tail read may legitimately skip a redundant
server acknowledgement and therefore never repair that stale presentation.

Direct and group conversations follow the same unread domain selected by
`ChannelActivityTracker`. With Collapsed Reply Threads enabled *and* both
membership/channel root counters available, the parent conversation contains
root posts only for unread/resume purposes. A hidden reply belongs to its thread
entry and must not keep the parent DM/GM unread. The main root source therefore
uses `last_root_post_at` as its acknowledgement watermark; reading a thread
advances/acknowledges only that thread.

The authoritative unread-thread snapshot must therefore include DM/GM threads.
When Mattermost's team-scoped thread API is queried across multiple teams, fetch
DM/GM threads with exactly one team request and exclude them from the remaining
team requests. Otherwise a direct-thread reply can fall out of Attention entirely
(parent DM uses root-only unread counts while the thread snapshot omits direct
threads), or the same DM/GM thread is redundantly fetched for every team.

When CRT is disabled, or root counters are unavailable, replies still belong to
the parent channel unread domain. In that compatibility mode DM/GM keeps the
whole-conversation rule: the acknowledgement watermark is `last_post_at`, and
reading the actual newest reply may also consume the conversation-level unread
state.

```mermaid
flowchart TD
    A[Latest lower-edge-visible post] --> B{Thread view?}
    B -- no --> C{At root source tail?}
    C -- no --> D[Advance local cursor only]
    C -- yes --> E{DM/GM?}
    E -- no --> F[Mark channel viewed]
    E -- yes --> G{CRT root-count unread domain?}
    G -- yes --> H{Read post reaches last_root_post_at?}
    H -- yes --> F
    H -- no --> D
    G -- no --> I{Read post reaches last_post_at?}
    I -- yes --> F
    I -- no --> D
    B -- yes --> J{Authoritative thread tail?}
    J -- no --> D
    J -- yes --> K[Mark thread read]
    K --> L{DM/GM and replies belong to parent?}
    L -- yes --> M{Read post reaches last_post_at?}
    M -- yes --> F
    M -- no --> N[Thread acknowledgement only]
    L -- no --> N
```

## Events that trigger re-evaluation

The read cursor should be re-evaluated whenever geometry or semantic source state
can make a different lower edge visible. `ChatLogWidget` currently schedules an
update from visible-range changes, materialized-range changes, user viewport
changes, source insert/remove/range/body changes, post geometry changes, and
navigation finalization. Showing or re-presenting an already-open view may also
request one re-evaluation so a viewport that is already at the tail is not missed.

A live append while sticky-bottom is active is specifically covered by this rule:
logical tail growth, concrete row materialization, and final measured geometry
must result in a re-evaluation after the bottom anchor has been restored. No user
input event is required after the append.

These are **triggers to inspect the viewport**, not proof of reading. The geometry
rule remains the only proof.

## Synthetic root mentions

A root post that mentions the current user can temporarily appear as a synthetic
thread-shaped Following/Attention entry before the shared thread snapshot has a
real CRT object for it. Synthetic entries obey the same rule as every other
entry: clicking one only navigates to the post. It must not be consumed on click.
Once the containing channel is genuinely acknowledged as viewed, local model
reconciliation removes the synthetic mention without requiring a full followed-
thread refetch.

A server unread-mention count without a known post ID is **not**
a concrete Attention destination. Following/Attention must not fabricate a
channel-level mention and then navigate to the channel's first unread post:
that post may have no mention at all, and clicking it cannot consume the
unresolved mention counter. A synthetic Attention entry is created only when
the server's posted event identifies this user among the mentioned IDs and
the exact root-post ID is known. If only an aggregate count is available,
we retain that state in `SidebarService` until concrete post identities
are retrieved through an appropriate authoritative mechanism.

The Mattermost `posted.data.mentions` field is a JSON-encoded array of **user
IDs**, not a per-recipient boolean. The string `"[]"` is nonempty, and a
nonempty array may mention another user. Resolve `currentUserMentioned` against
the logged-in user's ID before caching or announcing a post.

Unread's Channels source remains independent of Attention entries. It keeps
the channel while `SidebarService::isChannelUnread()` is true, whether
or not a mention is known. A thread reply only affects the parent channel's
unread state in the legacy all-post-count domain; with CRT enabled and root
counters available, reply unread and mentions remain in the thread domain.

## Invariants for future changes

Do not add a second read state machine around navigation. In particular:

- do not mark a post/channel/thread read because an item was clicked;
- do not mark it read because navigation or highlighting succeeded;
- do not treat materialization by itself as reading;
- do not use `isAtEnd()` alone as a substitute for checking the concrete newest
  post lower edge;
- when sticky-bottom was active before a live tail append, preserve bottom through
  logical growth and real-height measurement, then re-evaluate the new concrete
  tail; if its lower edge is in the viewport, it is read without another gesture;
- do not add per-Following or per-Attention **read** state; presentation-only
  selection/last-activated identity is allowed only to distinguish a repeated
  click from entering/re-entering a semantic destination;
- do not add `explicitReadPending`, `threadReadPending`, or equivalent navigation
  intent flags to decide whether viewport content counts as read;
- do not let back-scrolling regress the semantic high-water mark;
- do not convert a missing cached next-post identity into `AtEnd` unless the
  source tail is proven;
- keep read identity semantic (`create_at`, `id`), not tied to a provisional
  logical index;
- compare CRT acknowledgement/snapshot ordering only on the server post timeline;
  never compare server `create_at` / `lastReplyAt` values with client wall-clock
  time;
- do not use `onChannelViewed` as a generic trigger for a full followed-thread
  snapshot; local channel read projection and CRT snapshot freshness are separate
  concerns;
- put changes to the read definition in `ChatLogWidget` and changes to resume /
  shared projection state in `FollowingModel`, rather than duplicating logic in
  sidebar views.

If future behavior conflicts with this document, either the code is a regression
or this contract must be deliberately changed in the same PR.

`FollowingModel::observeVisiblePost` now owns shared semantic channel/thread acknowledgement decisions after the frontend has established the actual lower edge and applied its view-local gate. Partial checkpoint selection and thread/channel mark-unread routing are shared as well. `ConversationsManager::acknowledgeChannelRead` uses its current session, and does not acknowledge while detached. Physical visibility, debounce and request generations are still in the desktop adapter.

## Explicit Activity bulk read

The confirmed double-check action is an explicit exception to viewport-only reading. Both frontends dispatch through `SidebarQueueSources` using a fresh unread projection for the active View and source filters, independent of temporary text search and retained selection. Channels are deduplicated per account and use the same batch endpoint as category read. A synthetic root mention is acknowledged through its parent channel; real CRT threads use their known server reply watermark separately. Disconnected sessions are not written to. An older batch response must not consume newer channel activity. Partial failures are reported; the ordinary viewport-read policy remains unchanged. CI and real-server verification pending.

## Individual roots read in a thread

With CRT root counters, an authoritative foreign root whose lower edge is visible in its active thread discounts one parent unread by ID. Replies, navigation and offscreen roots provide no such evidence. The account tracker keeps these IDs locally for the membership epoch. It does not send a parent view, advance the parent cursor or infer mention ownership from aggregate counts. A new session can therefore show the server count again.

Keep the original contiguous span for locating the first unread. Skip known read IDs only after locating that boundary. A viewport cursor, membership advance or partial checkpoint covering a root must not deduct it twice. Explicit unread resets and full channel reads supersede the local exceptions. Legacy all-post counting is unchanged.

Live roots may arrive before the server publishes a new total. The tracker
maintains a lower bound on the root total from newer live deliveries. It keeps
their IDs until the total catches up, including ties at the snapshot boundary
so out-of-order events and duplicates remain distinguishable. Replies
cannot extend this span. Activity can drop the last unread root without a
channel view even when the server counters still match.

Activity conversation navigation excludes the same IDs from cached resume
targets and the server unread window. The window grows by one slot per
exception up to one page, without an extra unread request. Apply the current
exclusions when the response arrives, including manual rewinds. If the window
is exhausted, show parent context instead of opening a sparse cached tail.
Other unread roots remain eligible, including
those older than a root already read in its thread. Normal post links and
explicit thread navigation keep their original targets.

### Partial history and bulk reads

A server post can have an estimated position inside a navigation window.
Until that position is exact, keep the unread span from membership or the
latest checkpoint, minus individually read roots and the contiguous loaded
roots observed after the channel watermark. A provisional last row cannot
acknowledge the whole channel. The number of logical
slots after the cursor can change when the window expands.

An Activity channel may have no Following entry. Compare the unread response
with the channel's current read boundary before navigating. A partial read
must never rewind a newer bulk acknowledgement. If the partial request
finishes later, repeat the full acknowledgement only while the channel tail
is still covered. Explicit mark-unread actions can still move backwards.

On desktop, repeated layout notifications for the same observed message
must not restart the 1.5 second checkpoint delay. A failed request backs
off for 3 seconds once. The local badge does not wait for this timer.

### Latest response

Activity order controls presentation only. A reply can bring a starter into
view without establishing its chronological neighbors. Track direct root
records from mixed history and live delivery in creation order. A partial
checkpoint needs a covered cursor and a strictly later successor. Defer it
across missing coverage or an ambiguous timestamp tie. Never use the next
display row as the server marker. Reevaluate visible rows when cached positions
gain confirmation, even if their display order stays the same.

Full acknowledgement, badge clearing and checkpoint repair require the last
confirmed root by `(create_at, id)` at `last_root_post_at`. An earlier root
with the same timestamp does not qualify. In DMs and group messages whose
unread domain includes replies, the root must also reach `last_post_at`.
Use the same chronological test for checkpoint retries. An old starter with
a recent reply can occupy the bottom of the list while progress is partial.

For the local badge, walk resident roots back from the covered cursor to
the channel watermark, stopping at missing bodies. Deduct individual reads
once and keep the full span for locating the unread boundary.
