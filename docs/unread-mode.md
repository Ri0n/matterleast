# Sidebar Unread filtering

There are two independent Unread controls. Neither creates a new unread model
nor marks messages read.

## Desktop sidebar density

Channels and Activity have independent compact settings. Channels defaults to
compact and Activity to expanded. Existing saved choices take precedence.
Expanded rows show previews. Activity threads use the message balloon in
both layouts, independent of their parent channel type.

Desktop channel rows use bold text for unread activity. The trailing badge
uses the membership mention counter (root mentions in collapsed-thread mode
when available), including direct and group notifications. Live increments
are replaced by the next accepted snapshot. Threads use their own unread
mentions. Zero has no badge, and counts above 99 display as 99+.

## Activity tab (issue #277)

While another desktop sidebar tab is selected, Activity projects counts
only. The first activation after a change reconciles the latest rows before
filtering. A clean tab switch reuses the model. Changing account scope
discards stale rows even while inactive. The tab switch does not request
extra history or refresh avatars for every intermediate update.

The second left-sidebar tab is **Activity** (formerly **Unread**). It has
five independent source filters above the desktop list.
On desktop they are checkable icon-only toolbar buttons in one row, using the
message balloon for threads, the Personal silhouette for direct messages,
two people for channels, a heart for favorites and a muted speaker for muted conversations. The mute glyph
uses Qt's common style fallback when the native style cannot supply it. The
existing localized descriptions are exposed through tooltips. Each enabled
source has its own persistent highlight background; mouse focus never fills
an unchecked filter.

| Filter | Default | Meaning |
| --- | --- | --- |
| **Following** | On | Followed threads including read ones, and synthetic root mentions. |
| **Direct messages** | On | Read DMs and group conversations. Unread conversations remain eligible independently of both switches, subject to the existing mute policy. |
| **Channels** | On | Additional public/private channels that are joined/tracked and currently unread according to `ConversationsManager`, **including channels with outstanding personal mentions**. No new persistent Following membership or read cursor is created. DMs/GMs are not introduced by this source. |
| **Favorites** | Off | Adds read and unread favorite channels, DMs and group conversations across teams. Muted favorites require Muted. Other sources remain independent. |
| **Muted** | Off | An independent source of unread muted conversations (including DMs/GMs), even with Channels turned off. The old explicit-followed-thread exception remains unchanged. |

ConversationsManager indexes favorites by channel and team. A DM or GM
can match any team in its account. After conversion to a private channel,
only the destination team counts, even before old categories refresh.
Conversion immediately re-evaluates the former GM's Following row without
waiting for the membership refresh. Activity projection and activation share the same eligibility and unread
decision. Bulk read uses the unread rows from that projection.

Desktop saves Favorites under `sidebar/unreadView/favorites`. Overlapping sources count each conversation once per account.

Desktop saves the direct switch under `sidebar/unreadView/direct`. It inherits
the saved Following switch until the two diverge. Other clients keep the
combined control. At the bottom of Activity, scrolling down expands the local
DM/GM window by 25 and requests one older page per non-exhausted team for
followed threads. Each source expands only when enabled. Older thread rows
are temporary and the regular unread snapshot takes precedence on overlap.
Leaving Activity or changing sources discards extra rows and pending results.
Idle time alone never moves the reader.

The three shared filters are stored in `MLOptions` under
`sidebar/unreadView/{following,channels,muted}`, with defaults `true/true/false`.
Widgets and Quick share the same preference keys and defaults through
`SidebarQueueSources`. Each installation restores them before the first
Activity count, even when another tab opens first. Toggling one control
saves only its changed value. Opening a tab does not write preferences.
Changes immediately rebuild the view and clear any obsolete selection-retention
snapshot; they do not change the Attention tab or the server's mute/read state.
For example, Following on + Channels off + Muted on shows the old Following
queue together with unread muted conversations, without ordinary unmuted
channels.

**Settings → Sidebar → Activity** stores a rank from 1 to 99 and a **Show first** flag for each category. The default groups are

| Rank | Show first | Matching rows |
| --- | --- | --- |
| 4 | Yes | Unread personal mentions, unread Following DMs, group conversations, threads (even in muted channels), individual mentions in unmuted channels and manually marked unread rows |
| 3 | Yes | Individual mention posts in muted channels |
| 2 | Yes | Unread channel-only rows, including eligible muted conversations |
| 1 | No | Direct messages, group messages, followed threads, mentions and urgent mentions |

On desktop the General tab contains channel layout, thread history and unread
filtering. The Activity tab contains Compact Activity and a list of categories
grouped by flag and rank. Drag a handle to reorder its group. Drop a
category on a group to join it, or between groups to create a new group.
Empty groups disappear. Alt+Up/Down moves a group or divider, or transfers
a category to the adjacent group. **Reset** affects only this list.

Select a group and use **+ Divider** to place a line after it, or in the
next available gap. Select a line to remove it with **− Divider** or
Delete. Lines can be dragged between groups. The desktop editor stages all
changes until Save. Cancel restores categories and dividers together.

Opening the editor preserves the original keys and sparse ranks. The old
Show first flag remains the high part of the group rank, so equal numbers
on opposite sides stay distinct. Quick retains its flag and rank controls.
Until edited, the visual boundary follows the old flag transition. Then
`sidebar/activity/dividers` stores a bit per gap after each ordered group
(0 means no lines, -1 restores legacy placement). Moving just a divider
never rewrites ranks or flags. Empty sections do not create extra lines.

Each category is independently configurable. A channel mention post and its
channel conversation are distinct rows. The separate Attention tab retains
its own membership policy.

The highest matching group wins as a whole. A lower unchecked match
cannot lend its numeric rank to another group. Rows without a match use
priority 1. Source filters and unread counts remain independent.
Direct and group messages match conversation rows regardless of read state.
Followed threads exclude synthetic mentions. **Unread personal mentions**
shares the default group with unread DMs but can be moved independently.
It requires
both a server-confirmed recipient and an exact Markdown @username in an
observed post. Following records the latest such timestamp per conversation
or thread, scoped to the account. Synthetic rows use their own post.
Aggregate mention counts alone cannot establish an explicit @username.
No additional history is requested. Urgent mentions use server
membership counts, confirmed urgent mention posts or urgent thread metadata
with unread mentions. Manual unread uses the active Following marker and includes
public/private channel conversations promoted by Mark as unread while
acknowledgement is pending.

The view draws a single non-interactive divider between successive
nonempty sections. It never draws leading or trailing lines. Equal ranks
share descending activity order. One group gives a chronological list.
Dragging categories within a group changes only their order in the editor.
The editor stores this separately in `sidebar/activity/categoryOrder` so
the original ranks, flags and implicit divider survive a local reorder.
Threads use `lastReplyAt`, except unread Following threads with Show first
use `attentionSince` when available. Conversations use `channelLastMessageTime()`.
Unknown times sort last within a priority and ties use account-qualified keys.

Stable identity is `c:<channelId>` for conversations and `t:<threadId>`
for threads. When an unread channel is already represented by Following
(for example, an explicit Mark as unread), it appears **once**; the
model-backed Following entry wins and retains its existing resume semantics.
A personal mention may instead be represented by a Following post/thread row,
not by the channel's `c:<channelId>` identity. That separate row does not
replace the ordinary unread channel: it stays visible while `ConversationsManager`
still reports unread posts, even if the mention is opened or acknowledged.
Neither tab computes its own unread state.
The Unread tab label counts the unread entries in this deduplicated projection,
across the visible accounts and enabled source filters, before the temporary
text filter. Read Following and retained read rows are excluded; zero is omitted.
Activity's text filter operates on the already-projected queue, including the
ordinary bounded recent DM/GM catalog. It neither expands the complete cached
conversation directory nor emits catalog updates. The Channels tab alone runs
the directory search (including older cached DMs/GM); a shared sidebar text
field applies that search when Channels becomes visible. A text-only Activity
filter does not reconcile either model, and a row reorder rechecks only moved
rows against the flat filter.
A selected Following conversation may remain momentarily after being read
for click stability. It can still match a conversation category after reading.
A read Channels/Muted-only row cannot
masquerade as read Following through selection retention.

Clicking a Channels-only row asks the server for its unread post and navigates
to the returned post (falling back to the channel when the server cannot supply
one). Unlike a Following row, this view-only entry does not establish a
`FollowingModel` resume cursor. Middle-click opens its channel in a new tab.
Selection retention is ephemeral and never means a post was read. Filtering
by text continues to apply to the list.

## Icon semantics shared with Channels

Channel icons are independent of the tab or source that contributed the row:
public channels and group conversations share the two-person outline in
`ChannelIcons::conversation()`, private channels use the lock, and DM rows use
the participant's avatar. The desktop delegate and Following filter use the same
message balloon as the floating thread action. The Direct messages filter uses
`ChannelIcons::member()` from Personal. Both people icons have open shoulders.

## Channels toolbar's unread-only toggle

The *Channels* tab has a separate unread-only toolbar toggle, with its own
text-filter behavior. It does not control the Activity tab source filters.

**Settings → Sidebar → Unread mode → Ignore while filtering** is enabled by
default: typing a sidebar text query suspends the unread gate on the Channels
tree to let the user find matching read channels. Clearing the query restores
the gate. If disabled, text matching and unread matching are intersected:

```text
matchesText && matchesUnread
```

The toggle is a presentation filter and never changes Mattermost read state.
The active channel can temporarily remain visible even when it is read, to
prevent its selected row from disappearing mid-click. The fixed desktop shortcuts
for Personal, Drafts, Saved and Recent Mentions stay available on both tabs
regardless of the unread gate or text filter.

`ConversationsManager` owns authoritative channel unread/mute state;
`FollowingModel` owns the followed conversation/thread queue.
Neither the Channels toolbar nor the Unread tab may create a competing read
state machine.

The Quick sidebar uses the same projection counts for its Unread and Attention
badges, across the active View's accounts and independent of the selected tab.
Unread respects its three source checkboxes; Attention does not. Counts represent
queue entries, not individual messages. Hidden queues use a count-only projection
(no sorting or row materialization); zero hides the badge and visual values above
999 are displayed as 999+. Accessibility exposes the uncapped count. Existing
coalesced sidebar/following notifications drive updates, not additional polling.


## Unread children of collapsed categories (desktop)

When the sidebar option to show unread chats in collapsed categories is
enabled, a category's saved collapsed bit is a logical visibility gate.
Its QTreeView branch remains expanded; the Channels filter changes only
individual child rows whose eligibility changed. Native expander clicks
and keyboard collapse/expand requests are routed to the logical toggle,
rather than briefly closing the physical branch and reopening it. This
preserves surviving child indices and avoids Qt's transient collapse
animation and scrollbar clamp. Reproject the active chat and retain the
scroll offset across a toggle; a shorter final list can still clamp the
scrollbar normally. With the option disabled, native expand/collapse
behavior is unchanged.

## Desktop Channels thread trees

The balloon next to the Channels unread filter cycles through Off (default),
All and Unread. The selected mode is saved in `sidebar/threadTrees`. Children
are ordered by latest reply and start expanded. **Sidebar → Channels →
Thread history (days)** defaults to seven days. Zero selects the maximum
60-day window. The age limit applies to unread threads too.

Include followed threads and explicitly marked unread threads, even in muted
channels. A synthetic mention by itself does not qualify. The Channels unread
gate hides read children and admits parents with eligible unread children,
including hidden or older direct conversations. This does not increment
channel counters, unmute a conversation or change the Activity directory.
Search still matches conversations only. The collapsed-category unread
option includes unread thread activity.

Channels using inline threads (including the default when applicable) have
no branch and gain no visibility from thread unreads. Child labels use only
thread-specific aliases. A root with attachments and no text shows “Attachment”.

The thread context menu offers Unfollow for known subscriptions, including
history rows. Opening the menu performs no membership request. Unfollowing
does not close an active thread or clear an explicit unread marker.

Compact thread snippets resolve built-in and cached account emoji locally.
Hovering the connector gutter highlights all connectors under that parent.
While trees are on, the channel menu can disable or enable a tree even
when no children are visible. Trees start enabled. Disabling is remembered
per account and channel, hides the branch completely and removes thread-based
unread eligibility. Re-enabling restores the previous collapse preference.
Click a connector to collapse the branch.
The half-height indicator shows unread activity and expands on click. Left
and Right on the channel collapse and expand it. This preference is shared
across views and saved per account and channel. Collapsing preserves parent
eligibility and keeps even the active thread behind the indicator.

In expanded branches, keep the active docked or tabbed thread under a visible parent even outside
the window. Preserve the selected row and its parent when the last unread is
consumed. Search, category collapse and account/team scope still apply.
The fixed Personal destination has no children. Channel shortcuts keep
stepping over channels. Arrow keys and hints can target individual threads.
A drag moves the visible subtree as one block and persists only channel IDs.

## Expanded desktop rows

With compact mode off, server and category expanders share a column inside
their headers. Server headers use the Servers tab icon and a palette tint.
Categories use a muted label and rule. Rows have no tree indentation, a 12 px
icon-to-text gap and a vertically centered title and preview with a 2 px gap.
ChannelTree owns indentation at startup and on preference changes (compact
8 px, expanded 0 px). The main window form must not override it.
Channel and thread symbols use a 36 px circular background and a device-scale
mask tinted once. Colors come from the row palette, including selection.
Direct avatars and compact rows do not get a channel badge. In both modes,
clip avatars to a circle from the first paint. Presence controls only the
status indicator. The second
line is always populated. Channels tree children show the root author and activity time above the root snippet. Activity thread rows show the channel title on the first
line and the root snippet below. In Activity, only synthetic root mentions
and threads with unread mentions get an `@` prefix. The combined display label
remains available for compact mode and filtering. Channels prefer the first
unread preview or count. Read channels inspect at most 32 resident posts
for a current root, then use local activity time, profile or channel metadata,
or a translated conversation type. Painting never requests history or profiles.
