# Channel topic hover

The one-line `ChannelHeaderTextLabel` expands multiline/overflowed
Markdown in `channelHeaderTextPopover` without resizing the chat timeline.
The overlay is still animated and stays within the ChatArea host.
The popover stacks below the Vim pane outline. It consumes wheel events
and shows neither scrollbars nor jump buttons during or after expansion.
Topics longer than half the pane height are clipped at that limit.

ChatArea reserves the count buttons' height in the title row before counts
arrive. Direct messages also reserve the avatar slot while the peer loads.
These updates must keep the timeline in place even when the topic is empty.

For channel and group headers, measure the first Markdown line at the
normal topic font size. Place it after the title and a middle dot only when
the entire preview fits alongside the action controls. Otherwise use the
existing second row. Inline and empty topics use the sidebar toolbar height.
With bookmarks the combined height matches the sidebar toolbar plus filter
and the thread header, counting layout spacing inside each row. A topic on
its own row uses the full header height with bookmarks below it.
The preview must not impose a minimum pane width. The inline popover opens
below the label, aligned
with the title, and renders the complete original Markdown including heading
sizes. Resizing only moves the same preview widget and never resolves links
again.

Unlike an instant popup, opening requires a tooltip-style mouse dwell (style
hint `QStyle::SH_ToolTip_WakeUpDelay`, clamped to 250–700 ms). Start the
single-shot show timer only on the collapsed label's Enter. Cancel it on
Leave, hiding the label, or clearing the topic. This prevents a brief pointer
crossing from opening an overlay.

Once the overlay is visible, crossing between label and overlay must not
restart the delay or destroy its rich text children. Re-entering during a hide
animation should reverse it immediately. Resize events and queued content
updates must respect a collapse through the deferred hide. Existing hide-delay and animation
behavior remain unchanged. Direct `showPopover` calls are kept for GUI tests.

The topic and expanded popover reuse the post's `UserMentionLinkifier` for
`~channel` references, including asynchronous display names and original URLs.
Clicks route through `AppNavigationService`; rebuilt text browsers reconnect
link handlers and disable Qt's automatic URL opening.
