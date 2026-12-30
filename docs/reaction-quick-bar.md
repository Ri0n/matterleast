# Reaction quick bar and popularity ranking

MatterLeast keeps one small reaction ranking per server endpoint. The quick bar is derived entirely from that ranking; there is no separate favorites/default-favorites model.

The ranking stores canonical Mattermost emoji names only, for example `fire`, `heart` or a custom name. Resolution to Unicode or a custom image belongs to `EmojiInfo` / `CustomEmojiService`.

## Startup seed

A completely empty profile would otherwise have no quick reactions. When persisted ranking state is empty, `ReactionUsageTracker` seeds the model with a deliberately weak generic prior:

```text
:+1:
:fire:
:heart:
```

Each seed starts with:

```text
count = 1
heat  = 0.5
```

The seeded model is persisted immediately. Seeds are not special after initialization: a real successful reaction reheats to `1.0`, and normal cooling/trimming can eventually evict every seed. Existing non-empty user history is never supplemented or overwritten by the seed list.

## Architecture

```mermaid
flowchart LR
    UI[PostWidget / quick reaction UI]
    B[Backend reaction request]
    E[confirmed reaction-added event]
    C[BackendChannel]
    T[ReactionUsageTracker\nserver-scoped tracker]
    M[ReactionUsageModel\nbackend-independent ranking]
    S[MLOptions persistent store]
    R[EmojiInfo / CustomEmojiService]

    UI -->|choose emoji| B
    B --> E
    E --> C
    C -->|own reaction appeared| T
    A[Account] -->|outbox confirmed own message| T
    T --> M
    M --> T
    T --> S

    T -->|top names| UI
    UI -->|resolve canonical name| R
```

`ReactionUsageModel` contains no `Backend`, network, channel or server identity. It only knows reaction names and ranking values.

`ReactionUsageTracker` owns a sixteen-entry model for each canonical server endpoint and persists it through `MLOptions`. Accounts on the same server share the ranking; different servers never share names, heat or counts. Both built-in and custom emoji use the same server-specific ranking.

`BackendChannel` records reaction usage only after the post model confirms that the logged-in user's reaction was actually added. The account also records emoji from confirmed outgoing messages.

## What counts as a use

A reaction is recorded only for this transition:

```text
our reaction absent -> reaction-added update -> our reaction present
```

These do not increase popularity:

- clicking a reaction that removes an already-present reaction;
- another user's reaction;
- duplicate/replayed reaction-added updates;
- a failed request that never appears in the post model.

### Confirmed outgoing messages

The account observes the outbox's single confirmation for a pending post, whether
HTTP or the WebSocket echo arrives first. The same per-server ranking also learns
from the author's own text. A name counts once per message, in order of last
appearance, with one settings write for the batch. Drafts, failed sends, edits,
history loads, quote blocks and code examples do not teach the ranking.
Built-in Unicode graphemes, classic smileys, named emoji and locally known custom
names are recognized without downloading unknown names. Only names are saved.

## Ranking state

Each retained entry has:

```text
name   canonical Mattermost emoji name
count  bounded familiarity score
heat   recency score in (0, 1]
```

Only the sixteen hottest entries are retained.

Ranking order is:

1. higher `heat`;
2. higher `count` when heat is equal;
3. emoji name as a deterministic final tie-break.

### Cooling

On every successful reaction use, existing entries cool first:

```text
h' = h * exp(-0.5 / sqrt(c))
```

where `h` is current heat and `c` is effective count.

The selected reaction then becomes:

```text
count = count + 1
heat  = 1.0
```

A newly seen real reaction starts at `count=1, heat=1.0`.

The approximate half-life of an untouched entry is:

```text
T_half ~= 1.386 * sqrt(c)
```

so repeated habits cool more slowly than one-off reactions without becoming permanent.

### Count aging

`count` is not lifetime telemetry. When any retained count reaches:

```text
CountAgingThreshold = 128
```

all retained counts are aged together:

```text
count = ceil(count / 2)
```

Heat is unchanged. Aging repeats for malformed/legacy persisted data until every count is below the threshold.

## Persistence

The ranking is stored under:

```text
reaction_usage/servers/<sha256(canonical-server-url)>/popularity_v1
```

The root URL with or without a trailing slash and the same URL with an explicit
default port share a ranking. Distinct installation paths and non-default ports
stay separate. On first access, an empty or seed-only ranking can recover real
history from an older spelling of the same endpoint. Histories are never added
together, and an established canonical ranking wins.

If no scoped ranking exists, only built-in names from the former global `reaction_usage/popularity_v1` are imported. Custom names cannot be attributed reliably to a server, so they start fresh.

as compact JSON:

```json
[
  {"name":"fire","count":"23","heat":0.82},
  {"name":"eyes","count":"7","heat":0.61}
]
```

On restore the model discards invalid entries, merges duplicate names conservatively, applies count aging and keeps only the sixteen hottest entries.

## Quick-bar composition

Hovering the reaction action in the post's floating action bar reveals at most
the ten hottest **renderable** names from the sixteen-entry ranking.

The ranked reactions are not a second popup. They are an inline extension of
the same floating post-action surface, inserted immediately to the left of the
reaction action. Both toolbar implementations reorder the slot and button
as one group. Hiding the group or reassigning the shared toolbar clears the
expansion. A collapsed slot adds no spacing. The extension animates its width from zero to its measured
content width while the toolbar is repositioned on every animation step. Its
right edge therefore stays anchored to the post and the ranked section appears
to grow leftward. Where space permits, the reaction button and actions to
its right stay fixed. Actions ordered before Reaction shift left with the slot.

Leaving the reaction action/inline section collapses the extension after the
same short hover grace period. Selecting a ranked reaction submits it and
collapses the extension. Clicking the reaction action itself collapses the
extension and opens the complete emoji chooser.

There is no second favorites source and no overlap/deduplication policy to
maintain.

If a ranked custom emoji is not yet available locally, that name is omitted
from the current inline extension while the shared custom-emoji resolver is
allowed to fetch it. Other ranked reactions still render normally.

The action bar is presentation-only and floats over the LongList viewport; it
must not add height to a post row or become part of consecutive-author grouping
geometry.

The post-action toolbar is reused by the virtualized list rather than
reconstructed for each row. Its symbolic action icons are pre-tinted pixmaps;
changing the application palette must regenerate those icons **in place**,
without discarding the toolbar or changing its current post target.

### Composer hover palette

Hovering the composer's emoji-picker button uses the same sixteen-entry ranking,
but it does not open or enumerate the full picker. Only the currently ranked
names are resolved.

The hover palette shows up to sixteen **renderable** ranked emoji in ranking
order, laid out row-major as two rows of up to eight buttons. It is positioned
above the picker affordance and centered over that button when the available
window geometry permits.

The palette surface uses the application's `QPalette::Base` role, matching the
chat background without copying palette state from a specific chat widget. Its
rounded one-pixel outline uses `QPalette::Mid`, which keeps the popup distinct
from both the chat surface and the adjacent composer surface in light and dark
themes. The existing compact inner padding is intentional.

Selecting one of these buttons inserts its `:name:` shortcode into the
composer.

The hover palette itself stays deliberately cheap: it contains only the bounded
ranked set and uses the shared `FlowLayout`. The full picker widget is **not
constructed on hover**. Clicking the emoji affordance expands a lower section of
the same popup and constructs the reusable `EmojiPickerWidget` only at that
moment.

The ranked section remains visible while the lower picker section is revealed.
Only the lower section animates from zero height to its usable height; the
existing ranked palette is never collapsed to zero. Because the popup remains
anchored next to the composer affordance, growing the lower section makes the
combined surface expand upward when it is placed above the composer.

Collapsing or hiding the full picker starts a short idle-retention timer. The
heavy `EmojiPickerWidget` is kept for 15 seconds so an immediate reopen does
not pay construction cost again, then destroyed if it is still closed. The
small ranked popup can remain cheap and reusable independently of that cache.

An unresolved ranked custom emoji is omitted from the current palette while the
shared lazy resolver fetches it. If it becomes available while the palette is
still open, only the small ranked palette is rebuilt; the full custom catalog is
never enumerated merely because of hover.

## Custom emoji prewarm

After successful login, MatterLeast prewarms only the hottest ten names from the current ranking:

```text
ReactionUsageTracker::instance(server).topNames(10)
    -> EmojiInfo::findByName(name)
```

Built-in names resolve synchronously and cause no network request. Unknown custom names trigger the existing lazy `CustomEmojiService` lookup and disk cache.

MatterLeast deliberately does **not** enumerate the server custom-emoji catalog or download the first page at startup. A custom image is fetched because it is actually needed by one of these paths:

- a ranked reaction is prewarmed after login;
- a message/reaction references an unknown custom name;
- the emoji picker server search returns that custom emoji.

The ranking stores names only; it never owns images, paths or backend pointers.

## Implementation files

```text
sources/reactions/ReactionUsage.h
    pure ranking, seed policy, cooling, count aging and serialization

sources/reactions/ReactionUsageTracker.{h,cpp}
    server-scoped trackers, persistence and empty-ranking seeding

sources/backend/types/BackendChannel.cpp
    confirmed-own-reaction integration point

sources/backend/Backend.cpp
    post-login ranked-name prewarm

sources/chat-area/post/reactions/ReactionQuickBarController.cpp
    animated top-ten inline toolbar extension

sources/chat-area/outgoing-post/OutgoingPostCreator.cpp
    two-row top-sixteen composer hover palette

sources/ui/RankedEmojiPresentation.{h,cpp}
    shared built-in/custom ranked-emoji rendering without catalog enumeration

tests/EmojiDialogSupportTest.cpp
    ranking, seeding, aging and persistence tests
```

## Invariants

Future changes should preserve these rules:

- there is one popularity model per server; do not reintroduce a parallel favorites model;
- the ranking model stays backend-independent;
- only confirmed newly-added own reactions and confirmed outgoing messages count as usage;
- a real use must outrank the weak startup seed immediately;
- familiarity may slow cooling but remains bounded;
- only a bounded sixteen-entry set of names per server is persisted;
- startup and hover network work is proportional to the small ranked working set, not the size of the server custom-emoji catalog;
- composer hover must read only the bounded ranking and must not enumerate picker categories or the custom-emoji catalog;
- unresolvable custom emoji must not block standard quick reactions.

The list-owned floating toolbar expires after three seconds without delivered
mouse activity in its own viewport or descendants. The existing DesktopActivitySource
observes mouse input once; the desktop post router scopes it to the receiving
list. Native system idle time and global cursor position are not evidence of
chat hover (especially on Wayland). Motion restores an expired hover session
even without a fresh row Enter; synthetic Enter alone cannot revive it.
Motion over empty space does not consume recovery; motion over the fading bar
can restore its owner. Normal Leave and idle expiry both use the same opacity
fade, but expiry bypasses the grace period and cursor containment check.
The existing Leave handling remains the fast path. The single-shot timer is
owned by the list, only armed while its toolbar is shown. A stationary mouse
inside the chat also expires; input elsewhere never extends the timer.
Presence reporting retains its original separate native/local idle policy.
