# Post sources: projection and boundary requests

> Part of [Post source architecture](../post-source-architecture.md). Read the landing page first and load this file only when this area is relevant.

## `FilteredPostSource`: predicate projection

`FilteredPostSource` is a reusable model-layer decorator:

```cpp
using Predicate = std::function<bool(const BackendPost&)>;

FilteredPostSource(AbstractPostSource& source, Predicate predicate, QObject* parent = nullptr);
```

A predicate returning `true` keeps the post in the projected sequence; `false` removes it from that
sequence entirely. There is no zero-height or one-pixel view row. The view sees a real contiguous
logical model containing only accepted posts.

The key invariant is that filtering creates a **projection**, not a new transport authority:

```text
server / cache
      |
      v
ChannelPostSource                 raw coordinate system
  [A B C D E F]
      |
      | predicate rejects B,E
      v
FilteredPostSource                view coordinate system
  [A C D F]
      |
      v
ChatLogWidget / LongListWidget
```

The decorator is responsible for:

- filtered-index -> wrapped-source-index translation for `requestRange()`;
- wrapped-source -> filtered-index translation for availability, seek and layout signals;
- structural `itemsInserted` / `itemsRemoved` when predicate decisions change visible topology;
- preserving semantic identity through `postIdAt()`;
- caching rejected post IDs across resident-body eviction;
- leaving unresolved/non-resident rows provisionally present until there is enough post data to
  evaluate the predicate.

The predicate is fixed at construction. The projection re-evaluates posts as the wrapped
source reports available ranges or restores resident bodies.

It must **not**:

- modify `ChannelPostSource::postIds`;
- change `total_msg_count_root` reconciliation or absolute-page placement;
- reinterpret thread cursor/count semantics;
- invent placeholder rows to preserve old indices;
- perform pixel/viewport work.

The projection deliberately has its own indices. When a newly resolved post becomes rejected, the
decorator emits a structural removal in filtered coordinates. `LongListWidget` then shifts its
logical geometry through the normal `removeItems()` transaction. A semantic viewport lock survives
because the target widget identity is remapped to its new filtered index; its screen Y is preserved.

Raw `layoutChanged` is different from a predicate decision changing in place. The old rejected source
coordinates and the new ones belong to different mappings. Install the new rejection mask atomically
and forward the semantic remap, including any resulting cardinality change; subtracting those numeric
sets and issuing removals/insertions deletes unrelated accepted messages. See the
[atomic remap contract](interface-and-indexing.md#structural-signal-discipline).

Navigation that must seed raw Mattermost context first (for example
`ChannelPostSource::adoptNavigationContext()`) unwraps the decorator and talks to the raw channel
source. The resulting source mutations flow back through the projection before
`ChatLogWidget` establishes its semantic post-ID lock. This keeps permalink placement and filtering
as separate responsibilities.

The current main-channel policy uses this decorator to hide routine membership churn. Thread timelines
currently consume `ThreadPostSource` directly.

## Shared boundary-request attachment

Ordinary scrolling can produce another range demand while an exact edge/cursor request is still in
flight. Starting an equivalent HTTP request wastes bandwidth, but queuing arbitrary later demands
behind the first request is also wrong when the user scrolls quickly.

`PostSourceRequestGate` therefore tracks only the logical range an exact physical request is expected
to cover plus the logical request waiters attached to it:

```text
in-flight expected range: 130..149
new demand 120..129        -> do not attach (uncovered adjacent range)
new demand 125..140        -> do not attach (partially uncovered range)
new demand 135..145        -> attach (fully covered)
new demand 100..119        -> do not attach; may start independently
```

Attaching a waiter does **not** expand the expected range. When the HTTP request completes, the source
finishes all attached logical requests and lets `LongListWidget` recompute demand from the current
viewport. A completed request releases pending suppression; it never makes an unresolved row available.
Structural prefix insertion/removal invalidates the gate's numeric coverage before publishing signals,
so a reentrant demand in the new coordinates cannot attach to the old response. Original waiter
coordinates are retained for completion. There is no source-side FIFO chain that blindly continues
loading stale ranges after the user has moved elsewhere.

Seek requests are not attached to ordinary boundary work: a new random seek has its own generation and
must be free to supersede old viewport intent.

This source-level gate is distinct from `PostRepository` request coalescing. The gate reasons about
logical coverage and current viewport demand; repository coalescing only deduplicates physically
equivalent HTTP requests.

### Adaptive adjacent demand

For ordinary unresolved range demand next to one authoritative classified window, the projection samples at most twenty adjacent raw rows. With at least five classified rows and at least half rejected, it expands the raw request away from that cursor to compensate for filtering, up to fifty raw rows (ten-row cursor baseline). No expansion across an existing identity, at the estimated oldest probe, for seeks, or between classified islands. Unknown/evicted accepted bodies are not classification evidence. The transport source still owns cursor selection, count repair, gate coverage and completion; the projection remembers the expanded raw coordinates but returns the caller's exact original range. A normal channel with no rejection retains its existing demand size.

### Filtered channel navigation targets

An exact server target can disappear in the filtered timeline. Prefer the
next visible post in the same loaded run, then the preceding one. Never
highlight a substitute for a permalink. An unread request may use a visible
successor for both the divider and highlight. If no anchor can be installed
on initial attachment, position at the newest edge synchronously before
the first range request. A retained view keeps its existing position.
