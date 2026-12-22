# B3 — Qt Quick long list and timeline

The shared `Mattermost::TimelineModel` now lives in `sources/chat-area` and is compiled once by `matterleast-core`. Historical references below use its former name, `MobileTimelineModel`. Quick supplies viewport measurements, input and read eligibility. Other frontends must supply their own evidence for visibility.
Status: in progress after #473 (initial Android client accepted). [Roadmap](../android-architecture-plan.md), [A6](a6-long-list-and-timeline.md).

## Existing / constraints
Desktop LongListWidget and shared engine after A6 are reference; source contracts stay in [long-list](../long-list-architecture.md) and [post sources](../post-source-architecture.md). AnyKeep has QML shell, but no assumption its list solves MatterLeast sparse history. No QML in desktop build, no mobile code in ChatArea/ChatLogWidget/OutgoingPostCreator.
## Target
Generic QuickLongList component under mobile UI (or its reusable subdirectory), not chat-specific. C++ Qt Quick adapter wraps common MIT engine from A6; QML declares delegate and interaction. Prototype Flickable/custom QQuickItem vs ListView and choose based on ability to use engine as sole geometry owner. Bounded object pool keyed by stable row identities; unavailable slots contribute estimated extent only, not placeholder delegates. Engine owns anchor, demand, eviction, seek, visibility; Qt Quick owns touch/flick/scrollbar, scene geometry application and rendering. Account for keyboard resize, density/fractional measurement, delayed image height, delegate reuse and async measurement stale identity. Use same source/controller for channel/thread and other generic lists where suitable. No full-history Repeater or JS duplicate engine. ChatTimeline renders real content, separators as decorations, reactions, links, pending and read state.
## PRs / checks
B3.1 minimal generic list demo with synthetic sparse and huge range, engine parity fixtures; B3.2 adapter + source/controller binding, no new source truth; B3.3 message delegates, unread/seek and composer interactions; B3.4 real-device performance and parity. Test touch fling, fast seek, large extent, prepend/replacement, variable heights, process resume and focus/read gating. Qt Quick tests only mobile/optional test target; existing desktop jobs do not discover QML. Record actual chosen implementation and measurements, no unverified promise. Initial prototype in [basic text client](b2-basic-text-client.md): bounded Quick delegate projection using LongListCore geometry, with real channel/outbox sources. Generic C++ adapter extraction, parity fixtures and real-device measurements remain open.

## Read observation slice

Quick reports read observations only from current resident delegates with a fresh measured height and matching applied position. LongListCore::visibility supplies the lower-edge rule; AbstractPostSource selects the newest authoritative post, and ManualUnreadVisibilityGate protects remote manual-unread rewinds. Inactive/hidden/background/moving views and open popups suppress observations. MobileController forwards accepted observations to the existing FollowingModel::observeVisiblePost, with the exact source tail and session eligibility. This adds full channel acknowledgement and local partial progress through existing shared policies; server partial checkpoints, passive bookmark restore, and full generic list extraction are still open. Headless timeline tests exercise inactive views, oversized rows, rematerialization and manual-unread gating. CI and device validation pending.

### Stationary read observation

Restarting the 120 ms timer on every model update could indefinitely defer
both the local unread count and the final channel read. QuickLongList now
coalesces notifications without moving an existing deadline. Motion, a
pending scroll sample, thumb dragging or loss of eligibility cancels it.
Main.qml supplies foreground and popup eligibility. MobileTimelineModel
still requires measured authoritative lower edges. An isolated Qt Quick
run with updates every 40 ms reproduced starvation and sampled after the
change. Quick smoke and the model test passed in CI. Physical Android
verification is pending.

After navigating to a thread root, a measured tail can release the restored
anchor even with zero scroll range. In that case Quick requires every thread
row to be authoritative, resident, measured and lower-edge visible. A fitting
estimate alone must preserve the anchor. Root observation remains independent
of following the thread and of sticky bottom. The four-row timeline regression
covers an estimated middle row and a subsequent append that overflows the
viewport. Offscreen Quick sampling passed with a synthetic four-row model.
Physical Android verification remains pending.

The [shared unread arrow](../read-tracking/scroll-and-resume.md#shared-unread-edge-shortcut)
remembers a jump to an oversized unread post separately from read progress.
A repeat can reach the tail before the post's lower edge is visible. Tests
cover immediate and delayed measurement and upward cancellation.

## Resume and read checkpoints (next B3 slice)

Use the existing ViewNavigationSession location and semantic viewport anchor (post ID and fraction, never an absolute history index). On chronological history traversal restore the exact selected location (including an empty sticky-tail anchor), load a bounded channel context through PostRepository when the post is cold, and adopt it through ChannelPostSource. Suppress reads until the target has a current measured authoritative position or the user explicitly scrolls/jumps. A transport-only suspension preserves the Account-owned source, leases, geometry and draft; logout/expiry/membership removal still destroy it synchronously. Partial checkpoints use FollowingModel's existing channel checkpoint API, require an authoritative concrete next post, debounce new observations and fence completion by channel context/generation. No retry loop. Full tail repair uses the shared reconciliation. Device/CI validation pending. Automatic cold-start opening of the last conversation (rather than selected profile), complete multi-account merged projection, generic adapter extraction and thread/queue parity remain open.

- Bookmark review: use LongListCore's existing center/bottom viewport-relative fraction (not item-local fraction), including negative fractions and desktop-origin bookmarks. Initial Flickable geometry explicitly applies the model offset rather than resetting it. Preserve the manual-unread gate across transport replacement. Ordinary channel activation is a new visit, not history traversal: do not import a previous viewport anchor. Use the current root-unread edge when available; if no roots are unread, retain sticky end even when a followed thread has unread replies. History Back/Forward preserves the exact conversation bookmark; parent Back retains the existing parent timeline or restores its semantic anchor. Explicit post navigation uses its target, not an unrelated history anchor. Quick smoke covers history restoration and fresh channel entry with old anchors; CI/device verification pending.

## Basic thread navigation

Root messages expose a thread affordance and live reply count. The same phone page uses Account::createPostSource with the root ID (ThreadPostSource + outbox), root-scoped drafts, send/retry, FollowingModel read observations and thread timestamp checkpoints. Back returns to the parent channel and restores its bookmark. The temporary root residency lease bridges the source transition. Cold thread bookmarks use loadPost and the existing thread seek placement; never adopt a channel context into a thread. Thread follow/unfollow, thread queue, manual thread mark-unread action, thread title refinement and end-to-end device verification remain open. The desktop behavior and protocol are unchanged.

- Post interaction slice: long-press menu with copy text/link, thread entry, save/remove, pin/unpin, manual unread, and own edit/delete. Desktop icons and existing PostCreateService/FollowingModel/Backend actions are reused. Canonical source identity and conversation generation are checked again at dispatch. Editing keeps existing attachments and quoted fallback, and reports success from REST before closing the editor. Manual unread installs the shared visibility gate before dispatch. Reply counter only occupies space when replies exist. Typing uses the active authoritative source and existing Backend transport throttle; overlay is shown at the tail only. Reactions picker, forwarding, quoted reply composer and collection UI are still separate. CI and device checks pending.

- Extracted PostCollectionPager to the shared core: demand-driven Saved/Recent Mentions/Search requests, duplicate suppression, generation cancellation, session retry and one-page exposure of complete server snapshots. Desktop PostCollectionView now consumes the pager; UI ownership remains separate. This is the common basis for mobile collections. No QWidget dependency introduced.

- Mobile collections use the extracted PostCollectionPager and virtualized ListView (dense collection, not a sparse channel source), preserve original post identity, do not update timeline read cursors, and return to the collection on Back from an opened result. The shared timeline payload builder now also feeds collection message/media rendering. Full desktop collection parity and device validation remain pending.

- Unread/Attention queue parity slice: reused SidebarQueueSources, UnreadProjectionPolicy and FollowingNavigation, with no duplicate filtering/order/resume implementation. Queue generation fences navigation after Back or switching sections; a cold thread uses the shared root bootstrap. Mobile currently uses the selected account's queue; combined active-view accounts and persistent filter preferences remain open. CI/device validation pending.

## Generic Quick list adapter

The QtCore-only `VirtualListModel` now owns the bounded row projection model, geometry/offset transactions, measurement, remapping and keyed delegate reconciliation. `MobileTimelineModel` derives from it and retains only source demand/leases, payloads, post bookmarks and read policy. `QuickLongList` consumes generic list roles/properties and emits viewport activity; timeline-specific pagination and read timer live at the conversation page. The generic model is compiled in matterleast-models and tested on both Qt 5 and 6 without QtQuick or Mattermost objects. Existing mobile timeline tests continue exercising protocol-specific behavior. Device performance measurements remain open.

### Desktop invariant audit — resident window and sticky end

The desired range is now a demand/protection window, not the destruction boundary. `VirtualListModel::materializationIndices` retains surviving residents up to the bounded budget, delegates eviction to `LongListCore::evictionPlan`, and leaves availability/demand with the source. Ordinary pixel movement inside the same logical buffer does not regenerate row payloads. Bottom intent is exact (one pixel above maximum is not sticky), and a fitting viewport does not invent new sticky intent. Regression tests cover retention, budget, no-op movement and exact tail behavior. Remaining discrepancies: persistent seek locks and seek generations, batched asynchronous height measurement, explicit physical geometry confirmation; evaluate on real devices. This is an incremental parity change, not a performance claim.

- Quick thread follow/unfollow uses ThreadFollowService and its followingChanged signal. Initial query and mutation completion are fenced to the active conversation and transport; no synthesized team ID for DM/GM. Shared unfollow now checks actual DELETE completion, as HTTPConnector supports response callbacks, rather than reporting optimistic success unconditionally. The existing queryFollowing API still conflates unavailable and unfollowed; explicit failure-state refinement and authenticated device verification remain open.

- Measurement parity: Quick now coalesces height hints, then commits a batch of resident measurements with one anchor transaction in C++. Each delegate occurrence/payload/width generation has a distinct revision; late reports from replaced or evicted delegates cannot measure a new occurrence with the same key. A pending height change invalidates lower-edge evidence until committed, and unchanged heights do not republish geometry. Generic tests cover batched/no-op/stale reports; the timeline rematerialization test now exercises actual budget eviction rather than assuming every jump destroys the old delegate. Real Qt Quick polish/paint timing and persistent seek lock parity still require review.

- Semantic bookmark/permalink placement now retains its explicit center/bottom fraction after the initial authoritative measurement releases the read gate. Later reflow, resize and structural geometry changes use the same LongListCore placement formula and resolve the target by stable post ID. Direct scroll/scrollbar press, explicit unread/latest navigation and source teardown release the lock. This is a persistent semantic-anchor slice, not full random-thumb seek generation parity; device verification and CI pending.

### Random thumb seek adapter

Quick scrollbar press/release now separates preview motion from network seek demand. On release into a sparse window, VirtualListModel uses LongListCore::beginSeek, seekRange, resolveSeek and seekOffset, keeps the seek generation through width reset/identity remap, shifts navigation before prepend/removal, and recenters after measured reflow. Explicit scroll/navigation cancels it. MobileTimelineModel tracks exact source request ranges and local demand epochs; superseded ranges no longer block a new seek, with at most three outstanding range requests and no identical concurrent range (completion currently carries coordinates only). Read observations/bookmarks are suppressed during thumb drag and until the seek target has matching measured geometry. Tests exercise delayed old/new demand and resize/prepend. CI and real-device interaction pending. This uses release-time seek rather than desktop's debounce-during-drag; touch-fling and cold earlier-boundary retry still require review.

- Compatibility before-first pagination now has its own completion notification propagated through decorators. The view no longer retains an `_earlierPending` flag that could never be released by a range completion. The source remains responsible for in-flight deduplication; top-edge thumb release also requests the next earlier page when available. Added regression coverage for repeated explicit earlier demand and exhausted boundary.

- Final architecture review (#480): pending semantic restoration and subsequent reflow lock use the same offset calculation in MobileTimelineModel, retaining the distinction between a cold unresolved target (keep waiting) and a lost established lock (release it). VirtualListModel uses its existing atTail accessor instead of an identical atEnd wrapper. LongListCore remains the geometry/range/eviction owner; the Quick adapter retains only presentation transactions, and the timeline retains post identity, read evidence and source-demand correlation. Existing semantic bookmark/reflow and seek tests cover these paths; no new fixture. Real-device seek/performance acceptance remains separate.

- Performance follow-up: thread timestamp timer and display-mode changes now update only the resident timestamp strings and reuse the existing keyed reconciliation/revision fence. They no longer rematerialize message payloads, structured cards, attachments and reactions, acquire residency leases or dispatch range demand. Normal source/viewport updates still use the authoritative refresh path. QtCore geometry and measurement policy unchanged. CI and actual Android frame/CPU measurement pending.

- #512 kinetic scrolling: ordinary geometry publication updates resident `rowTop` positions synchronously before publishing the anchor; payload/residency reconciliation remains deferred. `QuickLongList` distinguishes passive anchor correction from explicit navigation. While dragging/flicking it rebases the coordinate system using opposing Flickable margins and an inverse row-container translation, rather than assigning `contentY` (Qt's setter resets the native motion timeline even on redundant writes). Scrollbar and model viewport coordinates use the same translation. Explicit navigation clears the rebase and stops motion; idle corrections still position normally. No second motion integrator or private Qt API. Unknown-count history requests start a viewport before the top while moving, with the existing source deduplication and top-edge fallback. Existing model test verifies synchronous positions and Quick smoke exercises a real flick across prepend. CI/device verification pending; if the request completes only after reaching the old physical boundary, motion can still end naturally.

- Edit marker parity: the timeline and collection delegates use the existing server `edit_at` projection, not `update_at`. Both frontends reuse the outlined edit resource; mobile places a passive icon in the bubble header (including own messages) instead of appending text to the timestamp. No protocol, cache or list ownership change. Desktop author-run continuations with edits retain a header so the mark is always visible. Widget/Quick regression checks added; CI and device validation pending.

### Message multi-selection

Live chat/thread rows opt into short tap for the existing post actions popup,
long press for whole-message selection. Collection navigation retains its
existing gestures. A left gutter in selection mode supports a fixed select
or deselect sweep over measured resident row identities, including variable
heights and edge autoscroll; normal drags outside it remain Flickable gestures.
Selection belongs to the conversation controller, with post body residency
leases, not delegates or logical indices. Back, conversation/session changes
and deletion release the leases. Copy uses timeline order. Delete requires
confirmation and a wholly own-post selection, and revalidates every operation.
No bulk forward in this slice. No change to timeline geometry ownership or
read acknowledgement policy. Host smoke and device verification are required.

### Swipe arbitration with vertical scrolling

Message and sidebar-tab swipes share a horizontal DragHandler that observes the native centroid while its grab is passive. Start a swipe only beyond twice the platform drag distance (at least 24 logical pixels) and with horizontal displacement at least 1.5 times the vertical displacement. A vertical/ambiguous initial drag is rejected for the touch sequence, so later sideways drift cannot turn a native Flickable scroll into a message or tab gesture. A native Flickable already dragging vertically also blocks acquisition, including when a delegate is materialized mid-scroll. Disabled swipe directions cannot acquire the exclusive grab. The existing release/commit thresholds and exact post/scope checks remain unchanged. Test real touch paths through a Flickable, including vertical-then-horizontal drift, diagonal movement, both deliberate swipe directions, short gestures and an unavailable direction. Physical Android timing and host Quick CI remain to be verified; shared engine and transport ownership are unchanged.


### Retained channel on thread navigation

Opening a thread from an active channel no longer tears down that channel's
source, resident leases, measured geometry or Quick delegates. The controller
owns one channel model and one thread model; the same viewport/delegate type is
used for each, with the composer still shared and bound to the exact destination.
Only the channel matching the current account, channel object and view can be
retained. Its hidden viewport stops native scrolling, read observation, typing,
and viewport/height synchronization; source updates continue through the normal
live source and keyed reconciliation so changes are present on return. Hidden
layouts are not allowed to replace visible height measurements. When reactivated,
the viewport applies the model's current offset rather than seeking a cold
bookmark. Direct thread entry from Activity still returns to that Activity
origin. Leaving the channel/view/account, logout or membership retirement
releases both source chains; leaving a thread releases its thread source.
No unbounded page cache or extra backend/cache owner is introduced.

The title in a thread is a link to the root in the parent channel. An
ordinary post link could reopen the thread when its root has replies.
MobileController registers the expected post before asking the account's
`openThreadRootInChannel` to resolve it, including synchronous cache hits.
The existing centered post anchor takes precedence over the saved scroll
position. The title's tap handler yields to a horizontal history swipe.
The host smoke test taps through to a root with replies and checks its
centered position in the retained channel. An isolated narrow-header check
passed offscreen. Physical touch and screen reader verification are pending.

Regression coverage in the host Quick smoke exercises a scrolled channel,
thread navigation, live channel insertion while hidden, intact parent source and
delegate identity, retained offset, inactive read observation, retired thread
source and the shared composer. CI and physical device profiling are pending.


### Cold bookmark startup and optional bubble content

When a semantic bookmark has no mapped index, the controller is already
resolving that context. The mobile model must not materialize or request the
default tail viewport in parallel. Source-level cache hydration and validation
remain intact (the authoritative source may need the tail to establish exact
coordinates). Resume normal viewport demand once the target maps, or if
explicit navigation cancels restoration. Keep the latest/unread action
available even if the unresolved bookmark is currently at the default tail.
This prevents constructing a transient second set of delegate rows.

Live bubbles use synchronous conditional Loaders for quotes, poll cards,
call/meeting actions, image grids and retry actions, rather than constructing
their entire invisible subtrees for plain messages. The same data bindings,
geometry and event handlers apply when content becomes available. No visual
placeholder or delayed loading for actual present content is introduced.
The model test exercises an unrelated cache suffix arriving before the target
and cancellation; Quick smoke verifies optional subtrees only exist when
needed and can be changed on a living bubble. Device profiling remains pending:
the existing REFRESH counters include synchronous QML creation but not later
layout/paint.

### Delayed preview geometry

Resident delegates can be outside the clip. Main.qml bounds preview eligibility
to intersecting rows plus one screen ahead during native motion, excluding thumb
seeks and parked views. MobileTimelineModel remembers the last nonzero motion
for shared measurement anchoring after a fling. VirtualListModel retains its
existing relative coordinate correction and semantic/tail precedence. The
MobileTimelineTest regression covers late measurement and reversal. Qt CI and
physical-device verification are pending.

A newer reply can mask a visible root in the monotonic cursor. Sample the exact thread root after the manual gate even when the newest row has not advanced. The controller validates active source identity before forwarding the observation. Keep the original channel span for navigation. MobileTimelineTest covers measurement and earlier unread positioning. Qt CI passed. Device checks are pending.

### Touch delivery

The timeline already uses synchronous drag. Qt Quick can still defer and
merge moves before gesture recognition. The mobile executable sets
`QML_NO_TOUCH_COMPRESSION` before startup for all Quick surfaces, including
the host smoke test. This Qt implementation switch should be rechecked on
Qt upgrades. More events may increase input work on high-rate devices.
Flickable retains its native velocity sampling, bounds and deceleration.
Viewport sampling for residency remains throttled independently.

The mobile entry point caps the Qt drag distance at five logical pixels.
Qt 6.12.1 normally uses ten, grabs on crossing and moves on the next
sample. This also affects tap cancellation and other mobile drags. Check
taps, text selection and diagonal swipes on hardware. Horizontal actions
retain their separate minimum activation distance of 24 logical pixels.

With Qt 6.12.1 and synchronous drag, a synthetic touch at 12, 24 and
36 logical pixels produced content travel of 0, 24 and 36. Reducing the
threshold still left one skipped sample. Disabling synchronous drag
delayed movement further and left a permanent offset during the drag.

Channel and thread timelines opt into a passive touchscreen PointHandler
in QuickLongList. For a vertical start from rest it applies just the
threshold-crossing displacement, clamped to the translated bounds.
Flickable continues from the original press position on the next update.
Keep synchronous drag enabled and recheck this handoff on Qt upgrades.
The first displacement counts as scrolling for read suppression, anchor
correction, history demand and swipe arbitration. Cancel seek and restore
once per gesture. Leave text selection, thumb drags and other lists on
their existing paths.

Host Quick smoke passed with a MessageBubble inside QuickLongList. It
checks tap jitter, immediate movement at six pixels, equal downward steps
of twelve pixels, one start signal, horizontal gestures and release
momentum. The signed arm64 Debug FCM build installed and launched.
Check slow tracking, quick flicks, holding before release and history
prepend on hardware. Host tests cannot establish input-to-display latency.

### Short reversals in long histories

A small change to the desired range used to rebuild every resident message
map, including rows retained well outside the clip. This work grew with
the populated delegate budget. TimelineModel now reuses resident maps by
stable key during viewport-only refreshes. An unchanged projection keeps
its leases, status watch and timestamp timer. Demand still runs so a
direction reversal can prefetch a missing range. Full updates continue
to rebuild presentation, including when coalesced with movement.

MobileTimelineTest exercises short reversals in a synthetic long history,
zero repeated body reads inside the warmed window, and content updates
queued on either side of a scroll. The model and virtual list suites
passed on Qt 6.12.1. The initial touch fix felt smooth on hardware.
Short reversals deep in history still showed stalls with payload reuse alone.

### Offscreen message creation and frame pacing

Device traces showed a separate cost after payload reuse. Adding a new
row to a full projection could still synchronously construct a bubble
during reconciliation. Stalls on a warmed window need separate evidence
because those gestures may not reconcile any rows.

The channel and thread Repeaters keep lightweight Loader slots. During
motion Qt Quick may incubate a new offscreen bubble across frames. The
decision uses the shared model's measured or estimated height. A pending
slot that intersects the viewport must finish synchronously. This does
not move QML bindings to a worker. A single expensive binding or a fast
fling that overtakes incubation can still stall a frame. Only a completed
item can report height under its slot's current revision.

Keep already loaded bubbles and their layout alive. Zero opacity outside
a screen-aligned buffer excludes distant subtrees from painting without
changing child visibility or invalidating heights. The buffer includes
the viewport and at least one screen on either side. Only nearby rows
track the precise preview window and drag state. Never quantize contentY
or rowTop. Quick smoke flings away from a measured tail, checks that it
reaches zero opacity and returns to the same bubble. Physical Android
testing on the signed Debug build found substantially smoother scrolling
deep in history. Occasional longer GUI frame intervals remain. Release
performance and actual presentation timing have not been measured.
