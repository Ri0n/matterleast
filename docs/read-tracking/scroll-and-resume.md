# Read tracking: scrolling and resume cursor

> Part of [Following, Attention and read tracking](../following-attention-read-tracking.md). Read the landing page first and load this file only when this area is relevant.

## Components and ownership

`FollowingModel` is the single semantic model behind both sidebar projections.
`ChannelQuickList` renders the Following view and `AttentionList` renders the
subset that currently requires attention. The views own only presentation state
such as selection retention and sorting.

Read progress belongs to the timeline and shared model:

- `ChatLogWidget` observes the concrete active viewport; `AbstractPostSource`
  selects the newest eligible authoritative post by semantic chronology.
- `FollowingModel` owns the monotonic semantic resume cursor for entries shown in
  Following/Attention.
- `ConversationsManager` owns channel unread/mention state.
- `ThreadFollowService` owns the server operation that acknowledges a collapsed
  reply thread (CRT) as read.
- `ChannelQuickList` and `AttentionList` navigate to model state; they must not
  mutate read state merely because an item was clicked.

The relevant implementation files are:

- `sources/chat-area/ChatLogWidget.cpp`
- `sources/backend/FollowingModel.{h,cpp}`
- `sources/channel-tree/ChannelQuickList.cpp`
- `sources/channel-tree/AttentionList.cpp`
- `sources/chat-area/ThreadPostSource.{h,cpp}`
- `sources/backend/ConversationsManager.{h,cpp}`
- `sources/backend/ThreadFollowService.{h,cpp}`

For the underlying virtualized list and thread source contracts, also see
[`long-list-architecture.md`](long-list-architecture.md) and
[`thread-timeline-loading.md`](thread-timeline-loading.md).

## One read rule for every scrolling mechanism

An explicit channel post is supplied to the Widgets page at activation.
The page installs the resolved window and locks the post before the first
list synchronization. It skips the bookmark, newest positioning and startup
tail validation. If Activity opens a dock for this root, the parent uses the
same window. Programmatic tab insertion suppresses the synchronous
`currentChanged` from the first tab so only the caller activates the destination
with its resolved target. If the retained page still has the confirmed position and
message, it reuses that row and lets the viewport request any missing
neighbours. A complete target body from the unread response also replaces
the separate target fetch after session, selection and freshness checks.

A pending measured viewport lock defers read observations until geometry
settles. Asynchronous thread jumps and unresolved dock roots retain a scoped
`ChatArea::ReadObservationHold` until their callbacks complete or are
cancelled. Releasing the last hold schedules a fresh viewport check.

`ChatLogWidget::updateReadCursorFromVisibility()` is the canonical place where
visible timeline geometry becomes read progress. It is scheduled after viewport,
materialization, source, and navigation changes. Consequently wheel scrolling,
scrollbar dragging/clicking, keyboard scrolling, and programmatic positioning all
converge on the same geometry check.

`LongListWidget` is the sole owner of the pixel test. It translates concrete
row geometry into `ItemVisibility` flags. A post qualifies as read only when
its visibility contains:

```text
ItemVisibility::Bottom
```

This is exactly the geometric rule `0 < bottom <= viewport.height`, but
`ChatLogWidget` no longer inspects widget Y/height or viewport pixels itself.
A tall message whose upper part is visible but whose lower edge is still below
the viewport therefore has `Body` or `Body|Top` but not `Bottom`, and is
**not** read. This must not be weakened to “the item is visible” or “the item is
materialized”.

Among all posts satisfying the lower-edge condition, `AbstractPostSource::newestAuthoritativePost` chooses the
latest semantic post by `(create_at, id)`, excluding local optimistic rows. `ManualUnreadVisibilityGate` retains the newest eligible observation after a visible manual-unread marker exits and returns its semantic ID when that marker re-enters. A new marker discards the previous high-water. The adapter resolves the ID against the current source and keeps network/debounce and active-window checks local. The logical list index is useful for
source-tail checks, but it is not the durable read identity.

```mermaid
flowchart TD
    A[Viewport/source/navigation changed] --> B[Schedule read cursor update]
    B --> C{ChatArea visible and active?}
    C -- no --> Z[Do nothing]
    C -- yes --> D[Inspect materialized PostWidgets]
    D --> E[Keep posts whose lower edge is inside viewport]
    E --> F[Choose latest by create_at, id]
    F --> G[FollowingModel::observeReadThrough]
```

## Live tail while sticky-bottom is active

An incoming post is not special-cased as read merely because it arrived while a
chat was open. The same lower-edge rule still applies. However, sticky-bottom has
an important consequence that must be preserved explicitly.

If the viewport was already at the real end before a live tail item was appended,
`LongListWidget` preserves the bottom anchor across logical growth,
materialization, and the later replacement of estimated height by the concrete
row height. Once that transaction settles, the new tail's lower edge is at the
bottom of the viewport. It therefore satisfies the normal read rule immediately,
without requiring an extra wheel/scrollbar gesture from the user.

This is true even for a post taller than the viewport. Sticky-bottom aligns the
**bottom** of that oversized post with the viewport bottom, so its lower edge has
been seen and the post is read. By contrast, navigating to the beginning of the
same oversized post does not qualify until the user reaches its lower edge.

```mermaid
sequenceDiagram
    participant S as Source
    participant L as LongListWidget
    participant V as ChatLogWidget
    participant M as FollowingModel

    Note over L: viewport already sticky at real end
    S->>L: append live tail
    L->>L: preserve Bottom anchor
    L->>L: materialize + measure concrete row
    L->>L: restore Bottom anchor with real height
    L-->>V: viewport/materialization/source changed
    V->>V: lower edge of new tail is inside viewport
    V->>M: observeReadThrough(new tail, sourceAtEnd=true)
```

If the user was **not** sticky at the end before the append, arrival of the new
post must not move the read cursor to it. The live item remains unread until its
lower edge actually enters the viewport later.

## The monotonic resume cursor

An entry represented by `FollowingModel` keeps a semantic high-water mark:

```text
readThroughCreateAt
readThroughPostId
```

`FollowingModel::observeReadThrough()` never moves this boundary backwards. If
the user scrolls back to older messages, the saved read-through point remains at
the newest post previously proven read.

After advancing the boundary, the model searches the cached conversation/thread
for the first semantic post after it:

```mermaid
flowchart TD
    A[observeReadThrough post] --> B[Update monotonic readThrough boundary]
    B --> C{Next cached semantic post exists?}
    C -- yes --> D[ResumeState = FirstUnread]
    D --> E[firstUnreadPostId = next post]
    C -- no --> F{Source tail is proven?}
    F -- no --> G[ResumeState = Unknown]
    F -- yes --> H[ResumeState = AtEnd]
    H --> I[Clear firstUnreadPostId]
```

`FirstUnread` is the resume target when Following/Attention enters or re-enters
that semantic destination. It is **not** a "next unread" command for repeated
clicks on an already-open conversation row; that presentation-only case preserves
the current viewport. `Unknown` means the local cache has no next identity but
the source has not proved that the read post is the real tail; guessing “read”
here is not allowed. `AtEnd` means the real tail has been consumed.

A confirmed manual-unread marker is committed in FollowingModel (session-generation fenced), regardless of whether the initiating view is still present. Partial checkpoint completions may repair a full acknowledgement only if the current authoritative source tail was actually observed and the account has no newer tail metadata; scrollbar position alone cannot establish a read. The remaining per-viewport coordination stays in the frontend until a second concrete consumer exists.

### Shared unread-edge shortcut

`UnreadEdgeShortcut` owns the choice of target and alignment for both Widgets
and Quick. Each viewport supplies its own measurements and applies the scroll.
Unknown or oversized rows start at the top. Measured rows that fit align at
the bottom. Widgets can resolve a deferred target after materialization.

Seeing the first unread post's lower edge arms the next arrow click to jump
to the live edge. If the user
explicitly jumped to a post taller than the viewport, a second click can also
jump to the end while that same measured post is visible. Only the arrow
uses this navigation state. It never advances the read cursor, sends a receipt
or changes the unread count.

Actual upward user scrolling or a reset of read observation clears both
paths. Widgets consume LongListWidget's upward-input signal, not raw scrollbar
value changes: geometry correction, programmatic alignment or source remapping
can decrease that value without user input. A blocked manual-unread gate
prevents skipping the boundary. An unmeasured estimate cannot trigger the
oversized shortcut, but a measured, visible server post with the same semantic
ID may do so even while its absolute history position is provisional. This
does not relax the authoritative-position requirement for read observations.
MobileTimelineTest covers late measurement, provisional positions and a
one-pixel upward scroll. ThreadTabsIntegrationTest exercises a tall reply and
multiple tall unread channel roots, including a programmatic upward correction.

### Desktop unread entry boundary

On entering a visible timeline, ChatLogWidget snapshots the first unread
authoritative post ID before visibility can advance the read cursor. Explicit
unread entry navigation can establish the same boundary before positioning.
An explicit unread channel request carries its resolved post ID through both
cached and fetched navigation. Use that ID for the divider and highlight,
even when counting backwards from the tail would select another row.
For a filtered target only a visible successor can substitute as unread.
A previous neighbour may anchor the viewport without claiming unread status.
A permalink does not override the unread boundary.
Explicit navigation highlights the requested message even when it carries
the line. A row with the divider gets one short pulse. Other rows keep
the regular three pulses. Passive re-entry alone does not start the animation.
The line stays at that ID while reading and survives virtualization.
Both ChatLogWidget and TimelineModel dismiss the entry marker when the outbox
confirms a local send in that timeline, even if the server row is still loading.
Queuing, editing and failed sends leave the marker intact. Dismissal changes
only the presentation and preserves manual unread state and read cursors. Hiding the timeline
(e.g. switching tabs) or replacing the source clears the presentation
boundary; re-entry snapshots the then-current unread state, leaving the line
absent when nothing is unread. For this snapshot the account's newer local
read-through cursor takes precedence over a stale unread count while server
acknowledgement is outstanding. Window activation alone does not reset it.
The unread edge arrow may establish a boundary when none exists. A different
permalink still uses the ordinary navigation highlight. The separator belongs to the
outer PostWidget layout after the date header and before the message body;
it is not a source row and does not alter read acknowledgement, indices, or
server requests. A Modern author run starts anew at the marker. Desktop only;
Quick parity and device acceptance remain follow-up work.
