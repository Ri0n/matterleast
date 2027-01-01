# Post sources: channel and thread sources

> Part of [Post source architecture](../post-source-architecture.md). Read the landing page first and load this file only when this area is relevant.

## Channel source

When a page-zero request overlaps live delivery, the source checks rows added
while the request was in flight. It places the returned window before any newer
live suffix and includes that suffix in count repair. Posts already present in
the response occupy their server positions exactly once.

`ChannelPostSource` maps ordinary channel roots onto oldest-to-newest logical indices. Mattermost
`/channels/{id}/posts` still provides newest-anchored absolute pages, but absolute page arithmetic is
no longer the primary path for ordinary scrolling.

The normal loading order is:

```text
known newest edge + demand touches tail
        -> page=0, per_page sized for the contiguous demand (with a small minimum)

known authoritative neighbour
        -> before(postId) / after(postId)

disconnected random window
        -> absolute page / navigation-context machinery

oldest edge with uncertain total count
        -> absolute-page boundary repair
```

Once an authoritative identity is available next to a gap, its `before`/`after` cursor is stronger
than a page number derived from the approximate channel row count. Sequential wheel scrolling should
therefore remain on exact identities even when `total_msg_count_root` differs from the number of rows
returned by `/posts`.

Transport-specific responsibilities that stay in `ChannelPostSource` include:

- using page zero as the exact newest-edge bootstrap;
- exact placement immediately before/after known root-post identities;
- converting disconnected/random logical positions to absolute Mattermost pages when no cursor is
  available;
- interpreting `total_msg_count_root` only as an initial estimate;
- symmetric oldest-boundary repair when that estimate is too large or too small;
- one-root distant boundary probes, exponential search and bounded binary search;
- preserving newest-page mapping while count growth/shrink changes the oldest prefix;
- provisional semantic navigation windows and adoption when authoritative context later intersects
  them;
- unknown-count compatibility mode when `total_msg_count_root` is absent.

### Channel count topology

A channel count correction preserves the **newest edge**:

```text
estimate too small                     estimate too large

[ newest known rows ]                   [ phantom ][ real rows ]
        ^                                         |
        | add empty prefix                         | remove prefix
        |                                         v
[ ? ? ? | newest known rows ]            [ real rows ]
```

This is why channel count repair uses prefix insertion/removal rather than the generic tail resize.
The proof of the corrected count remains channel-specific: only server boundary evidence from `/posts`
has that authority.

`total_msg_count_root` is not the visible `/posts` row count. Count-excluded system roots such as
join/leave events can make visible history longer than the counter, while soft-deleted ordinary roots
remain represented in the historical counter but are not returned as normal visible rows and can make
visible history shorter. The source therefore treats the value as coordinate-estimation input, never
as proof of the oldest boundary.

A live remote deletion can retain a resident tombstone in an already-mapped row. Once that
body is evicted (or a deletion arrives for an already nonresident identity), the channel source
retires the exact logical slot through `itemsRemoved` and adjusts its historical count bias.
A deleted body cannot be rehydrated from ordinary `/posts` pages, unlike an evicted live post.
The eviction notification precedes ordinary availability loss so the view never substitutes an
estimated-height sparse slot for a retired tombstone. New sources do not seed deleted cached roots.

When a `/posts` page or a `before` response would fill the estimated oldest slot, a nonempty
`prev_post_id` proves that at least one more raw position exists. Reserve that unresolved prefix
**before** publishing the returned identities. This is server evidence, independent of how many
posts a projection hides. If filtering rejects the entire page, the prefix remains requestable;
ordinary viewport demand continues from the exact oldest resident identity. A filled viewport stops
requesting, so opening a channel does not trigger a full-history scan. Do not infer the oldest
boundary from the message counter or from the absence of visible rows after filtering.

Extending a provisional navigation context publishes availability only for newly assigned slots.
Existing identities that keep their indices must not produce `layoutChanged`, even if the context
became longer or its authority was confirmed. When identities really move, publish one remap spanning
the changed mapping, not separate old/new-window remaps followed by the entire accumulated context.
The sparse-slot reservation needed for count-excluded system roots remains independent of this signal
policy. Mixed membership/ordinary history tests must wire the real remap lifecycle and check widget
retention, navigation anchoring and bounded viewport-driven requests, not just eventual row presence.

The accumulated cursor context may exceed the **entire** initial logical count, not just a free run
between exact islands. Do not reject `contextCount > itemCount()` before sparse-slot reservation: a
successful response can then leave the visible final guard permanently unavailable. When a cursor
proves the newest boundary, reserve enough prefix for the complete suffix before exact-placement
validation, including one unresolved older slot unless oldest was also reached. Newest evidence does
not prove the beginning of history. This correction must preserve existing semantic widgets and stop
at satisfied viewport demand rather than scan the rest of the channel.

## Thread source

`ThreadPostSource` maps one root plus replies:

```text
index 0             root
indices 1..N        replies oldest -> newest
```

Mattermost threads do not share the channel absolute-page grid. They are loaded through root/thread
requests and `(fromCreateAt, fromPost, direction)` cursors.

A thread may be opened from Following directly into a tab without any resident root body. The known
root ID still occupies one unavailable logical row at index 0; an unknown reply count must not be
represented by a zero-length source, since the view cannot demand any data from it. Demand for this
row retrieves the root through `PostRepository::loadPost()`, pins it, discovers the reply count and
publishes root availability before continuing ordinary demand. Retrieval failure finishes explicitly
and leaves the missing root row available for a later demand to retry. Each source owns this bootstrap
independently, including when several tabs are opened before their HTTP responses arrive.

`ChatArea` retains the initial newest-position intent across that first summary expansion. Explicit
post navigation supersedes it; the source continues to own only identities and transport, not pixels.

The normal loading order is symmetrical at the two known thread edges:

```text
demand begins at root
        -> one oldest/initial request sized for the demand

demand touches newest reply edge
        -> one tail request sized for the demand

known authoritative neighbour
        -> before/after compound cursor

genuinely disconnected middle seek
        -> timestamp seed, then exact cursors after overlap
```

Transport/topology responsibilities that stay in `ThreadPostSource` include:

- root permanently occupying logical index 0;
- `reply_count + 1` as the initial logical size estimate;
- initial oldest window and newest tail placement;
- exact placement immediately before/after a known compound cursor identity;
- timestamp approximation only for a genuinely disconnected middle seek;
- root/reply filtering;
- live reply ordering and count interaction;
- any future thread count reconciliation based on thread-specific boundary evidence.

Mattermost `ReplyCount` excludes deleted replies, so unlike channel `total_msg_count_root` it normally
tracks the server-visible reply sequence. A locally retained tombstone must not silently turn into a
second independent definition of thread length.

### Live reply transaction

A posted reply currently enters the resident model in this order:

```mermaid
sequenceDiagram
    participant WS as WebSocketEventHandler
    participant BC as BackendChannel
    participant Root as root BackendPost
    participant TS as ThreadPostSource

    WS->>BC: addPost(reply)
    BC->>Root: ++reply_count / update last_reply_at
    BC-->>TS: onPostEdited(root) / onThreadSummaryChanged(root)
    TS->>TS: resize tail to reply_count + 1
    BC-->>TS: onNewPost(reply)
    TS->>TS: fill already-reserved empty tail slot
```

An open `ThreadPostSource` leases its root. WebSocket admission uses that root lease as a precise signal
that a reply body must remain resident even when the parent channel itself is otherwise cold. This
ensures `channel.onNewPost` reaches the open thread without making every post in that channel resident.

The reply must be counted exactly once. A root summary update normally reserves the new logical tail
slot first; `appendLiveReply()` fills that slot instead of appending another one. A defensive fallback
may grow the tail only if a producer delivers the reply before the root metadata update.

This ordering is thread-specific. The generic base only supplies safe tail resize and exact single-slot
identity assignment.

## Missing reply times

In all three display modes, recovery applies to public and private channels, direct and group
messages, and Personal (the self-DM). When a starter has a reply count
but lacks a last reply time, the optional desktop timestamp uses followed-thread metadata
or a complete resident set of replies. If neither is available, a visible summary requests
one newest reply through the repository's coalesced read-only thread endpoint. This lookup
does not insert posts, move read cursors or establish paging boundaries. A late result cannot
replace a newer timestamp or apply to a different starter instance or changed reply count.
An unchanged count without a timestamp preserves the displayed time across partial refreshes.
Recovery runs only when the setting is enabled and the control stays visible for 150 ms.
Failed lookups can retry on renewed visibility or realtime recovery. Latest response applies
recovered activity through its usual reorder cooldown.

## Latest response

Latest response uses the mixed channel history for discovery and recovery. LatestResponsePostSource
owns the confirmed mixed cursors directly below FilteredPostSource. Only discovered
starters occupy display slots. A deque with a moving index origin keeps ordinary history
prepends from reindexing existing starters. Outbox and automatic reply navigation retain
Classic behavior. Only a confirmed channel root can advance the channel read cursor. Test
the newest visible root by creation time and ID against the channel watermark. Apply the
same membership-event policy as the display filter when computing read adjacency, while
retaining the unfiltered mixed transport cursors. Own posts do not spend the unread span.

During queued, inactive or in-flight recovery, show live arrivals provisionally. Resume
after the previous continuous mixed cursor before accepting the live suffix for reads.
If the cursor fails, refresh page zero once. A disjoint tail starts a new coverage window.
Confirming a resident provisional row also publishes availability even without a move.
Remove deleted roots from read coverage immediately. Retain a resident tombstone until
eviction, then remove its slot with an exact removal notification.

Each starter appears once. Activity uses the newest known reply or starter creation time, with
starter creation time and ID breaking ties. The source requests older mixed pages directly from
PostRepository and never uses displayed starter positions as transport coordinates.
Upward wheel steps prefetch within two screens (15–100 rows) and can renew demand even
when the viewport cannot move. Repeated steps share the active walk without queuing a
second walk. Each demand walks mixed pages of 100 posts
until 30 distinct new older starters have resident bodies accepted by the main timeline
filter. Replies to known threads, unresolved placeholders and concurrent live arrivals
do not count. Paging continues while starter lookups are pending so a slow individual
lookup cannot stall the entire walk. Stop at the oldest boundary, loss of active demand or lack of cursor
progress. Pause after five pages even if none produced visible rows. Fresh upward input resumes
from the last confirmed cursor, including at a stationary edge.
Use the oldest confirmed mixed identity as the cursor. Cached positions do not establish
adjacency, and the estimated remaining slot count must not limit the cursor page size.
Compare cursor identities because short pages and count repairs can change the span.
Publish a contiguous history prepend as one insertion, independent of the live reorder cooldown.
The desktop list shows a delayed indicator in a scrollable spacer above the oldest row.
The first prepend consumes the spacer even if the walk continues. It has no logical index
and does not participate in read tracking.

Starter bodies are shared with the channel. A missing body can be looked up in SQLite without
starting an HTTP request. Retry requested cache misses after tail validation. At most four
concurrent starter lookups run per active projection. A late starter body can change the
activity or break a tie, so it follows the same ordering rules as live updates.

The first live reorder happens immediately and starts a cooldown (1000 ms by default).
Replies during a cooldown accumulate without extending it. At expiry, any resulting reorder
starts another cooldown. Zero disables throttling. A real permutation publishes
one identity remap for the changed interval. The desktop list preserves bottom intent or uses a
visible neighbor when the reading anchor moves forward. Explicit viewport locks retain priority.

## Inline channel history

For inline pages and cursor responses, the server's `order` array identifies
the rows that belong to the page. Extra thread starters in `posts` can supply
previews but cannot occupy a slot or become a paging cursor. The cached newest
window uses the same membership. Responses without an order retain the
chronological fallback.

The desktop conversation menu selects Classic, Inline threads, Latest response or Use default.
Account resolves local overrides by account and channel before applying the separate channel,
direct and group message defaults. All three initially use Classic. A stored inline boolean remains
an explicit choice until the user selects a new mode or returns to inheritance. Changing it
replaces the channel source chain in each open desktop view. A visible reply
falls back to its starter when switching back to collapsed history.

A mixed ChannelPostSource uses total_msg_count as an estimate. Page, cursor,
recovery and context requests include replies. The source restores a provisional
mixed suffix only from its own cached page-zero ordering and validates it against
the server. Resident thread islands cannot establish channel adjacency. The hidden flag on reply bodies
belongs to collapsed history and remains unchanged. OutboxPostSource includes
all pending roots for the channel while preserving their individual delivery
destinations. Thread windows retain their own sources and read cursors.
Only visible roots advance desktop channel read progress in inline mode.

Automatic post links in inline channels resolve to the channel even if the reply is already
resident. An explicit thread action retains its thread destination. When switching back to
collapsed history, restoration checks the replacement source and viewport navigation generation
before applying an asynchronous starter lookup.

When merging a context page, the channel can append a chronological run
after the first full scan reaches the tail. Existing rows and backwards
keys fall back to the normal lookup. Each insertion still computes its
own channel or thread predecessor and publishes the same availability events.
