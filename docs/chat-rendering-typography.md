# Chat rendering typography and quote behavior

The Appearance settings have separate interface and chat font sizes. The
interface font (`font.interface`, empty means application default) is applied through
QApplication before windows are created and updated live. Cancel restores the
previous setting. `FontSettingsWidget` takes `{id, label, font}` entries and emits
serialized QFont changes by ID; the settings dialog binds these to `font.<id>`.
Each grid row contains a label, family selector, size and short slider. Chat
uses `font.chat`; startup migrates legacy `chat/font` and `ui/fontPointSize`
values only when their new keys are absent. Both fonts default to 11 pt with
the platform's font family. The chat default is registered before applying
interface overrides, so a customized interface size cannot become chat's default.
Saved font choices, including migrated values, take precedence over defaults.
Sidebar categories inherit the interface font,
and conversation rows and team buttons grow to fit its metrics rather than
clipping enlarged text into fixed heights.

The timeline is the only vertical scroll owner for chat messages. Ordinary
Markdown `>` blockquotes reuse `QuotedPostPreview`'s measured excerpt
and Show more/less implementation with no author header or click-to-navigate
callback. They start at four visual lines; Show more appears only when the
rendered document exceeds that height, and Show less restores the compact
view without losing any trailing words. Referenced-post previews share the
same measurement and controls but default to two lines (four for embedded
permalinks), as described in `quoted-replies.md`.

In shared Markdown rendering, one newline in prose remains a line break.
One or more blank lines between prose paragraphs produce one visible empty
line, even with paragraph margins cleared. Preserve the Markdown paragraph
boundary and skip fenced code verbatim so copied snippets retain blank lines.
A synthetic line break must preserve closing emphasis after punctuation
(e.g. `**Example!**`) without adding spaces to copied text.

Blank source lines separating successive quoted paragraphs remain inside
one quote widget so the left border is continuous, including when expanded.
Non-quoted prose still separates independent quote blocks. The inner text
browser stays scrolled to position zero and ignores wheel events so the
containing chat log remains the only vertical scroll owner. Do not switch
the nested quote to a scrollable text area; it would trap wheel events and
interrupt timeline navigation. Ordinary Markdown quote text remains
selectable, and hyperlinks continue to work independently of expansion.

The author label in `PostWidget` uses `CHAT_FONT` at the same point size as
the message body with bold weight. Do not reintroduce Designer's old 8 pt /
16 px maximum-height constraints, which clip larger configured chat fonts.
Timestamps intentionally use a smaller font derived from the author label.
Full desktop post headers have a small bottom margin of one quarter of the
chat font's height (at least 2 logical pixels) in Modern and Bubble.
Modern author-run continuations have no header margin.

Timestamp presentation follows the surface: channel/DM/GM posts show a
locale-formatted clock, while thread posts retain relative timestamps.
All conversation timelines, including threads, show a visually distinct
local-calendar date divider at the beginning of each day.
The avatar/text gap matches the row's left avatar inset rather than inheriting
the zero spacing of the outer post/day-separator layout.
The engagement row immediately beneath message content has a 6px top inset
whenever it displays a thread summary or emoji reactions (or both), and no
extra inset when it has neither. Thread-only posts must retain the same visual
separation as posts with emoji reactions.
Search, Saved, Drafts, Recent Mentions and Pinned collections display a
full system-locale date *and* time for every post, without requiring hover.
A date divider belongs to the presentation of the first post in a day,
not to the source model: it must not introduce an extra row index, phantom
post ID, unread cursor or navigation anchor. On sparse source paging, only
show a boundary when its preceding post is known (or the row is index zero).
Recalculate dividers whenever author grouping is recalculated.

Fenced code is rendered in `CodeBlockEdit`, a non-wrapping plain-text editor.
It uses the system fixed font with a typewriter/fixed-pitch hint while matching
the chat point size. Inline Markdown code spans remain in QTextDocument; after
Markdown parsing they must resolve the generic fixed-pitch/monospace family to
the platform's installed system fixed font without stripping other text
formatting, including background and links.

The tests `MessageContentWidgetTest` and `PostAuthorGroupingTest` cover
quote clipping, non-scrolling text, code font and nickname sizing on Qt 5/6.

Markdown hyperlinks have a hover tooltip containing their actual target,
including links whose visible labels differ from their URLs. The shared
MessageFormatter attaches character-format tooltips for QTextDocument
consumers; its HTML export additionally injects anchor title attributes
because Qt's exporter drops QTextFormat::TextToolTip. This covers posts,
blockquotes, quote previews, and collapsed/expanded channel topics.
Non-link text has no link tooltip. Quote preview full-text fallback tooltips
belong to the surrounding frame, not the inner text browser.

Message emoji carry character-format tooltips: preserve the original shortcode
for replacements (including custom images and aliases), and use the canonical
built-in name for literal Unicode graphemes. The generated reverse lookup is
shared with jumbo-emoji detection and sizing. Link tooltips take precedence.
No runtime custom emoji are entered into the shared reverse lookup.

Channel-header link hover tests deliver local `QMouseEvent` and `QHelpEvent` directly to the real QLabel instead of moving the system cursor with `QTest::mouseMove()`. This keeps anchor hit testing, `linkHovered` and tooltip behavior under test without relying on native-window activation or pointer delivery on the Windows/offscreen CI platforms.

On desktop, the interface font also drives navigation tabs, header actions,
sidebar decorations and composer controls. Menu icons grow with the menu
font while retaining the platform's minimum icon size. The same style metric
sizes the icon column and the glyph. Formatting buttons retain their
individual emphasis and wrap as the toolbar grows. Recompute sizes from the
original dimensions on every preview, including rollback. The composer
placeholder and typed text both use the chat font. Message avatars keep
their own size setting.

## Desktop image attachments

The desktop composer opens a crop and quarter-turn editor for a single image
from the file picker, inline Markdown action, local drop or clipboard. The
selection uses full-resolution pixel boundaries after orientation correction.
Confirm before staging any upload or inserting Markdown. Cancel leaves the
draft untouched. An unchanged file keeps its original bytes. Clipboard pixels
and edited images use the durable managed PNG path shared with draft recovery
and the outbox. Editing an animation exports its first frame with a warning.
Unsupported files and batches keep their existing attachment path. A file
without a usable preview (including images above 50 megapixels) can still
be attached unchanged. Restoring a draft never reopens the editor.

## Desktop chat themes (#514)

Appearance → Chat theme is a Widgets-only, live-preview option independent of
Color scheme. Modern is the existing default. Bubble uses the same materialized
PostWidget body, selection and avatar, with a compact bounded body, own posts
on the right, palette-derived rounded background and centered date chips. No
new post source, model, fetch or renderer/plugin ABI is introduced. Each Bubble
post has its own header; the source's author-run decision is retained and
restored on return to Modern. The existing dimensionsChanged/LongList geometry
path is used. Inline text width is measured lazily on an isolated document clone,
with a bounded width and cached result; rich cards use a conservative width.
The existing MIT chat wallpaper is tiled behind the list in Bubble, with a
palette-tinted cached pixmap shared by lists. The Android QML layout is
unchanged. Desktop visual and CI acceptance pending; precise rich-card sizing
remains follow-up polish.

- Bubble follow-up: the width policy also measures bot/webhook structured cards
  and gives rich content the full reading width: the configured number of representative characters of the
  current chat font plus horizontal padding, capped by the viewport. Short
  prose keeps its measured natural width. Font changes recalculate the cap. When
  the row is wider than twice the font-relative maximum bubble width (including
  padding), both own and remote posts align at the logical leading edge; narrower
  rows keep own posts at the trailing edge when Appearance → Allow own messages
  on the opposite side is enabled (default). Disabling this shared Bubble
  live-preview option always uses the logical leading edge, irrespective of
  viewport width. Colors retain author identity while the avatar and square
  corner follow the actual alignment, mirrored for RTL (leading is right).
  Android uses the same setting without the desktop wide-row threshold; see
  [B6](android/b6-feature-parity.md). Modern does not expose the option.
  Only reorder the existing row layout when the alignment changes, without
  replacing the message widget or resetting the post source. Discover
  structured children by their actual layout membership, not QObject parentage;
  resolve attachment owner through the widget hierarchy so inline images do not
  duplicate cards. Suppress only the hover background in Bubble (keep hover
  tracking and actions). Existing grouping and image context-menu tests cover
  the regressions; CI/device verification pending.

### Bubble sizing and inline scroll

The desktop Bubble width setting is a reading-width estimate in characters
(20–160, default 60), visible only for Bubble in Appearance. It uses
horizontalAdvance of mixed Latin/Cyrillic prose with the configured chat font
and the row's paint device, not averageCharWidth. The viewport/available width
and author header still constrain individual bubbles. Short prose retains its
natural width; rich content uses the reading cap. Measuring natural width
must never resize the live QTextDocument: use a temporary document clone,
bind its layout to the actual viewport, fully lay it out and cache the result
by cap/DPI until content or image resources change. Width changes go through
the existing post geometry path, without replacing the post or resetting its
source. Wrapped prose ignores wheel events and pins its hidden vertical scroll
position to zero, including during Qt cursor and document layout updates.

Fenced code editors take the chat font size explicitly (preserving point or
pixel units), independently of QPlainTextEdit class/style font inheritance.
The code font setting overrides the monospaced family, not the size.
Fenced code previews show at most 12 visual lines initially, expand/collapse
in place, and retain horizontal scrolling for long code lines by default.
Vertical wheel events belong to the timeline; the independent read-only code
viewer has both axes, the same font and local presentation options, and is
owned by the top-level conversation window rather than a virtualized post.
The editor owns an overlay in its top-right corner: idle shows only a dim
copy icon, hovering exposes the remaining tools without adding a layout item,
header, footer or viewport inset. Narrow code blocks retain actions in the
options menu instead of forcing a minimum width. Copy uses the complete
displayed text, not just its visible excerpt. The options menu supports word
wrap, local syntax selection and reversible JSON/XML pretty printing (bounded
input, XML DTD rejected). The original source remains unchanged; no execution
action or plugin authority is introduced. A collapsed block with hidden text
also overlays its last two visual lines with a palette-colored fade and a
clickable down chevron. Hover reveals the remaining line count; with word wrap
enabled this counts source lines that are wholly or partly hidden, avoiding
layout of the full collapsed document. The overlay excludes the horizontal
scrollbar and reserves no layout space; expanding hides it entirely.
Expanded height sums the editor's actual block rectangles before rounding,
including wrapped lines and the final margin. Collapsed previews still avoid
measuring the hidden tail. These controls apply to both desktop
chat themes and the detached viewer. Android QML is unchanged.
Tests cover unchanged editor/post size on overlay hover, complete copy,
format/restore and the existing expand/collapse and scroll invariants.
Regression coverage checks that measurement emits no live document size change,
the scroll position remains zero, changing the setting updates an existing
post and code preview expansion is reversible. SUSE/Qt 6.12.1 manual validation
remains pending.

Named color schemes (Nordic, Forest, Twilight, Amber Dusk, Lagoon, Sandstone, Lavender)
share sidebar/composer chrome, distinct chat backgrounds, and coordinated
incoming/outgoing fills. Palette and chat layout remain independent. Both
frontends consume the same palette definitions; no QML layout changes.
Amber Dusk uses an unpatterned chat background, amber highlights, green
unread labels and ten fixed thread accents.
Twilight uses a cool dark-blue, non-black conversation background with the
existing wallpaper at its original opacity (0.16), matching blue-gray chrome
and distinct blue incoming/outgoing fills. The existing scheme identifier is
retained. The shared palette tests guard relative surface brightness, blue tint,
nonzero wallpaper opacity and readable text/link/muted colors; other schemes
and the system mapping remain unchanged.
Markdown lists retain native hanging indents and vertical spacing. Sequential
pasted inline-code number markers beginning at 1 are interpreted as a list;
isolated inline code and fenced code are unchanged. HTTP(S) anchors receive
the palette Link foreground and underlining consistently.

## Global media preview policy

The existing config/imagePreviews option is now labeled Show media previews
and applies to image, audio and video attachments. Per-post overrides and their
UI controls are removed. Disabled previews use file metadata rows and explicit
open/save actions, without creating preview decoders. Image open shares the
existing FilePreview path (saved original first; server rasterization for SVG).
Audio/video open uses Qite with the existing account-scoped source provider;
Android uses its existing media gallery. Single inline images are scaled with
KeepAspectRatio to the actual attachment viewport, also bounded by configured
maximum dimensions. Multiple-image justified grids are unchanged. No migration
of the stored setting is required. Regression checks cover saved-image opening
and global preview state; CI and visual validation pending.

### System appearance mapping (Widgets)

System follows the OS color scheme but can independently map light and dark
states to a named palette of the corresponding brightness. Native is the
initial value for both mappings, preserving existing behavior. Manual mode
ignores mappings, and the settings session previews/restores all three keys.
The effective palette is transient; the saved System mode is never replaced
by a resolved scheme. Wallpaper and bubble colors consume the same effective
scheme. Qt 6.5+ listens to QStyleHints::colorSchemeChanged and defers applying
until native palette propagation is complete. Qt 6.8+ clears the style hint
override in System mode. Legacy Qt uses initial native palette and available
theme/palette notifications as a best-effort fallback, not a guaranteed OS
appearance signal. Android's existing independent default remains unchanged.

Default message activation in the channel timeline uses the existing thread-toggle
signal, shared with the thread action. Bubble theme admits clicks only inside the
body geometry, excluding the surrounding row, avatar and date chip. Text selection,
double-click, links and interactive controls retain their own event handling;
collection activation and clicks inside a thread keep their previous semantics.

PostAuthorGroupingTest keeps author-run boundaries, theme switching and widget identity, complete poll option labels, declared layout spacing, reaction click delivery and snapshot lifetime. Remove fragile rendered geometry assertions (single-pixel bubble alignment thresholds, font-derived exact widths, absolute poll dimensions and mapped avatar gaps); native font metrics, DPI and style geometry are not a cross-platform regression contract. Actual visual layout remains a device/manual acceptance item. No production layout change.

Bubble pending delivery uses the same font-relative double-check slot as the
confirmed receipt. Both are overlays at the bottom right of the post body.
The natural bubble width is independent of these delivery marks. Check the
actual bottom content after layout, including wrapped prose's natural line
rectangles, and reserve a short footer only when the corner is occupied.
Structured content conservatively occupies its layout rectangle. The follow
bell reserves space in the header alone; neither indicator changes the
available width of unrelated content. Modern has no accepted
receipt or spinner: only pending body content (including attachments) is
rendered at 50% opacity, with no layout change or effect on confirmed posts.
Failure restores full opacity, adds a red status marker and keeps the existing
Retry/Cancel controls. A Modern confirmed read uses a compact palette-aware
double check; absence of read evidence, including an unsupported plugin, is
normal text. In a continuation the check and hover clock are mutually
exclusive in the existing avatar gutter, aligned to the first text line.
A full header retains the read check beside its time. The clock's tooltip
preserves read information when it replaces the check. The source and
receipt protocol are unchanged; Bubble retains its existing rendering.
The existing grouping test exercises the read transition with the synthetic
Mattermost receipt event, the same gutter's hover clock, reconnect invalidation,
and pending/failed/theme transitions without changing row height.

### Encoded bare URL compatibility (Qt 6.11 / Fedora 44)

The GFM autolink parser may leave a long percent-encoded URL unlinked or partially anchor it. Keep the existing post-parse bare HTTP(S) fallback. For a valid encoded URL with conflicting native anchor coverage/target, make one lazy diagnostic parse of the same Markdown with the MD4C permissive-autolink flags disabled (explicit CommonMark links remain enabled). Repair only when raw rendered text is identical and the entire candidate is not an explicit link/code span. Preserve displayed text, explicit destinations, balanced parentheses, and unlinked sentence punctuation. Do not normalize encoded URL bytes or disable native autolinks globally. Test the full address and print the untruncated synthetic mismatch on failure. A focused Fedora PR workflow builds the existing message-formatter-test, avoiding an additional full package matrix; full release packaging remains required. Fedora retest pending.

Attachment list rows are transparent geometry slots: the child preview/card owns rendering and input, while the enclosing post owns hover presentation. Bubble measures single-image previews and justified grids against the independent reading-width limit instead of forcing all attachments to full width or reusing stale viewport hints. Non-image cards and players retain full reading width. The header and prose still establish their own natural width. Tests cover portrait decoding, shrinking/regrowing and transparent row painting.

### Desktop inline image layout

A completed preview updates every paragraph referencing its URL in the live
message or quote. Resolve positions at delivery because an earlier image may
have been replaced by link text. Keep the reading-width and quote measurement
invalidation even if the current viewport height stays unchanged.

### External Markdown images

HTTP(S) Markdown images in live posts are separate from authorized file IDs and
registry-generated emoji. The shared account AttachmentService obtains the server's
advertised HasImageProxy configuration from the existing client-config response.
If enabled (or unknown), only the server's image proxy is tried; redirected or rejected
proxy requests never fall back to a third-party origin. If explicitly disabled,
HTTPS direct previews are enabled by default, matching Mattermost, and can be
turned off using the separate Attachments setting. The existing Show media
previews option suppresses both modes. Direct loading uses a separate
cookie-less manager, with no account credentials, no cross-origin redirects and no TLS
exceptions. Remote sites can observe direct requests. Other schemes and disallowed
file references are not treated as external images. Requests are coalesced per account,
limited to 12 pending downloads, 10 MiB per response and 20 seconds, with a 16 MiB
session-local memory cache. Both frontends decode bounded raster images off the GUI
thread, independently of attachment ID metadata. Failed or disabled previews remain
explicit links; no model reset or persistent external-image cache is introduced.
Android uses a typed delegate instead of placing untrusted sources in rich-text HTML.
Desktop direct previews verified with the setting enabled; proxy mode and Android
physical-device acceptance pending.

### Desktop attachment cards and thread starters

Text attachment cards use the live divider role (`QPalette::Mid`) on three
sides. The full-height 3 px accent is the left border. The card reads its palette
at paint time and survives theme changes. PostWidget binds both structured
content and ordinary bodies to the account emoji registry before formatting,
then reconnects browser actions on each content rebuild.

Named emoji in Markdown labels retain the anchor on both Unicode and custom
image replacements. Literal URLs and code stay intact. Compact thread
starters reuse the formatted inline text and trusted emoji objects without
loading Markdown media. Paint and hit testing share the same single-line
clip. Only visible anchors handle clicks, leaving other clicks to the row.
When a URL includes the source truncation ellipsis, disable its entire
contiguous occurrence across formatting boundaries. Shortcodes cannot span
different destinations. Size each emoji from its own original character
format so adjacent emoji never compound the scale.

Desktop chat links use color at rest and an underline on hover. This applies
to generated mention, channel and hashtag anchors as well as ordinary URLs.
Message browsers use a temporary selection over the contiguous anchor so
hover does not alter the message document, user selection or drag behavior.
Compact starters use the equivalent paint selection. Header labels override
Qt's default HTML anchor underline when displaying the exported text.

## Desktop reaction rows

Measure the full thread summary, font-relative gap and unwrapped reactions
against the post content width. On overflow use the same order as the explicit
stacked setting, with wrapping reactions above the thread. Preserve the inline
width hint so a short bubble can return to one row when space becomes available.
The reaction list publishes its minimum height at the actual allocated width.
Keep its flow layout's height-for-width probe local. Propagating it through
an ignored-width bubble can reserve a line per chip in the timeline and
stretch unrelated attachment rows.
