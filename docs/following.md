# Following behavior

This document is the normative contract for the **Following** sidebar view.
It describes which semantic rows exist, how they are ordered, where activation
navigates, and what repeated clicks must do.

Read detection itself is defined separately by
[Following, Attention and read tracking](following-attention-read-tracking.md).
Following consumes that shared state; it is not allowed to invent a second read
state machine.

The old **Following** sidebar tab is now labelled **Unread** (issue #277).
Its **Following** checkbox still projects this exact queue without modifying
membership or navigation. Its additional **Channels** and **Muted** controls
are presentation filters described in [Sidebar Unread mode](unread-mode.md).
The Unread view merges sources by stable channel/thread key; it must not
overwrite followed-thread entries with channel rows or create a second
Following/read state owner.

## Channels history ownership

The desktop Channels tree consumes the same account snapshot and manual
attention as Following. Its additional read history is session-local summary
data. These rows never become read cursors or Attention entries. Activity
keeps its own temporary scroll cursor and reset lifetime. A history page
notifies the tree separately from the global Following snapshot.

Hidden is the default. Only the Channels tree activates the account's
projection. Activation builds both indexes from the existing snapshot without
a refresh. Hiding drops indexes, event observers, timers, branch rows and
history, including pending tree callbacks. The toolbar switch remains visible.
Activity uses its ordinary multi-team cursor directly when hidden. A request
already shared with Activity may complete for Activity only. An edit or
deletion cannot initiate a tree refresh. While active, a deletion also excludes
the root from any older in-flight snapshot.

With the tree active, FollowingHistory shares continuation requests by account,
team and boundary.
Both views join an in-flight request at the same boundary. Completed pages
keep ordered IDs and continuation metadata while their rows are retained.
A bounded short page can satisfy Activity, which resumes from the last
returned root to reach older data. Activity consumes at most 25 rows per
team per step. A reset of one view preserves the other view's rows.
Recovery and team order changes retire pending reads and page boundaries.
Only the failing account pauses history. Reconciliation reports channels
losing their last stale root even when no new page is needed.

The channel projection looks up recent and historical roots by channel.
Switching threads invalidates the previous and new parents. A full snapshot
replacement rebuilds the indexes. Visible expanded titles resolve author
names from local profile and directory caches during paint. Expiry uses
the last sweep boundary independently of the latest visibility request.

Only All mode with read rows enabled requests continuations, after a 400 ms
delay. Skip teams with no eligible non-inline channels or direct conversations.
Collapsing a branch only changes local presentation. Continue the recent
cursor for visible teams and the first team for
direct coverage. Pages use low priority, 100 rows, no extended participants,
and a server `since` filter. The client checks timestamps as membership
changes can also satisfy that filter. The server's strict timestamp cursor
may omit ties across pages. Keep the last successful page on failure.
Cycle back to All to retry. No history polling or per-row lookups are needed.
A newly followed old root missing from the recent snapshot can require one
targeted summary request. The 60-day tree cap does not restrict Activity
paging, unread synchronization or subscription maintenance.

### Checking the hidden view

Run `sidebar-right-click-test hiddenThreads -style fusion` with the offscreen
Qt platform. The fixture compares row bounds and pixels before and after
activation. It also reports frame hashes and median batch times for painting,
pointer movement and Following updates on 1,000 channels and 5,000 roots.
For a comparison with the revision before this feature, copy
`tests/SidebarThreadFixture.h` into that checkout, include it in
`SidebarRightClickTest.cpp` and run the same slot with only the seed and
first checkHidden call. Use identical Qt, compiler flags, fonts and display
settings. Timing is diagnostic, not a portable pass threshold.

## Purpose

Following is a queue of conversations and threads the user may want to return to.
It is broader than Attention:

- **Following** shows the shared queue, including followed threads that are
  already read and conversation rows that currently belong in the queue.
- **Attention** is a filtered projection of the same `FollowingModel` entries
  whose `requiresAttention()` is true. Channel mute suppresses conversation and
  synthetic-attention rows, but it does **not** suppress an explicitly followed
  unread thread.

A Following click is **navigation**. It is never proof that a message was read.

## Semantic model and ownership

`FollowingModel` is the single semantic owner. `ChannelQuickList` renders
Following inside the Activity tab. The view may keep short-lived presentation state (selected key,
retained row geometry, last activated key), but must not own unread/resume truth.

Stable row identity is:

```text
conversation: c:<channelId>
thread:       t:<threadId>
```

An `Entry` contains, among other metadata:

```text
kind                 Conversation | Thread
channelId
threadId
lastReplyAt
attentionSince
unread / unreadReplies / unreadMentions
resumeState          Unknown | FirstUnread | AtEnd
firstUnreadPostId
readThroughPostId
readThroughCreateAt
```

The semantic read cursor is owned by `FollowingModel`; the selected item in the
tree is not a cursor.

## Which rows appear

### Conversation rows

Conversation rows are created from channel unread/manual-attention state.

Normal DM/GM behavior:

- an unread DM/GM is represented in Following;
- once it is fully read and no longer requires queue membership, it disappears
  from the shared model;
- the selected row may remain visible briefly as a **presentation-only retained
  row** so it does not vanish under the mouse during the click that consumed it.

A public/private channel is not generally a persistent Following conversation.
It can be projected there when an explicit local/server-backed **Mark as unread**
creates manual attention for that channel.

Muted conversation rows are not shown unless manual attention explicitly owns
the local projection according to `FollowingModel`. This mute rule does not
apply to a real followed thread: following is an explicit user opt-in, so an
unread followed thread remains in Attention even when its parent channel/DM is
muted. Synthetic thread-shaped mentions are not explicit follows and remain
subject to mute suppression.

### Thread rows

Thread rows primarily come from the Mattermost CRT followed-thread snapshot.
They remain in Following when read because "followed" is membership, not just
unread state.

DM/GM threads are part of the same CRT domain. The shared snapshot must include
them as well: with collapsed reply threads enabled, a parent DM/GM conversation
uses root-only unread counts, so an unread reply inside a DM/GM thread is
represented by the thread entry rather than by the parent conversation row.

A root mention can temporarily create a synthetic thread-shaped entry before a
real CRT snapshot contains that thread. The synthetic entry is replaced/reconciled
by the shared model; Following must not build a parallel synthetic store.

Unfollowing a thread removes its normal followed-thread membership.

## Presentation text

Thread rows may show a compact message snippet in the row label. Their tooltip must never expose the
entire message body: it contains only the first source line, trimmed and capped to the same compact
snippet length. Following and Attention share this presentation helper so a multiline or very large
post cannot create a screen-sized tooltip.

## Ordering

Inside the Unread tab, Following entries participate in a **three-tier**
priority order: unread Following first, unread Channels and Muted mixed
chronologically second, and read Following last. See
[Sidebar Unread filtering](unread-mode.md#unread-tab-issue-277).

Unread Following rows sort by descending `attentionSince` when available,
otherwise `lastReplyAt`. Read Following rows sort by descending
`lastReplyAt`. Stable semantic keys break timestamp ties.

A selected conversation can remain briefly in the projection after its
unread state disappears, solely to keep a stable target for activation.
It then sorts with **read Following** (not with unread entries); retention
must not preserve its former unread priority or extend its resume cursor.
Channels/Muted-only entries do not gain Following membership via retention.

## Resume cursor

The shared model maintains a monotonic read-through boundary:

```text
readThroughCreateAt
readThroughPostId
```

and one of three resume states:

| State | Meaning | Activation when entering/re-entering |
| --- | --- | --- |
| `FirstUnread` | a concrete next semantic post is known | navigate to `firstUnreadPostId` |
| `Unknown` | local cache has no next identity, but source end is not proven | ask server/current model for a resume target; never guess AtEnd |
| `AtEnd` | authoritative tail has been consumed | present the conversation/thread without a post jump |

Viewport read progress may advance `FirstUnread` while the user is looking at
the destination. That is expected. It does **not** mean the selected Following
row has turned into a "Next unread" button.

## Conversation activation contract

For a conversation row, distinguish **enter/re-enter** from **repeat activation**.

### First activation / re-entry

If the destination is not the same currently-active Following conversation:

1. `FirstUnread` → open that post. The default-enabled
   `navigation/openUnreadConversationThread` preference controls whether a
   root with replies opens its thread automatically when entering an unread
   conversation row. When disabled, navigate to the same root in its parent
   channel instead. An actual reply still opens its own thread in legacy
   unread mode. [Message links and collection jumps](navigation-tabs.md)
   share this preference. Explicit thread rows and history are unaffected.
2. `AtEnd` → open/present the channel without repositioning to a post.
3. `Unknown` → resolve a server/model resume target.
4. A server target at or behind local `readThrough` is stale and must not move
   the user backwards.

This remains true even if the channel is already visible for some other reason:
the first activation of the Following row is a semantic navigation request and
must honor its resume target.

### Repeated activation of the same already-open row

If all of the following are true:

- the same conversation Following/Attention row was already activated;
- its channel is still the active channel;
- the destination is a conversation, not a thread;

then another click is **presentation-only**:

```text
same Following row + same active channel
    -> present/refresh current channel
    -> preserve current viewport
    -> do not resolve mutable FirstUnread again
```

Why: viewport reads can advance `firstUnreadPostId` while the row remains
selected. Re-resolving it on every click would make one visible row behave as a
"Next unread" button and walk the user down the channel on repeated clicks.

If the user leaves that channel and later activates the Following row again,
that is re-entry and the current resume cursor is resolved normally.

The presentation-only repeated-click identity must be cleared when selection/tab
context is released or external navigation takes ownership. It is not persisted
and is not read state.

## Thread activation contract

Threads deliberately do **not** use the conversation repeat-click preservation
rule.

A followed thread is an ordered unread-reply domain:

- an online activation with a pending manual reply marker opens that exact reply
  before consulting the server timestamp, which may predate the rewind;
- synthetic root mention → navigate to the root post and request thread snapshot
  reconciliation;
- `AtEnd` → present the thread;
- otherwise resume after local `readThroughCreateAt` when available, falling
  back to server `lastViewedAt`;
- `firstUnreadPostId` is a fallback concrete target when known.

Following thread presentation may preserve an already-open thread surface where
the navigation API requests that behavior, but the thread's semantic resume
sequence remains authoritative.

## Mark as unread

Mark as unread is server-backed and also creates a local manual marker so the UI
does not wait for a round trip before projecting attention.

Important distinctions:

- marking a post unread establishes a semantic unread boundary;
- the read cursor still advances only from the concrete viewport lower-edge rule;
- navigation/highlight alone does not consume the marker;
- if the marked post was already visible when Mark as unread was invoked, the
  `ManualUnreadVisibilityGate` requires its lower edge to leave and re-enter
  before it can be consumed immediately;
- for a normal channel, repeated clicks on its Following row must not use the
  moving `FirstUnread` cursor as "Next unread";
- leaving the channel and activating the row again does resume from the current
  unread boundary;
- thread Mark as unread remains independent CRT unread state and retains thread
  resume semantics.

## Server fallback and stale targets

For a conversation in `Unknown`, Following may ask Mattermost for the channel
unread post. That answer can lag behind local viewport progress.

If the returned post is cached and is at or behind
`(readThroughCreateAt, readThroughPostId)`, it is stale and must be rejected.
An uncached post cannot be ordered locally and is left to the normal navigation
resolver.

A stale server fallback must never move the viewport backwards.

## Read acknowledgement

Following does not mark rows read on activation.

The only proof of reading is the active `ChatLogWidget` viewport:

```text
0 < postWidget.bottom <= viewport.height
```

The newest semantic post satisfying that condition advances
`FollowingModel::observeReadThrough()`.

At an authoritative channel/thread tail, the appropriate server acknowledgement
is issued by the read-tracking subsystem. See:

- [Scrolling and resume cursor](read-tracking/scroll-and-resume.md)
- [Projections and server acknowledgement](read-tracking/projections-and-acknowledgement.md)

## Follow-state synchronization

Thread follow membership is server-owned. MatterLeast must not assume that posting
a reply always enables following because the server can disable
`ThreadAutoFollow`.

The desktop floating action bar borrows one bell for the active row. Show a
filled, foreground bell for a confirmed subscription and a secondary outline
otherwise. Read existing session membership and track decisions for the bound
root only. Moving the mouse must not start membership lookups. Clicking the
bell toggles the subscription directly. If membership is unknown, resolve it
first under the same per-root pending mutation guard. A failed lookup cannot
send a follow or unfollow command. The context menu and tooltip share action
labels. Standalone and list-owned buttons use the same command path.

A confirmed subscription marks the channel root even before the first reply.
Bubble places a passive bell above the delivery mark with the same inset.
Only the header reserves room for the bell, leaving the message width unchanged
when the body is already wider.
Modern places it after the time, restoring a continuation's header only while
the indicator is shown. The reply chip has no subscription action. With the
indicator enabled, roots with replies resolve membership after 120 ms of chip
exposure. Other roots use existing session state without a per-post request.
A confirmed Following snapshot establishes positive membership only, because the normal list
is paginated. Other roots share in-flight lookups in the session's ThreadFollowService and
reuse up to 512 direct results for one minute. Realtime recovery clears these cached results.
A failed lookup supplies no membership decision. Positive snapshot entries update
already-open controls, including ones that previously saw a negative result.
Read receipts and snapshot refreshes do not count as follow commands or restart
the automatic unfollow timer. The unread reply count uses the shared Following
entry even if the user hides the bell.

After a confirmed websocket `posted` event for the logged-in user's thread
reply, `ThreadFollowService` re-queries the thread membership and publishes the
authoritative result through `followingChanged`. This point is intentionally
later than the local outbox acknowledgement: pending/outbox rows can exist before
the server has created the post and applied auto-follow.

MatterLeast also consumes Mattermost's `thread_follow_changed` websocket event.
That keeps an already-open thread bell and `FollowingModel` synchronized when
follow/unfollow is changed from another client or another server path.
Membership is keyed by session and thread root, including DM/GM events with
no team ID. A confirmed change, a positive snapshot entry or realtime recovery
supersedes outstanding membership requests for that root, including the
refresh after an own reply.

MatterLeast also consumes the user-scoped `thread_read_changed` event. Mattermost
emits three forms: one concrete thread, all threads in one channel (notably
DM/GM bulk reads), or all threads in one team. All three invalidate the shared
CRT snapshot and are coalesced through `FollowingModel`; the websocket layer
must not create a second unread-counter state machine. This lets reads from
another client update Following/Attention while preserving the local
manual-unread visibility gate.

## Required invariants

Future changes to Following must preserve all of these:

1. Following and Attention use the same `FollowingModel` read/resume state.
2. A click is navigation, never read acknowledgement.
3. Read progress comes only from concrete viewport geometry.
4. Back-scrolling cannot regress the semantic read-through high-water mark.
5. A stale server unread fallback cannot move navigation backwards.
6. A repeated click on the same already-open **conversation** row preserves the
   viewport; it is not "Next unread".
7. Leaving and re-entering the destination resolves the current cursor normally.
8. Thread resume semantics remain independent from the conversation repeat-click
   rule.
9. Selection retention / last-activated identity is presentation-only, ephemeral,
   and must never become durable unread state.
10. Read DM/GM disappearance must not remove the selected tree row underneath an
    in-progress click; temporary retained presentation is allowed.
11. Followed-thread membership and unreadness are different concepts: read
    followed threads may remain in Following.
12. Manual unread must not be consumed merely because the command was invoked on
    a post whose lower edge was already visible.
13. Local outbox acknowledgement must not be treated as proof of server
    auto-follow; reconcile follow membership only after confirmed server state.

## Implementation map

Primary code:

- `sources/backend/FollowingModel.{h,cpp}` — semantic entries, resume cursor,
  manual markers and CRT reconciliation.
- `sources/channel-tree/ChannelQuickList.cpp` — Following projection, ordering,
  row retention and activation.
- `sources/channel-tree/FollowingActivationPolicy.h` — pure repeated
  conversation activation policy.
- `sources/channel-tree/FollowingNavigation.h` — backend-aware stale resume
  target protection.
- `sources/channel-tree/SidebarQueueSources.cpp` — Activity rows and attention
  counts, plus the terminal's separate Attention list.
- `sources/chat-area/ChatLogWidget.cpp` — viewport-derived read progress and
  Mark as unread entry point.
- `sources/backend/ConversationsManager.cpp` — channel unread/server acknowledgement.
- `sources/backend/ThreadFollowService.cpp` — CRT followed/unread operations.

Regression coverage should live near:

- `tests/FollowingPresentationTest.cpp` for pure Following presentation /
  activation policy;
- `tests/ManualUnreadReadStateTest.cpp` for shared resume/manual-unread state;
- `tests/ManualUnreadVisibilityGateTest.cpp` for visible-marker gating.

## Optional automatic unfollow

The shared thread setting is disabled at zero. A positive value applies to
each connected account. FollowingModel schedules a separate scan after catalog
readiness or a saved setting change, then every 24 hours while connected.
A failed listing is retried after an hour. Ordinary Following refreshes keep
their one-page history limit. The low-priority cleanup listing follows the
server cursor through older subscriptions and keeps only candidate identities
and activity timestamps. A failed page discards the scan.

The threshold is measured in elapsed 24-hour periods since the later of
following and the user's last message. A fresh follow starts a fresh period.
Other people's replies, unread counts, edits and read timestamps do not
extend it. An expired thread can be unfollowed while it is still unread.

Mattermost does not return the time of subscription. At first enablement
per account, existing subscriptions use the latest own post, including the
root, or the time of discovery if there is none. Later subscriptions use
the observed follow event or first discovery. The application stores these
anchors by server and user on this device. A follow and unfollow occurring
entirely while offline may be indistinguishable from continuous membership.
Accepted posts and own WebSocket replies advance the anchor. When a recent
reply could have come from another device, the service checks descending
reply pages without inserting posts into the timeline or marking them read.

A fresh membership lookup checks for concurrent changes before the existing
account-scoped follow service performs each removal. A changed snapshot,
failed verification or pending manual command defers the decision.
Disabling the setting, changing the threshold, or ending a session invalidates
pending decisions. An already dispatched DELETE cannot be recalled. Mattermost
has no atomic compare-and-unfollow, so a reply concurrent with that final
request can still race it. Unfollowing affects all clients of that account.
