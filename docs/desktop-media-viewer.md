# Desktop media viewer

Tracking: #525. The desktop viewer is ported from Psi's GPL-2.0-or-later MediaViewer and MediaFilter with original license identifiers retained. The previous standalone FilePreview is replaced, not kept as a second implementation. MatterLeast owns the attachment source and account-scoped transfer/cache access. The viewer owns the source, the source snapshots attachment metadata rather than widget or BackendPost lifetimes, and asynchronous image completion is fenced by selection generation. SVG originals are not decoded locally. The gallery closes when the account's attachment data is cleared or its service is destroyed.

Images, video and audio are selected in attachment order. In a timeline, the current implementation snapshots the contiguous available logical post run up to 200 rows on each side of the opening post; it does not page missing history or enumerate the entire conversation. Other post views use the opening post's attachments. Compact video attachments use the same viewer. Fullscreen from the inline player borrows that player and returns it to its original widget if still alive; gallery-created players belong to the viewer. The existing save pipeline owns authenticated original-file saving.

The toolbar retains Psi's image/media selection, previous/next, position, loading/retry, rotation, copy, save and fullscreen controls. Downloaded/remote filters currently use known saved or completed qite cache paths; other files and partial availability are not yet exposed, so their buttons are omitted. Remote attachments are included by default. Size/filter persistence hooks are not connected yet.

## Remaining
- Replace bounded resident-run snapshot with a pageable conversation-wide media source; preserve logical identity across history prepend, avoid loading all post bodies and avoid unbounded memory.
- Expose authoritative attachment availability and update filtering as transfers change; wire settings persistence.
- Verify CI and interactive Qt5/Qt6 desktop behavior, especially borrowed video return, wheel routing over video surfaces, mixed attachment order and account teardown. Existing FilePreviewTest now exercises the replacement viewer's fit, zoom, wheel, keyboard and toolbar navigation; source/paging and borrowed-player integration still require dedicated coverage.
