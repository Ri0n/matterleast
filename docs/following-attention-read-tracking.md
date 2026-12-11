# Following, Attention and read tracking

This document is the normative contract for read progress used by the Following
and Attention sidebar views. The central rule is deliberately simple:

> A post becomes read when the lower edge of its concrete post widget enters the
> active viewport.

Navigation is not read acknowledgement. A click, successful permalink lookup,
selection change, post materialization, or navigation highlight may cause the
viewport to be re-evaluated, but none of those events by itself marks anything
read.

This rule applies to normal channel timelines and thread timelines alike.

Read tracking is cross-cutting, so the top-level contract remains here while mechanics are split into scrolling/resume versus projection/server-acknowledgement behavior.

## Detailed documents

- [Following behavior](following.md) — normative queue membership, sorting, activation and repeated-click behavior
- [Sidebar Unread mode](unread-mode.md) — presentation-only unread filtering, Following visibility and text-filter interaction
- [Scrolling and resume cursor](read-tracking/scroll-and-resume.md) — ownership, the single read rule, sticky-bottom live tail and monotonic resume cursor
- [Projections and server acknowledgement](read-tracking/projections-and-acknowledgement.md) — Following/Attention projection rules, thread/channel acknowledgement, re-evaluation events and invariants

## Context-loading rule

Start with this page. Open only the detailed document that matches the code or invariant being changed. Do not load the whole subsystem documentation unless the change genuinely crosses those boundaries.

## Optional server read receipt providers

The Backend-owned ReadReceiptService uses the authenticated session transport, separate from the unread engine. It detects the optional installed plugins independently. A normal authoritative post is accepted by the server, not proven delivered to a recipient device. The read status is presentation-only and never advances the local unread cursor.

- `io.github.686f6c61.read-receipts`: GET the canonical DM peer watermark on conversation activation/recovery, POST after successful existing channel read acknowledgements (including partial checkpoint), consume peer-validated user-targeted WebSocket events. No DM watermark for thread replies. No self-DM receipt. The plugin's server-side membership checks and 204 responses remain authoritative. This is conversation-view evidence, not proof of individual text visibility. Native clients without the plugin event path can be reflected on reopening/recovery; there is no periodic poll in this increment.
- `mention-read-receipts`: batch up to 80 exact post IDs from materialized own mention posts or lower-edge-visible eligible incoming posts. Empty GET can probe availability; server enforces the mention audience. Channel-broadcast events only invalidate an observed own post, and its reader list comes from the author-authorized REST result; do not retain other authors' receipt details. The client never reports an offscreen post merely because a later post advanced the read watermark. Deduplication and bounded session memory, no durable cache. Failed lookups retry on subsequent evidence, not a tight timer loop. Both services treat absent plugin as unavailable until recovery; no fake delivery or read inference from presence.

Both frontends use the same compact, overlapping check geometry adapted from Psi's native `DeliveryIndicator` in `src/widgets/MamChatWidget.cpp`. The double-check slot stays stable when read state changes; the single mark aligns to the trailing edge in bubbles. The SVGs are palette-tinted and do not depend on font glyph availability. Read marks prefer the theme's link foreground rather than the selection background accent; both states use opaque colors adjusted to at least 4.5:1 contrast against the actual bubble or window surface, through the shared AppearancePalette policy.

The optional functionality follows installed server capability; per-user opt-out is not implemented here. Verify actual plugin deployments before enabling by policy. Current provider integration tests use a loopback fixture, not running third-party binaries.

### Typing author resolution

An incoming typing event may precede a profile or message. Backend requests missing profiles for known member channels through the existing batched `UserProfileService`, coalescing repeated events per user and channel. A separate profile-resolution signal updates only sources where the user is still typing. It does not renew the typing lifetime, change unread state, or revive an expired/finished indicator. Both frontends use a localized anonymous placeholder until the display name is known. The loopback test covers duplicate events, late resolution and thread isolation.
