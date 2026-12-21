# Markdown composer

MatterLeast edits message text as raw Mattermost Markdown. The composer does not maintain a second rich-text/WYSIWYG document and does not serialize through `QTextDocument::toMarkdown()`.

The text visible in `MessageTextEditWidget` is the same text used by drafts, post editing, retries, and post creation. Formatting controls are helpers that insert or wrap Markdown syntax; they do not introduce a second representation.

## Formatting toolbar

The desktop formatting panel has independent persistent visibility (`composer/formattingToolbarVisible`) and pinning (`composer/formattingToolbarPinned`) preferences through `MLOptions`. Pinned is the default; the pin button is the rightmost control, after the preview toggle.

- `Ctrl/Cmd+Up` enables the toolbar preference and shows it.
- `Ctrl/Cmd+Down` disables the preference and hides it.
- Losing focus hides the floating toolbar without changing the preference. A pinned toolbar remains visible regardless of focus and pointer position, until explicitly hidden. Ctrl/Cmd+Up and Down never change pinning.
- The editor context menu exposes **Show formatting toolbar** / **Hide formatting toolbar**.

The toolbar inserts these Markdown primitives:

- bold: `**text**`
- italic: `_text_`
- strikethrough: `~~text~~`
- code: the `</>` action inserts inline backticks in ordinary text, but inserts a fenced code block on a blank current line or for a multiline selection
- fenced code block: the separate block-code action always inserts triple-backtick fences around the selection
- quote: `> ` at the beginning of selected/current lines
- bulleted list: `- ` at the beginning of selected/current lines
- numbered list: sequential `1. `, `2. `, ...` prefixes
- link: `[label](https://...)`
- image: starts the normal Mattermost attachment upload immediately and inserts an inline Markdown image reference tied to that attachment

The desktop editor handles `Ctrl/Cmd+B` (bold), `Ctrl/Cmd+I` (italic), `Ctrl/Cmd+K` (link), `Ctrl/Cmd+Shift+X` (strike), `Ctrl/Cmd+Alt+C` (inline code), and `Ctrl/Cmd+Shift+C` (fenced code block). The last two have distinct toolbar tooltips. The same shortcut matcher reserves these chords and toolbar visibility shortcuts at Qt's ShortcutOverride stage, then applies them once on KeyPress; it does not reserve ordinary Copy or unrelated window navigation shortcuts. Completion-popup behavior retains priority over formatting and ordinary editor navigation. Regression tests cover selected single/multiline text, undo, a competing window shortcut and ordinary Copy.

In floating mode the toolbar is an overlay attached to `ChatArea`, not a row in `composerInputLayout`.
It appears immediately above the footer only when the editor has focus AND
the mouse is over the input or the toolbar itself. Keyboard-only focus does not
open a mouse-only toolbar. The panel stays visible while the pointer travels
over its buttons; a short 75 ms leave grace period bridges the editor/panel gap.
When the cursor leaves the ChatArea window (even without a QTextEdit
`Leave` event), the overlay closes and invalidates cached hover state.
A boundary check runs only while the overlay is visible as a fallback for
window managers that do not deliver native-window leave notifications.
On focus loss it closes even if the pointer remains nearby. The existing
preference and shortcuts are unchanged. The overlay runs
edge-to-edge across the whole chat surface, not just the inset input column,
with no card frame or horizontal margins and the original chat Window-palette
background (never the contrasting text-editor Base color). Its appearance
uses a 110 ms `OutCubic` / `InCubic` slide-and-fade animation. It may
temporarily cover the last pixels of the chat log, but **never changes either
the composer height or the log viewport height**. This avoids a repeated
viewport re-layout/re-anchor when switching between reading and typing.

`FormattingToolbarOverlay` owns detachment, the animation, and positioning.
Pinning inserts the same panel into a zero-spacing outer footer layout above the entire original footer, so new attachment rows cannot appear above it. Only a visible pinned panel reserves vertical space and reduces the log viewport. It does not animate viewport height or run the hover watchdog. Unpinning restores the original floating policy. Both modes have no vertical gap to the footer.

In floating mode its position follows the top edge of the entire composer footer layout,
including the dynamically inserted **Files to attach** list. Tracking
`LayoutRequest` and performing a coalesced refresh after layout activation
prevents the first few lines from being hidden or moving irregularly as the
editor grows. Its height is measured from the toolbar's height-for-width
layout; narrow chats can therefore wrap the formatting buttons into several
rows without reserving vertical space in the footer. When staged files
separate the editor from the floating bar, the mouse can cross the attachment
list without losing the panel.

### Live Markdown preview

The eye and pin buttons remain at the right edge of the formatting bar, even when formatting actions wrap. The eye toggles a scrollable preview directly above the buttons; closing the preview leaves the editor text and cursor untouched. The preview follows the panel's placement: floating does not change the log viewport, pinned reserves the actual preview height.

The preview uses the ordinary `MessageContentWidget` renderer (including quotes and fenced code), with text changes coalesced by a short debounce. A staged image reference such as `matterleast-attachment:<id>@<index>` is temporarily mapped to the renderer's usual `/api/v4/files/<id>` image URL. Its bytes are resolved from the *local* path of that outgoing attachment: nothing is uploaded again just to display the preview. Clipboard images are already written as temporary PNG files by the composer. Since plain clipboard paste creates an attachment rather than inserting Markdown, the preview also appends a visual representation of any image attachment not explicitly referenced inline.

The preview is height-bounded and scrollable, and the floating panel tracks the whole footer's top edge as the editor or attachment list expands. Geometry is rechecked after the parent layout has completed, preventing the toolbar from covering newly entered multiline text or the files waiting to be sent.

### Toolbar sizing and narrow windows

Formatting controls use `ThemeIconButton` for both SVG-backed actions and textual glyph actions. The toolbar font is the common optical scale: SVG-backed actions derive their rendered extent from its cap height, while textual actions such as **B**, **I**, **S**, `</>`, fenced code, and quote inherit its point/pixel size while preserving local bold/italic/strike traits. Button geometry is also derived from the same font metrics. This keeps SVGs and glyphs visually aligned across application-font and DPI changes instead of mixing unrelated fixed pixel sizes.

The Designer layout is only the construction-time ordering of formatting buttons. Once the toolbar is polished, those button items move into the shared height-for-width `FlowLayout`. If the composer becomes narrower than the combined fixed button widths, complete buttons wrap onto subsequent rows. They must never be squeezed into overlapping geometries or partially clipped merely to keep the toolbar on one row. Non-widget spacer items from the original horizontal layout are intentionally discarded during that transition.

Formatting buttons use `Qt::WA_LayoutUsesWidgetRect` because their glyphs are custom-painted within the actual widget rectangle. Native macOS push-button layout margins otherwise make the reported layout item smaller than the painted widget, so the height-for-width panel clips the bottom of the controls (including textual glyphs). The eye and pin are flat buttons in a separate row layout and do not have those native margins. The fix is independent of device-pixel ratio; raster scaling remains unchanged.

`FlowLayout` is a header-only UI utility so lightweight widget tests that compile their dependencies directly can use the same production layout behavior without duplicating a source/link dependency.

### SVG raster cache

SVG-backed toolbar actions use the shared `SvgRasterCache` rather than asking `QIcon` to rescale an already-rasterized layer. The cache decodes each resource directly at the requested physical pixel size and keys entries by resource, logical size, physical size, and device-pixel ratio.

Cached rasters are deliberately untinted. `ThemeIconButton` applies the current palette/state color after lookup, so hover, checked, disabled, and theme variants share the same source raster. The cache is limited to 8 MiB with least-recently-used eviction, and a very-coarse hourly cleanup drops entries that have been idle for an hour.

When a button moves between screens with different DPR, its local tinted pixmap is invalidated and looked up again at the new device resolution. This keeps toolbar SVGs sharp without coupling the cache itself to composer or toolbar semantics.

## Links, images, and paste

The editor uses the standard Qt text-editor context menu. When the cursor or selection intersects a Markdown link, the menu additionally offers **Edit link…** and **Remove link**. The toolbar link action and `Ctrl/Cmd+K` open a resizable dialog with **Text** above **URL** (at least 560 px wide). Selected composer text prepopulates the label; editing an existing Markdown link prepopulates both fields and allows changing either one. URL is required, blank label text defaults to the URL, and cancelling never changes the draft. Escaped square brackets and backslashes in link labels round-trip when editing.

Pasting a single HTTP(S) URL while ordinary single-line text is selected turns the selection into `[label](url)` rather than replacing the label. Image paste remains owned by `OutgoingPostCreator` and continues to create an attachment.

The explicit image action also uses `OutgoingPostCreator` and the existing `AttachmentUploadService`; there is no second upload implementation. The editor inserts an internal reference of the form `matterleast-attachment:<attachment-id>@<index>` immediately, so the user can continue editing and can press Send without waiting for the upload. Removing an attachment removes its inline image reference and reindexes later references.

Internal attachment references are transport-only Markdown. `PostCreateService` is the final safety boundary: after the normal attachment upload has produced `file_id` values, it rewrites the internal URI to `/api/v4/files/<file_id>`. A missing, malformed, or unresolved internal reference fails locally and must never be included in an HTTP create/edit request.

### Delivered inline attachments

After delivery, the stored message contains ordinary Mattermost Markdown such as `![label](/api/v4/files/<file_id>)`; no MatterLeast-only marker is persisted on the server.

`MessageContentWidget` treats a Markdown image as a post attachment only when the referenced `file_id` is also one of that post's image files. This prevents an arbitrary image URL or an ordinary file link from claiming a post attachment. Recognition is performed on the parsed `QTextImageFormat`, so text that merely looks like image Markdown inside code is not treated as an inline attachment.

`MessageContentWidget` deliberately does not depend on the backend/network stack. It consumes an injected image-byte loader. `PostWidget` binds that loader to the existing `AttachmentService`, so the real application still uses authenticated requests, network-cache preference, and in-flight request coalescing while lightweight renderer tests stay backend-free. The loader requests the Mattermost preview first and falls back to the thumbnail. Image decoding runs off the GUI thread; the decoded image is fitted to the configured preview rectangle and current text viewport, then installed as a `QTextDocument::ImageResource` under the original `/api/v4/files/<file_id>` URL.

`PostWidget` owns the presentation contract between message content and the attachment list. It supplies both the set of image `file_id` candidates and the image loader to `MessageContentWidget`; IDs actually materialized as Markdown images are then considered claimed. `PostAttachmentList` omits claimed files, so an inline image is rendered at its Markdown position rather than appearing a second time below the message. The attachment-list shell stays hidden when every attached file was claimed inline.

When multiline plain text is pasted into an existing Markdown quote line, every inserted line after the first inherits that line's quote prefix. Nested quote prefixes such as `> > ` are preserved, CRLF input is normalized to LF, and a trailing pasted newline leaves the caret on a quoted blank line so the quote can continue naturally. Multiline replacements spanning multiple existing lines are left to the ordinary paste path rather than guessing a single quote depth.

## Message priority

Priority is independent of Markdown. Mattermost expects it in top-level `metadata.priority`, so it must never be encoded into message text or `props`.

The composer supports Standard, Important, and Urgent. Important/Urgent can request acknowledgement; Urgent can also enable persistent notifications. Priority is available only for new root posts.

Priority metadata is staged by `pending_post_id` in `PostCreateService`, so retries keep the same metadata and successful/terminal delivery clears it together with the pending request state.

## Rendering boundary

Raw-Markdown editing and the formatting toolbar remain independent of ordinary received-message formatting. The one post-aware bridge required by uploaded inline images is deliberately narrow: standard Mattermost `/api/v4/files/<file_id>` image nodes are resolved through the injected authenticated attachment loader and the same claimed file IDs are suppressed from the separate attachment list. No WYSIWYG/editor state is consumed by the message-log renderer.

- Bare HTTP(S) link fallback excludes a trailing sentence period from the clickable range, retaining it in the displayed text. Internal dots and explicit Markdown link targets remain unchanged (#510).
