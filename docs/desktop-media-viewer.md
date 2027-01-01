# Desktop media viewer

Tracking: #525. The desktop viewer is ported from Psi's GPL-2.0-or-later MediaViewer and MediaFilter with original license identifiers retained. The previous standalone FilePreview is replaced, not kept as a second implementation. MatterLeast owns the attachment source and account-scoped transfer/cache access. The viewer owns the source, the source snapshots attachment metadata rather than widget or BackendPost lifetimes, and asynchronous image completion is fenced by selection generation. SVG originals are not decoded locally. The gallery closes when the account's attachment data is cleared or its service is destroyed.

Images, video and audio are selected in attachment order. A timeline gallery retains metadata from a contiguous window of up to 64 posts on each side of its anchor. The position label counts locally known matches, with ellipses for unexplored history. On crossing an edge, the gallery walks the same projected channel or thread source in bounded event-loop turns. It requests the next missing row using normal scroll demand, or a prepend at an unknown oldest boundary. The source owns page size and transport. Completion re-locates the last examined post by ID before continuing, so prepends cannot change the cursor. Only the selected attachment is opened.

An opposite direction or filter change cancels pending navigation. An unchanged gap stops the scan for explicit retry. A declined request times out after 30 seconds. Account retirement and source destruction invalidate outstanding work. Other post views use the opening post's attachments. Compact video attachments use the same viewer. Fullscreen from the inline player borrows that player and returns it to its original widget if still alive; gallery-created players belong to the viewer. The existing save pipeline owns authenticated original-file saving.

The toolbar retains Psi's image/media selection, previous/next, position, loading/retry, rotation, copy, save and fullscreen controls. Downloaded/remote filters use known saved files, completed qite cache paths and complete original responses in the current account's existing HTTP disk cache. HTTP previews and thumbnails do not imply that the original is downloaded. Availability is queried only when the filter excludes a download state; there is no duplicate persistent download flag that could survive eviction. Other files and partial availability are not yet exposed, so their buttons are omitted. Each explicit open resets all four filters together. Both download states are initially included, so selecting the opening file needs no extra cache lookup.

## Opening geometry and keyboard actions

The initial gallery minimum is 680 × 360. A large explicitly opened image
may grow the current initial size proportionally, capped at 75% of the
available monitor width and height, without reducing an existing window or
upscaling the image. The attachment source publishes original dimensions
from the existing BackendFile metadata before asynchronous decode; use those
to size a newly created viewer before its first show. If dimensions are
unknown, X11/Windows can grow once on decode and clamp the decorated window
to the work area. On Wayland, do not resize an already mapped window
automatically: the compositor owns top-level positioning and we cannot
correct an off-screen position. Unknown dimensions therefore keep the
initial size on Wayland. A subsequent decode, next/previous navigation,
filter change, manual resize or window-state change cannot trigger another
automatic growth for that opening. Existing toolbar minimum size takes
precedence on exceptionally small work areas.

The save toolbar slot changes to Show in file manager when the selected
attachment has a registered, existing user-owned destination. The
account-scoped AttachmentService publishes successful saved-file registration;
the gallery refreshes only its matching selection without advancing the
image revision. HTTP/decoder cache paths do not count as user saves. Neither
saving nor revealing changes the clipboard. Ctrl+S and the context menu
remain Save As, allowing another copy. If the saved file disappears, the
toolbar falls back to Save As. The reveal implementation is shared with
ordinary attachment cards: native file selection on Windows/macOS and
asynchronous QtDBus FileManager1.ShowItems with a directory fallback on X11.
Do not spawn a host dbus-send from a bundled application. On Wayland use
QDesktopServices to open the containing directory with Qt's desktop
activation support, then request FileManager1.ShowItems for the exact file
when the application loses activation (or after a bounded one-second timeout).
Directory opening alone can restore an unrelated previous selection.
Superseded pending selection requests are cancelled. An empty FileManager1
StartupId can leave the manager behind the viewer, so do not rely solely
on ShowItems for activation. This is a best-effort two-stage workaround
rather than a guaranteed activation-token handoff; native desktop behavior
must be checked interactively. Log D-Bus failures and rejected
directory-open requests.

Window-scoped standard Copy, Save and Close shortcuts and Ctrl+R
(clockwise rotation) invoke the existing toolbar/save actions rather than
duplicating transfer or clipboard policy. Copy/rotation are image-only.
Existing F/F11, Esc, arrow navigation, wheel and Ctrl+zoom bindings remain.
The tests cover opening geometry, metadata before first show, navigation
and manual-resize cancellation, and shortcut routing with toolbar focus.
Native Wayland placement still needs interactive verification.

## Remaining
- Refresh active filtered selections as transfers change without jumping away from the current item; expose offline/partial availability and wire settings persistence.
- Verify CI and interactive Qt5/Qt6 desktop behavior, especially borrowed video return, wheel routing over video surfaces, mixed attachment order and account teardown. Existing FilePreviewTest now exercises the replacement viewer's fit, zoom, wheel, keyboard and toolbar navigation; PostAttachmentListCompactTest covers projected-source paging, delayed completion across a prepend, retirement and borrowed-player return on navigation.
