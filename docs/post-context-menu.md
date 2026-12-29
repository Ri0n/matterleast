# Post context menu and message selection drag

## Single delivery path

`PostContextMenuRouter` (`sources/chat-area/post/PostContextMenuRouter.cpp`) is an application-wide event filter installed via `Q_COREAPP_STARTUP_FUNCTION`. It intercepts **every** `QEvent::ContextMenu` whose receiver is a descendant of a `PostWidget`, forwards it to that `PostWidget` with the original global position, and consumes the original event.

Consequences:

- Child widgets inside a post never see their own `ContextMenu` event. `contextMenuPolicy`, `customContextMenuRequested`, `contextMenuEvent()` overrides and object-level event filters on post children (attachments, `QTextBrowser` viewports, code blocks) are dead code for right-clicks.
- Application event filters run before object event filters, so installing a filter on a child does not get ahead of the router.
- All per-target items must be resolved inside `PostWidget::showPostContextMenu(globalPos)` from the click point.

## Keyboard actions

Settings → Navigation → Context menus controls the visible built-in actions
and their menu-local shortcuts independently of Vim mode. Message hover
controls visibility on both the shared and standalone toolbars. The Message
group covers right-click, More actions and keyboard hints in both chat and
thread views. Channel and Direct/group message settings apply to the sidebar
and conversation header. Activity rows use their parent conversation. Thread
settings apply to the thread header.

The Widgets catalog in `ui/ContextMenus.cpp` maps stable IDs to each group.
Eligibility remains with the action builder. Shortcut fields remain editable
when their entries are hidden. Only visible entries activate shortcuts. Toggle pairs share one ID.
Submenu settings apply to the parent entry. Dynamic choices and plugin
entries keep their existing behavior. Move up and Move down reorder built-in
entries within each group. Stored order uses stable IDs, so hidden and conditional
actions keep their places. The hover group controls button order from left to
right. Reset restores order, visibility and shortcuts for the displayed group.
Changes take effect on acceptance and persistent menus read them on opening.

Visible link and selection commands lead the message menu. The default order
is **Copy link to clipboard**, **Copy selected text**, then **Quote selection**. Their
relative order follows settings. Hidden commands stay in the expansion list.

A half-height arrow at the bottom reveals applicable built-in actions hidden
in settings. Click it or select it and press Enter, Space or Right. The actions
replace the arrow in configured order for this opening only. They have no
shortcut labels or active bindings. If all applicable commands are hidden,
the menu starts with just the arrow. The hover toolbar has no expansion row.

Expansion never adds the combo itself. When the combo is shown, expansion
also omits the individual command already available by clicking the combo.
**Open in current tab** remains independent.

**Open thread (combo)** is shown by default in place of the separate entries. It uses the **Open thread**
and **Open in new tab** shortcuts even when their separate entries are hidden.
With one binding, the combo uses that action's name, icon, shortcut and click
behavior. With both, it shows **Open thread** and the two shortcuts separated
by a vertical divider. With neither, it shows **Open thread** without a shortcut.
Clicking opens the thread normally unless only the new-tab shortcut is set.
Both bindings participate in conflict checks while the combo is visible.
The settings catalog and action builders share stable message and hover IDs.
The combo derives its click target and the entry omitted from expansion
from the same pair of bindings. Each shortcut targets the corresponding
action by its stable message ID before preferences hide individual entries.
Closing the menu restores their visibility before dispatch. A missing or
destroyed target cannot redirect a shortcut to a different action.

**Open in current tab** is hidden by default and has no default shortcut.
Enable it under Message to open a thread in the active tab regardless of the
ordinary thread-opening preference. Existing thread tabs are reused and
pinned tabs are protected.

By default, `t` opens the thread from a channel and `T` opens it in a new tab.
`e` edits, `r` replies, `l` copies the message link,
`s` toggles saved state, `Shift+F` toggles thread following and `p` toggles pinning.
Forward (`f`), Mark as unread (`u`), Remind me and Copy message text are
visible by default when available. In Vim mode, f and a message header label open this
menu without an attachment target.
Only enabled actions offered by this menu participate. Letter shortcuts do not
belong to the composer.

## Target resolution

`showPostContextMenu` uses `childAt(mapFromGlobal(globalPos))`, the same widget Qt chose as the event receiver:

- Image attachments: the hit widget is `QLabel#imagePreview` inside `AttachedImageFile` (inside the `PostAttachmentList` `QListWidget` viewport). Walk up to `AttachedImageFile`.
- Markdown images such as `![](/api/v4/files/<id>)`: these are rendered inline inside a `MessageContentWidget` `QTextBrowser`, and `PostAttachmentList` skips the matching attachment. `MessageContentWidget::inlineImageAt()` hit-tests with `QAbstractTextDocumentLayout::imageAt()`. Do not hand-roll `cursorForPosition()`/`QTextFragment` geometry: cursor positions are insertion boundaries and resolve to neighbouring text.
- Links are different: `PostWidget::hoveredLink` is hover state set from `QTextBrowser::highlighted`, so it does not depend on context-menu event routing.

`Copy image` puts a decoded `QImage` of the original file (`/api/v4/files/<id>`) on the clipboard and falls back to the rendered preview when the original cannot be downloaded or decoded.

## Default post activation

`ClickableLabel` accepts a handled left release before emitting `clicked()` so opening the author profile cannot also activate the row. A plain left press and release that propagates to `PostWidget` activates its existing thread action (or, in a collection, the existing jump action). The router tracks the physical gesture so an accepted child press, a button/slider, a modifier, or a drag cannot accidentally become a post click. Read-only text editors explicitly ignore a non-link release with no text selection; text clicks wait for the platform double-click interval so word selection remains available. A third press in the same text viewport, within that interval and the platform drag distance of the double click, continues the text selection. The router keeps that gesture when cancelling the pending single click. If the editor leaves the third release unselected, select its text block without starting navigation. Collection rows connect `PostWidget::defaultActivated` to their jump button instead of duplicating navigation policy. A post in an already-open thread does not reopen that thread.

A plain left click on a selectable author name in a channel or thread inserts the account username as an `@mention` in that area’s writable composer. The router keeps the native label release for selection and suppresses row activation. Dragging across the name still selects text. The avatar opens the profile.

## Message selection drag

The same application filter owns starting a drag-selection of whole messages:

- Any left press inside a post remembers that post as the origin, whichever child received it and whether or not the child accepted it. Ignored presses propagate past the post to the list viewport; that step must not reset the origin.
- While the cursor stays inside the origin post, the press keeps its ordinary meaning (text selection, link activation, image click).
- When the cursor leaves the origin post, the router clears its text selection, starts `ChatLogWidget::beginMessageSelectionDrag()`, and consumes further moves and the release. Later posts join or leave the range as the cursor enters them.
- A drag originating in a plain text viewport remembers the original document cursor. Returning to the origin suspends whole-post selection, clears the selected range, and restores text selection from that cursor. The checkbox gutter remains visible without remeasurement until release; leaving again resumes whole-post selection. On release after returning, cancel whole-post mode only after computing the final text cursor, so removing the gutter cannot shift the selection endpoint.
- `PostWidget` has no mouse handlers of its own for this. `PostAttachmentListWidget` ignores mouse input and `AttachedImageFile` opens its preview only on a left click without movement, so attachments do not swallow the drag.
- A press on a link with a scheme still starts a link `QDrag` inside the post. That nested drag loop bypasses message selection by design.

Regression coverage: `tests/PostDragSelectionTest.cpp`, `tests/PostImageContextMenuTest.cpp` right-clicks through the `QWindow`, so Qt performs real hit-testing and the router is active.

The desktop Reply hover action and context menu invoke the same quoted-reply controller for the current post. The shared list toolbar retargets the action on hover handoff and hides it when the post has no composer.

## Exclusive text selection within a post list

On the first delivery of a physical left press, the existing router asks the enclosing PostListWidget to clear text selections in its materialized posts, including other rich-text fragments and code editors of the same post. The receiving editor alone keeps native Qt selection handling (including Shift-click and text drag). Empty viewport presses clear all text selections. Other chat logs and whole-message checkbox selections are not modified; right-click keeps the current selection for context-menu actions. No scan on mouse movement or through unmaterialized history.

The Save action uses an outline or filled bookmark according to the active
session's flagged-post state. Both the shared hover toolbar and standalone
post chrome update on preference changes, including hover handoff and palette
changes. The context menu uses the same silhouette. Saved results count as
saved even before preferences arrive. Draft rows offer Delete draft in the
menu and as their only hover action. It removes the exact local draft key.

Only Pinned offers Unpin message on the hover toolbar. The toolbar and menu
share the session's pending state for that post across row replacement.
Resetting the session clears pending pin changes because transport reset
discards their completion callbacks. If the hovered row survives a reconnect,
the toolbar tracks the replacement session.
A rejected mutation leaves the pin intact and allows a retry. After a
successful unpin, a failed refresh removes the confirmed target from the
local pinned snapshot and preserves the other pins.

The interactive desktop context menu also offers **Quote selection** for non-whitespace selected text when the post has a composer. It captures the existing exclusive text selection and delegates insertion to QuotedReplyController. Full Reply remains available. The selection is not a whole-message checkbox operation or a thread action. See [quoted replies](quoted-replies.md#partial-text-quotes).

The follow action resolves the current post to its root in the exact account and
channel. The root-post hover bell toggles the subscription directly. The tooltip shares the
context-menu action label, and an unknown membership is resolved on click.
The thread header and both
message actions observe confirmed service updates and share the session's
one-in-flight mutation per root. A missing membership permits Follow. A
transport failure leaves membership unknown until a later lookup.
