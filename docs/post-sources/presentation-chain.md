# Post sources: presentation chain and local outgoing augmentation

> Part of [Post source architecture](../post-source-architecture.md). Read the landing page first. This document is the authoritative design for presentation-only timeline augmentation such as optimistic outgoing messages.

## Purpose

MatterLeast has timeline state that is real to the user but is not yet authoritative server history. The primary example is an outgoing message that should appear immediately while its HTTP create request is still pending.

That state must be visible without contaminating the server-backed timeline model.

The design therefore treats optimistic outgoing rows as a **presentation augmentation** layered over an authoritative post source. The same design must work for channel timelines, thread timelines, direct/group chats, and future chat-like timelines. Mattermost's current `(channel_id, root_id)` pair is an adapter for identifying a logical timeline; it is not the generic architecture.

The central ownership rule is:

> authoritative sources own server timeline truth; presentation decorators may project or augment that truth, but must not rewrite it.

## Presentation chain

The intended stack is composable:

```text
authoritative source
    ↓
zero or more projections
    ↓
zero or more presentation augmentations
    ↓
ChatLogWidget / LongListWidget
```

The current MatterLeast stack for ordinary chat is:

```text
ChannelPostSource / ThreadPostSource
    ↓
FilteredPostSource
    ↓
OutboxPostSource
    ↓
ChatLogWidget
```

The order is deliberate.

`FilteredPostSource` removes authoritative rows that should not exist in the presented timeline, such as hidden join/part churn. `OutboxPostSource` then appends local outgoing rows to the already-presented authoritative stream.

Putting the outbox below the filter would make local delivery/retry policy observe raw backend events that the user never sees. Putting the outbox into the authoritative source would pollute paging, counts, navigation, cache and read state.

Future presentation layers should preserve this composability instead of folding unrelated concerns into one large source class.

Every presentation decorator must expose its wrapped source through
`AbstractPostSource::wrappedSource()`. Code that needs the authoritative
channel/thread topology must traverse `authoritativeSource()`; it must never
peel known decorators with concrete `qobject_cast` loops. This is especially
important for permalink/header navigation: fetched context belongs to
`ChannelPostSource`/`ThreadPostSource`, even when the view currently sees
`OutboxPostSource -> FilteredPostSource -> ...`.

## Projection versus augmentation

A **projection** presents a subset/view of wrapped authoritative rows while preserving their semantic identity. `FilteredPostSource` is the current example.

An **augmentation** contributes rows that do not exist in the wrapped authoritative source. The outbox is the current example.

These are different operations and should remain separate:

- projection answers which authoritative rows are visible;
- augmentation answers which additional local rows are visible;
- neither changes what the server source considers authoritative history.

A hidden/rejected authoritative post has no presentation row at all. Do not emulate filtering with one-pixel widgets, zero-height placeholders, `BackendPost::hidden` flags, or other layout tricks.

## Logical timeline identity

Delivery and presentation behavior is scoped to a **logical timeline key**.

The generic concept is opaque: decorators and queueing code need equality/hash semantics, not knowledge of Mattermost endpoint structure.

Current Mattermost mapping:

| Presented timeline | Current key mapping |
| --- | --- |
| channel | backend/account scope + channel ID + empty substream |
| direct message | same as channel; Mattermost represents it as a channel |
| group message | same as channel; Mattermost represents it as a channel |
| thread | backend/account scope + channel ID + root post ID |

Inside the current `PendingPostService`, backend/account identity is provided by the service instance and persistence namespace, so the in-memory queue can use `(channelId, rootId)`. That is an implementation convenience, not a contract future timeline types must copy.

A future source type may provide a different opaque key. Generic presentation code should compare or store that key, not reconstruct channel/thread semantics itself.

## Why this is not a shared fat base class

Channel and thread sources intentionally keep their endpoint-specific count, placement and boundary rules. The same principle applies here.

Genericity should come from narrow composition:

- a timeline key;
- a wrapped `AbstractPostSource`;
- a projection predicate/mapping;
- an additive local-row provider;
- delivery/correlation policy;
- recovery policy.

Do not move channel page arithmetic, thread cursor semantics, server reply counts, or backend-specific transport rules into an augmentation base class merely to make the outbox reusable.

Extract a reusable helper only when it owns an invariant that is truly transport-independent.

## Row ownership and identity

An authoritative row is owned by the wrapped server source.

A local outgoing row is owned by the outbox/presentation service until authoritative confirmation exists.

Every local row needs a stable client identity for its whole unresolved lifetime. For Mattermost this is the `pending_post_id`. The same ID is reused for retries so that:

- the server can deduplicate ambiguous repeated create requests;
- HTTP and realtime confirmation can correlate to the same local row;
- a recovered draft can preserve identity across process restart.

The authoritative server post ID is a different identity.

Presentation semantics on confirmation are a **replacement/promotion**, not two independent messages. The user should not observe a duplicated outgoing message merely because authoritative confirmation arrived through HTTP or WebSocket.

Confirmation is published as one narrow same-index replacement transaction. The wrapped authoritative tail growth and removal of the correlated FIFO pending head are coalesced before the view sees either intermediate cardinality. `LongListWidget::replaceItem()` freezes viewport updates, recreates only the replaced physical row, remeasures it, restores the existing semantic anchor/sticky-bottom intent against final geometry, and paints once. It does **not** use `layoutChanged`.

The transaction must preserve: no duplicate stable row, no intermediate count growth/shrink, no rebuild of unrelated widgets, no viewport jump, and no corruption of semantic navigation.

## Current BackendPost adapter is not authoritative state

The current source API exposes `BackendPost*`. PR #112 therefore builds a synthetic `BackendPost` snapshot for a pending row so existing widgets can render it.

That snapshot is an adapter at the presentation boundary only.

It must never be inserted into:

- `BackendChannel` authoritative collections;
- `PostRepository`;
- persistent post cache;
- server paging slots;
- reply counts;
- read/unread state;
- semantic server navigation.

Architecturally, a future presentation-row interface may make the distinction explicit with row kinds such as authoritative post versus local outgoing row. That would remove the need for a synthetic `BackendPost` adapter. Such an interface is a possible cleanup, not a requirement for every new chat type and not a reason to contaminate backend state today.

## Ordering contract

For one logical timeline, presentation order is:

```text
all visible authoritative rows
all unresolved local outgoing rows in enqueue order
```

The unresolved outbox is therefore a stable tail.

Consequences:

1. a newly arriving authoritative post is inserted **before** the outbox tail;
2. pending/failed rows remain at the end;
3. several local outgoing rows retain FIFO presentation order;
4. removing or confirming one pending row closes only its local slot;
5. server pagination never pages through the local tail.

This rule is independent of whether the underlying authoritative source is a channel, a thread, a DM/GM channel, or another future chat source.

## Structural signal contract

An augmenting source must translate wrapped-source mutations without making the local tail look authoritative.

With a non-empty local tail:

- wrapped insertions before the authoritative end become exact insertions before the tail;
- wrapped removals remove from the authoritative segment only;
- a coarse authoritative count increase must be exposed as an exact structural insertion at the old authoritative boundary so the tail remains anchored;
- local add/remove changes affect only local indices;
- local state changes should emit layout/presentation changes only for the affected local row.

Range requests are split conceptually:

- local rows are immediately available presentation data;
- only the authoritative subrange is forwarded to the wrapped source;
- request completion reported upward still corresponds to the caller's original logical request.

`canRequestBeforeFirst()` and `requestBeforeFirst()` remain properties of the wrapped authoritative history. Local augmentation does not create older server history.

## Consecutive-author grouping

Consecutive-author grouping is a presentation property of the current projected
sequence, not post/backend state.

`ChatLogWidget` derives whether each materialized post continues the previous
author run from its **current immediate presented predecessor**. A `PostWidget`
must therefore be able to switch both directions between run head and
continuation without being recreated. Never cache this classification at
construction time: paging older history, filtering, insertion/removal, pending
post promotion, body availability and identity-layout reconciliation can all
change adjacency around an already materialized row.

The current policy groups compatible ordinary posts only when they have the same
author identity, channel/thread topology and local calendar day, and are at most
five minutes apart. The five-minute cutoff matches Mattermost's official web
client `POST_COLLAPSE_TIMEOUT`; exactly five minutes still groups, any larger
gap starts a new run. Deleted posts and Mattermost `system_*` events are hard boundaries. If the previous sparse
row is not currently available, the current row is conservatively treated as a
run head until availability changes and the materialized neighborhood is
re-evaluated.

A continuation keeps its own post identity, actions, body, attachments,
reactions, selection and navigation behavior. Repeated author chrome is fully
collapsed: the author name, persistent header timestamp and avatar painting do
not reserve header height. The avatar column keeps its 48-pixel width so message
bodies remain horizontally aligned, while its height collapses so short runs are
actually compact. Hovering a continuation reveals a short regional clock time
in the fixed left gutter without changing row geometry; the gutter deliberately
stays narrow even when a thread header uses a longer relative timestamp.

Timestamp presentation follows Mattermost context semantics. Channel/DM/GM rows
show the operating system locale's short clock time immediately after the author
name; MatterLeast deliberately uses `QLocale::system()` so regional conventions
such as a 24-hour clock are independent of the UI translation language. Thread
rows show relative time (`now`, minutes, hours, days, weeks) using Mattermost's
`THREADING_TIME` thresholds and refresh while materialized. In both contexts
the visible timestamp uses muted text (0.73 opacity), while a continuation's
hover-only gutter timestamp uses 0.50 opacity. Tooltips and clipboard output keep
the full regionally formatted date/time.

Post actions and thread state are deliberately separate. An interactive post has
a floating hover action bar (reaction picker, thread/open, save, more) that does
not participate in row layout. Entering the post list from outside keeps the
normal 120 ms fade, but the whole list viewport is one hover session thereafter:
crossing small layout gaps between posts does not dismiss the current toolbar,
and the next post takes it over immediately. The same semantic session retains a
presentation-only LongList hover-paint override for the active post, so moving
onto the sibling floating toolbar does not drop the row highlight even though
physical `hoveredItemChanged` correctly reports that the pointer left the row.
Only leaving the viewport ends the session, so moving up/down a conversation
cannot sporadically replay the fade. Its surface color is derived from
`LongListWidget::hoverHighlightSurfaceColor()`, the same palette/alpha
composition used by the hovered row itself. A one-pixel `QPalette::Mid`
outline with a small rounded radius keeps the floating surface legible against
the neighboring post without turning it into a heavy card. Hovering the
leftmost reaction action reveals
the ranked quick reactions as an animated inline extension of this same toolbar.
The toolbar permanently owns a zero-width quick-reaction slot to the left of a
separate ordinary-actions container; only that slot changes width. Normal action
spacing and button-local geometry therefore stay invariant while the surface
grows to the left, with no second floating popup or post-row geometry involved. A thread can therefore be
opened even before its first reply exists. Once `reply_count > 0`, the participant/count
`ThreadSummaryWidget` becomes persistent thread state below the post body.

Persistent thread state and reaction chips share one horizontal engagement row:
thread participants/count first, then reactions. Their separation is
approximately 1.5 times the active chat-font height. Because this is layout
spacing between actual widgets rather than a fixed spacer item, no empty gap is
reserved when either thread state or reactions are absent. The row itself is
hidden when both are absent. With the optional stacked layout, reactions sit
above the thread row, and the reply-count chip leads the participant avatars.
Changing the option reorders the existing chip and avatars without fetching
or rebuilding the participant list. The reply-count chip uses the same padded
icon box and count metrics as reaction chips, so matching counts align.

Explicit presentation separators (for example a future source-level unread
marker) are boundaries by definition and must never be bridged by a grouping
projection.

## Viewport and positioning invariants

`LongListWidget` remains the sole owner of pixels, anchors and materialized-widget geometry.

Presentation decorators communicate structural changes; they do not compensate with pixel hacks.

The following existing behavior must survive augmentation:

- ordinary semantic viewport anchors;
- persistent viewport locks used by navigation;
- sticky-bottom behavior;
- scrollbar behavior;
- insertion/removal above a materialized pending row;
- image/layout relayouts;
- sparse history materialization and eviction.

In particular, when a server row arrives while pending rows are visible, the server row must appear before the pending tail without moving the user's semantic reading position unexpectedly.

This is the same reason join/part filtering was implemented as a source projection instead of as tiny hidden post widgets.

## Optimistic tail reveal

Local optimistic insertion has one deliberate viewport-presentation policy above
the source layer. When a newly enqueued pending row is appended at the presented
tail, `ChatLogWidget` asks `LongListWidget` to insert it with
`PreserveVisibleContent` rather than inheriting sticky-bottom immediately.
The pending widget can therefore construct and settle below the current
viewport. `followOwnPost()` then requests `scrollToEndAnimated()`.

This does **not** put animation or pixel knowledge into `OutboxPostSource`.
The outbox still emits only logical `itemsInserted`/availability. The chat view
recognizes that the inserted row is its local pending tail and chooses the
presentation policy; `LongListWidget` owns all pixel distance, animation and
item-visibility translation.

If the user sent while far back in history, `LongListWidget` uses an immediate
tail jump instead of animating across many items.

## Delivery ownership

Presentation and delivery are related but distinct responsibilities.

`OutboxPostSource` presents local rows.

`PendingPostService` currently owns unresolved delivery state, ordering, retries, correlation and durable restart handoff.

`OutgoingPostCreator` supplies editor text, quote target, attachments and priority metadata to `PendingPostService::enqueueMessage` and releases the composer once the outbox has accepted ownership. The outbox snapshots the wire quote and metadata together with the stable pending ID. Every create attempt uses that snapshot, including explicit retries after a Backend replacement; no session-local metadata staging map or signal hook is needed. Process-restart recovery still transfers text/reply/attachment paths into a draft, not a pending send (priority is not restored to the draft).

The authoritative post source is not responsible for sending local messages.

This separation lets another chat timeline reuse presentation augmentation without inheriting Mattermost channel paging behavior.

## FIFO semantics

Automatic delivery is FIFO **per logical timeline key**.

Only the head unresolved item may be actively sent/retried. Later items remain visible but blocked behind it.

A failed head does not allow later items to overtake it. The user must retry or cancel the failed head before later rows advance.

Different logical timelines are independent and may make progress concurrently.

This prevents server order from diverging from the order the user entered messages in a given chat.

## Current retry policy

PR #112 currently uses the following bounded automatic policy for ordinary text messages:

- attempt 1 starts immediately;
- at most 6 attempts total;
- total automatic-send window is at most 10 minutes;
- retry delays after failures are approximately 5 s, 20 s, 60 s, 180 s and 300 s, truncated by the remaining 10-minute budget;
- HTTP 408, 425, 429 and 5xx responses are retryable;
- transport/network failure without an HTTP response is retryable;
- other failures become `Failed` immediately.

The important architectural rule is bounded retry, not those exact numeric values. If policy changes, keep it finite and visible to the user.

Retry counters, timers and delivery states are session-only. The durable outbox persists unresolved **message intent**, not transport state, because a process boundary deliberately never resumes automatic delivery. This avoids synchronous disk rewrites on every retry/state transition while keeping the only critical handoff — composer to durable outbox — atomic.

Current presentation states are:

- `Uploading`;
- `Queued`;
- `Sending`;
- `RetryWait`;
- `Blocked` behind an earlier FIFO item;
- `Failed`.

Non-failed pending states do **not** add a textual status row below the message. They use the compact reconnect/busy indicator in the right-side header utility slot immediately before the timestamp — the same slot used by the thread-opening summary on authoritative root posts. A pending post cannot expose the thread action itself because it has no server post ID yet. The indicator reserves the same vertical chip footprint as the eventual thread summary while keeping the spinner itself compact, so ordinary pending -> authoritative confirmation does not change header height. This keeps delivery state away from the author-name geometry and keeps retry/state transitions from perturbing PostWidget height or LongList anchors.

The busy indicator has one process-wide animation/frame provider. Widgets acquire it only while they need animation; the provider runs one timer, caches each rasterized phase/size/palette frame for all consumers, and stops/clears its frame cache when the last consumer releases it. Sidebar reconnect, pending-post indicators and other busy theme buttons use this same clock/cache. Do not introduce per-widget animation timers.

A failed row stops the spinner and exposes the textual failure plus explicit Retry and Cancel actions, because that state requires user attention and interaction. While a row is queued/retrying/blocked, Cancel remains available from the pending post context menu without adding layout height; it is deliberately unavailable while an HTTP create is already in flight.

## Conversation-advanced cutoff

Automatic retry must stop when the presented conversation has clearly moved on.

Current policy: after **3 newer visible authoritative messages** in the same logical timeline, no further automatic retry is started for the head pending row.

"Visible" is essential. This is a presentation rule, not a raw backend-event counter.

For the main channel timeline, hidden join/part events do not consume this budget because `FilteredPostSource` would not present them.

For another timeline/projection, the equivalent visibility policy is supplied by that timeline to the delivery service. The delivery layer does not hard-code channel event types.

A confirmation of one of our own pending rows is expected FIFO progress and must not count as an intervening message against later queued rows.

### In-flight request at the cutoff

An HTTP POST that has already been dispatched cannot be safely made nonexistent just because the third visible message arrived.

Therefore:

- mark that no future automatic retry is allowed;
- let the current request complete;
- if it succeeds, confirm normally;
- if it fails, transition to `Failed` without scheduling another automatic attempt.

Do not fake cancellation of a request that may already have reached the server.

## Manual Retry and Cancel

Manual Retry represents a new user decision.

It resets the automatic attempt budget, the 10-minute window and the intervening-visible-message counter while retaining the same stable client correlation ID.

Keeping the same correlation ID preserves idempotency if an earlier ambiguous attempt actually reached Mattermost.

Cancel removes only that unresolved local item and allows the next FIFO item in the same logical timeline to proceed.

Manual actions must not mutate authoritative server history.

## HTTP and realtime correlation

Confirmation may arrive through more than one path:

- the HTTP create response;
- a realtime/WebSocket post carrying the same client correlation ID.

Whichever valid confirmation is observed first resolves the local row.

Later duplicate confirmation paths must be harmless.

The outbox must never depend on a particular arrival order between HTTP completion and realtime delivery.

## Read state, counts, paging and navigation

Local outgoing rows are presentation data, not server topology.

They do **not** participate in:

- read cursor advancement;
- unread calculation;
- thread reply count;
- channel authoritative counts;
- sparse logical server slots;
- server pagination;
- "load before/after" decisions;
- permalink/semantic server navigation;
- `PostRepository`;
- durable server-post cache;
- Following/Attention server projections.

A future feature may intentionally build a local-only projection over outbox rows, but that must be explicit. Never let a pending row accidentally masquerade as an authoritative server post merely because existing UI accepts `BackendPost*`.

## Restart boundary

Process restart is a hard boundary for automatic delivery.

Unresolved messages from the previous process are **never sent automatically on startup**.

Rationale:

- the user may have restarted specifically because networking or sending behaved incorrectly;
- an ambiguous prior HTTP request may already have reached the server;
- automatic replay after a long process boundary is more surprising than preserving an editable recovery record.

Instead, durable unresolved outbox entries are converted into local recovered drafts.

## Recovered drafts

Each unresolved outbox item becomes its own editable recovered draft.

Several pending messages may belong to the same logical timeline, so ordinary "one draft per conversation" identity is insufficient. The current implementation adds:

```text
recoveryId = pending_post_id
```

to the local draft key.

This guarantees that:

- two unsent messages from the same channel/thread remain two drafts;
- an existing ordinary draft for that conversation is not overwritten;
- opening one recovered draft edits exactly that recovered item;
- sending/deleting it removes exactly that recovery entry.

Recovered drafts are local-only and must not be synchronized into Mattermost's one-draft-per-conversation server API.

Ordinary composer drafts use a separate persistence contract: the 600 ms typing debounce writes only the local DraftStore for crash safety. Mattermost remote draft create/update is requested when leaving or closing that composer (or explicitly switching away from its draft identity). Sending removes a never-published local draft without a remote create/delete round trip; a previously published remote draft is deleted normally.

For quoted replies, recovery preserves the reply target and strips the generated fallback quote from the editable message body rather than forcing the user to edit wire-format fallback text.

Startup reads unresolved outbox records before asynchronous keychain completion, but defers conversion until DraftService has loaded its encrypted local store. The ready signal queues recovery; live sends can proceed meanwhile, and their durable snapshots retain the old backlog. A pending key request is not a write error. An unavailable key or unreadable encrypted store keeps the backlog intact and reports its own failure, never falls back to plaintext.

Recovered records leave the outbox only after their individual DraftStore handoff is durable. If conversion stops on a persistence failure, only the failed/unprocessed suffix remains as a recovery backlog and is merged into later live outbox snapshots. Already-durable recovered drafts are not retained in that backlog, so sending or deleting one in the current process cannot make it reappear on a later restart.

There is one deliberate deduplication exception to preserving an ordinary draft in the same conversation: a crash may occur after the outbox handoff commits but before the sent composer's ordinary draft is removed. After the recovered entry is durable, an ordinary draft is discarded only when its message and quoted-reply target exactly match the recovered record. A differing ordinary draft is preserved.

## Account isolation

Durable local state must not cross server/account boundaries.

Drafts and unresolved posts share a filename in separate directories under the storage profile. The filename contains a hash of the stable local account ID and a hash of the canonical server and verified remote user ID. After duplicate checks, a returning verified account can rename each legacy host/user file independently. A first login or an existing destination leaves the legacy content in a separate JSON file that retains attachment references and never participates in recovery. Account removal and reassignment clear that account's files, including stale bindings. Disconnect and logout retain durable drafts and unresolved posts.

Never correlate or recover pending rows solely by channel/root IDs across accounts.

## Attachment upload ownership

Attachment-bearing sends use the same outbox ownership boundary as text messages.

Selecting a file may start a backend-scoped pre-upload immediately so normal
composition latency can overlap with network transfer. The composer does not own
that transfer. `AttachmentUploadService` owns the upload by a stable local
attachment ID, and `PendingPostService` takes over that same ID when Send is
pressed.

For files larger than 5 MiB, the backend streams sequential 8 MiB parts via
Mattermost attachment upload sessions. The configured file limit applies
before session creation. A proxy can separately reject an individual request.
On the first HTTP 413 during append, read the server offset and switch this
transfer to raw parts of at most 5 MiB (the minimum non-final first part,
without multipart overhead). A second rejection is terminal. Smaller files and servers without
the create endpoint use the existing single multipart upload. After a lost
response the next operation reads the server offset. Slices refuse rewind
so Qt cannot transparently replay an append after the peer closes the
connection without a response. The local progress
indicator includes bytes that may still be buffered by a proxy.

On Android, failed and blocked outbox rows offer local deletion even
offline. Recheck the account, channel, thread and state on confirmation.
A stale confirmation must never delete a delivered post.

An atomic checkpoint stores only the upload session ID under a digest of
the server, user, channel, absolute path, length and modification time.
Concurrent staging of the same file uses an independent transfer if the
checkpoint is locked. A restored draft can reuse the session when staged
again. A missing session can require uploading the file again, including
when the final FileInfo response was lost. No post is created from an
unconfirmed file ID, and recovery never sends a draft by itself.

The initial resumable transfer has its own backoff (up to 24 consecutive
transport retries or 6 HTTP retries, reset by a confirmed part). The
ten-minute post retry window starts after all attachments are ready in
this case. FIFO and intervening-message checks still apply.

Consequences:

- Send remains available while a pre-upload is running;
- pressing Send immediately creates the optimistic outbox row and releases the
  composer;
- the pending row remains in `Uploading` until every attachment has a server
  `file_id`, then normal FIFO post creation begins;
- upload byte progress is ephemeral presentation state: while totals are known,
  the pending indicator tooltip shows the aggregate percentage across the
  attachment uploads; progress is never persisted into the outbox;
- a failed upload fails that outbox item and exposes Retry/Cancel;
- later messages in the same logical timeline cannot overtake an uploading or
  failed head;
- removing an attachment before Send releases only the staged upload identity,
  not authoritative post state.

The process restart boundary is unchanged: no old network operation is resumed
automatically. Durable outbox records persist local attachment paths, and startup
recovery places those paths in the recovered local draft. Restoring that draft
stages the files again; if a local file no longer exists, the recovered operation
remains editable rather than silently sending a text-only message.

Recovered Draft attachment paths are local-only. They are never synchronized to
Mattermost's one-draft-per-conversation API, which has no representation for
local upload intent.

## Source lifetime

The augmentation must tolerate the wrapped authoritative source changing or being destroyed without transferring ownership of authoritative posts.

The local service owns unresolved local rows independently of the materialized chat widget/source instance.

Closing a thread window, switching channels or destroying a source must not implicitly cancel a pending send.

When that logical timeline is presented again during the same process, the augmentation can reconstruct its local tail from the service's unresolved items.

## Generic integration contract for another chat source

A new chat-like timeline should need only the following integration points:

1. provide an authoritative `AbstractPostSource`;
2. provide an opaque logical timeline key;
3. apply any authoritative visibility projection before local augmentation;
4. expose local pending rows for that key;
5. define how authoritative confirmation carries the client correlation ID;
6. define which authoritative advances count as "visible newer messages" for retry cutoff;
7. provide a recovery target capable of losslessly representing the unresolved outgoing operation.

It should **not** have to:

- emulate channel page counts;
- emulate thread cursors;
- insert pending rows into backend/server collections;
- teach `LongListWidget` about outbox-specific pixels;
- add hidden placeholders to preserve indices.

## Current #112 mapping

The current implementation is a first concrete adapter of this design:

| Generic concept | Current implementation |
| --- | --- |
| logical timeline key | `(channelId, rootId)` inside one `Backend` |
| authoritative source | `ChannelPostSource` or `ThreadPostSource` |
| visibility projection | `FilteredPostSource` |
| augmentation | `OutboxPostSource` |
| local delivery owner | `PendingPostService` |
| client correlation ID | Mattermost `pending_post_id` |
| rendering adapter | synthetic presentation-only `BackendPost` snapshot |
| restart recovery | local `DraftService` recovered entry with `recoveryId` |
| attachment behavior | backend-scoped pre-upload handed to `PendingPostService` on Send |

These names are implementation facts, not requirements future chat types must reproduce.

## Known genericization pressure points

The current implementation still has Mattermost-specific seams that should not be mistaken for final generic API:

### `channelId/rootId` constructor parameters

`OutboxPostSource` currently selects rows using channel/root strings. If another timeline type cannot naturally map to that pair, replace this with an opaque timeline key/provider rather than inventing fake channel/root values.

### visibility cutoff observation

The presentation layer supplies a per-timeline visibility predicate to `PendingPostService`. This keeps hidden-event policy above the backend delivery machinery while still allowing cutoff tracking when the chat view is not materialized.

### generic source authority metadata

`AbstractPostSource` exposes whether a view-facing row is authoritative, how many authoritative rows are present, and whether a semantic post has a server-confirmed logical position. Decorators delegate the position-authority question to their wrapped source. Read state, bookmarks and selection can therefore exclude local augmentation without depending on `OutboxPostSource` specifically.

### synthetic `BackendPost`

This exists because current widgets/source APIs render `BackendPost*`. If more non-authoritative row types appear, consider a first-class presentation-row abstraction. Do not solve the issue by admitting synthetic posts into backend authority.

### confirmation transaction

The semantic contract is one pending row becoming one authoritative row with stable viewport behavior. If future source APIs gain an explicit replace/identity-transition signal, prefer that over exposing a transient duplicate. Until then, structural insert/remove must preserve equivalent visible semantics.

## Rejected approaches

### Insert pending messages into BackendChannel/PostRepository

Rejected because it makes local uncertainty look like server truth and contaminates counts, cache, paging, navigation and read state.

### Hide unwanted rows in the widget layer

Rejected for the same reason join/part filtering moved to `FilteredPostSource`: one-pixel/zero-height rows preserve the wrong logical model and destabilize positioning.

### Reuse backend hidden flags

Rejected because filtering/presentation policy is not a property of the authoritative post object. The same post may be present in one projection and absent in another.

### Merge filtering and augmentation into one special chat source

Rejected because the operations compose differently and should be reusable independently.

### Automatically resend durable outbox entries after restart

Rejected because restart is a user-visible uncertainty boundary and an earlier request may already have succeeded.

### Let later local messages overtake a failed/slow head

Rejected because it can reverse the user's send order in a single logical conversation.

### Make channel/thread transport rules generic merely for reuse

Rejected. Share only transport-independent invariants; keep endpoint-specific topology in concrete sources.

## Regression matrix

Changes to this subsystem should cover the relevant items below.

### Projection and ordering

- hidden authoritative rows create no presentation slot;
- authoritative rows arriving with a non-empty local tail insert before that tail;
- several pending rows keep enqueue/FIFO order;
- two logical timeline keys progress independently;
- channel and thread adapters obey the same augmentation contract.

### Correlation

- HTTP confirmation resolves the pending row;
- realtime confirmation resolves the same row;
- HTTP/realtime race cannot create duplicate authoritative presentation;
- own confirmation does not consume the three-message cutoff for later pending rows.

### Retry

- retryable failure schedules bounded retry;
- non-retryable failure becomes `Failed`;
- third newer visible authoritative message stops future auto-retry;
- hidden join/part churn does not consume the cutoff;
- third visible message during an in-flight POST allows that request to finish but schedules no next retry;
- failed FIFO head blocks later messages;
- Retry resets the user-approved budget without changing the client correlation ID;
- Cancel advances the next FIFO item.

### Authority isolation

- pending rows do not change read cursor;
- pending rows do not change reply count;
- pending rows do not change server pagination/counts;
- pending rows are absent from `PostRepository` and durable server-post cache;
- semantic server navigation does not treat a pending ID as a server post.

### Restart recovery

- startup never auto-sends an unresolved old entry;
- one unresolved entry becomes one recovered draft;
- multiple unresolved entries in the same timeline become distinct recovered drafts;
- an ordinary draft for that timeline remains intact;
- editing/sending/deleting one recovered draft affects only that entry;
- quoted-reply recovery restores editable text and reply target;
- recovery is account-isolated and idempotent.

### Viewport stability

- incoming authoritative insertion before a materialized pending tail preserves semantic anchor;
- confirmation does not jump the viewport;
- normal sticky-bottom remains sticky; optimistic own-tail insertion may deliberately preserve the
  old visible content until its explicit animated follow;
- pending state relayout changes only its own row;
- paging/materialization around an outbox tail does not invent server slots.

### Attachments

- Send stays enabled for a new message while attachment pre-upload is active;
- Send immediately transfers upload ownership to the outbox and clears the composer;
- an uploading FIFO head blocks later local messages in that logical timeline;
- upload completion supplies `file_id` values before post creation starts;
- upload failure produces an explicit failed outbox row with Retry/Cancel;
- restart recovery restores local attachment paths into the recovered draft and never auto-sends.

## Documentation rule

When this design evolves, update this document with the architectural invariant and update concrete source/delivery documents only with their adapter-specific behavior.

Do not duplicate the full outbox design into channel, thread or widget documentation. Those documents should link here and retain only the invariants they own.

## Pending author-run continuation geometry

`ChatLogWidget` classifies both optimistic and confirmed posts using the
same `PostAuthorRunPolicy`. A pending continuation hides its avatar, author
name and timestamp, just like a confirmed continuation. Its shared animated
busy indicator must **not** remain inside that hidden author-row layout:
otherwise the indicator supplies a positive minimum header height, and the
text jumps upward only once the confirmed post replaces it.

For pending continuation rows, `PostWidget` places the indicator as a
top-level overlay near the right edge of the row. It stays visible and
animated without participating in `sizeHint` or LongList geometry. If the
author-run grouping later changes, restore the same indicator to the normal
header layout without recreating the post widget. Regression coverage lives
in `PostAuthorGroupingTest::pendingContinuationSpinnerDoesNotChangeRowHeight`.

`OutboxPostSource::create` constructs this same chain; Account reattaches and retains it for an account-qualified channel/root and QObject presentation owner. A retained chain stays on its channel until a presentation reacquires it or the last semantic destination closes. A backend-less owner can acquire cached rows without reconstructing the source. The source's recovery operation targets the authoritative layer; viewport activation decides when to request it.

### Local outgoing attachment presentation

Pending snapshots include attachment metadata from the local paths and stable
local-only IDs (never sent to Mattermost or written to the authoritative cache).
The account attachment service resolves those IDs to validated local files;
progress is a separate per-file presentation update, not a source mutation or
widget replacement. Qt upload progress measures the request body: 100% means
waiting for the server until an actual file ID is returned. Desktop reuses its
ordinary attachment cards, image grids and players, with transparent upload
badges. A server-confirmed file ID can reuse the original only if the upload
source size and modification time still match. Confirmed managed originals are
retained until the existing startup orphan sweep; cancelled ones are released
as before. The mobile timeline exposes upload labels separately from the media
and attachment arrays and resolves originals through the account service;
Quick grids, file cards and audio controls use per-file labels as well.
Native-device testing and visual acceptance remain outstanding.
