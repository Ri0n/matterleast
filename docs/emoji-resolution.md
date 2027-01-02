# Emoji resolution and picker search

MatterLeast deliberately separates semantic emoji identity from presentation
storage.

Mattermost `emoji_name` is the application/wire identity. Generated built-ins
are immutable process-wide data in `EmojiInfo`; runtime custom emoji are
account-scoped cache entries in `EmojiRegistry`. There is no numeric runtime
emoji identity.

## Composer completion
The existing shared composer autocomplete accepts colon-prefixed emoji names. A bounded immutable sorted built-in name index and account-local custom registry supply prefix matches; remote custom search is deferred and fenced by the active query. Tab completes locally even before popup debounce, and the completion range retains adjacent punctuation. Markdown code spans and fenced blocks preserve literal shortcodes instead of resolving or downloading emoji.

## Lazy custom emoji sources

MatterLeast does not enumerate or eagerly download the server custom-emoji
catalog at startup. A custom emoji is resolved only when there is a concrete
reason to need it:

1. **Reaction ranking prewarm.** After authenticated login, the small persisted
   reaction ranking is resolved by name. Built-ins stay local; unknown custom
   names use the lazy resolver.
2. **Message/reaction rendering.** An unknown valid `:name:` resolved through
   the account's `EmojiRegistry` emits `customEmojiRequested`.
   `CustomEmojiService` resolves it through the batch/per-name Mattermost API
   and caches its image.
3. **Picker search.** The picker filters already-known emoji immediately and
   also calls `POST /emoji/search` after its debounce. Matching custom emoji
   use the same account-scoped registry and disk cache.
4. **Explicit Custom-tab browsing.** Opening Custom requests the first
   page on demand. Desktop requests another 60 entries as the viewport
   approaches the end, including when a page does not fill the viewport.
   A short server page ends browsing. Reopening the category retries a
   failed page. Concurrent requests for the same page share one transfer.

The picker cache is a working set, not an exhaustive copy of the server's custom
emoji catalog.

## Ownership and synchronization

Each `Account` directly owns one `EmojiRegistry`. Backend neither owns nor
exposes a registry. `CustomEmojiService` remains a direct child of Backend,
but binds a guarded explicit registry only after the Account accepts the
authenticated identity. Retirement disconnects that resolver and cancels its
requests before a replacement can subscribe. Completion emits
`customEmojiAdded` only to UI bound to the same registry. Picker, status
editor, profile and reaction presentation consume the account catalog.

Desktop expanded sidebar conversation previews resolve named emoji during
visible-row painting against the row's account registry, using the common
message shortcode pattern. Unknown names remain literal until resolved;
registry completion repaints the viewport without altering the semantic
model or row geometry. Only registry-owned local emoji images are rendered
in these single-line previews (no message history or Markdown image fetch).
The compact Channels/Activity mode does not fetch preview emoji.

Consumers that retain presentation/search state refresh on
`EmojiRegistry::customEmojiAdded`. The picker updates its searchable/custom
views and post widgets re-render matching unresolved reaction names. The
embedded picker binds the catalog and the optional network session separately.
Replacing the session with the same catalog does not rebuild category pages or
discard local search results; switching accounts does refresh the custom catalog.
Server search and browsing require a live session. Chooser requests use the explicit registry and optional current session;
requests associated with a network session close on its retirement.

Suspension preserves the bounded registry and its cache-directory classification,
so existing rendered documents keep their registry identity. Resolver transient
and negative-cache state is discarded, and missing disk files are dropped on
activation. Like ordinary WebSocket reconnect, this does not eagerly enumerate
or refresh every known custom name; browse/search can discover changed images.
Identity removal/full reset clears the registry. Generated built-ins remain
immutable and shared.

Reaction identity is never owned by presentation storage. `BackendPost` keeps
the exact Mattermost `emoji_name` received from REST/WebSocket state, including
aliases and unresolved custom names. Presentation lookup cannot rewrite the
name later used by tooltips, add/remove actions, or reaction events.

## Registry storage and resource bounds

Generated built-ins use an immutable hash lookup from name/alias to compact
presentation coordinates (`kind + category + index`) in generated category
vectors. Categories own their emoji; no category is reconstructed from a global
sequence number.

Runtime custom emoji never enter generated maps or vectors. `EmojiRegistry`
stores only a bounded LRU working set of up to 1024 `name -> cached image path`
entries per account. Presentation HTML is constructed on demand, so the registry
does not retain one HTML string or decoded image per custom emoji.

Eviction is safe because the Mattermost name remains the identity. A later
lookup of an evicted name simply becomes a lazy resolver miss and can be
restored from the server metadata/local disk cache. No stale numeric handle can
point at a different emoji.

Custom-image classification is intentionally independent of the LRU entry
itself. The registry records the dedicated custom-emoji cache directories, so a
QTextDocument that already contains a custom `<img>` remains recognizable even
if that name's metadata entry has since been evicted.

The persistent image cache is server-scoped. Cached files live below a hash of
the normalized server identity under the application `custom-emoji/` cache, so
identical Mattermost emoji IDs from different servers cannot alias the same
file. The disk cache targets 128 MiB. Pruning is batched after 4 MiB of newly
downloaded data instead of rescanning the whole cache after every image; older
files are removed by last-use/download timestamp. If pruning removes a file
still named in the runtime metadata LRU, that stale metadata is dropped so the
next lookup can resolve it again.

Negative custom-name lookups are also bounded: the resolver remembers at most
2048 recent missing names, preventing arbitrary valid `:name:` literals from
growing a session-long negative cache without limit.

A `QPixmap` or icon may exist while a concrete reaction chip, quick-bar button
or picker button is on screen, but neither startup nor the registry decodes the
whole custom catalog into RAM.

## Original failure and invariants

The old design gave generated built-ins and runtime custom emoji one numeric
`EmojiSeq` namespace. Runtime registration extended the generated custom range
until it overlapped the skin-variadic range. A correct name such as `+1` /
`thumbsup` could therefore keep the correct tooltip/action identity while
rendering an unrelated custom image; restart temporarily hid the problem by
rebuilding a smaller registry.

The current design makes that class of corruption structurally impossible.
Future changes must preserve these invariants:

- wire-level/application identity is always the Mattermost emoji name;
- generated lookup coordinates describe immutable built-in storage only;
- runtime custom emoji are account-scoped, bounded, and resolved by name;
- loading runtime custom emoji never mutates generated maps or vectors;
- aliases may share generated storage coordinates but are not persistent
  application identity;
- no process-global runtime custom registry or notification bus is introduced.

## Picker theme propagation

The emoji picker must follow live application palette changes without rebuilding
all category pages.

Do not use a stylesheet on the picker navigation just to control geometry.
A stylesheet can materialize palette state for already-created picker children,
leaving them in the old light/dark colors after `QApplication` changes
palette. The custom category buttons read their current palette while painting.

In Advanced mode the ranked composer strip, expanded picker, chooser
window, skin-tone popup and composer completion list follow Context menus.
Apply the menu palette at each popup root, including when only menu colors
change. Category and emoji buttons reuse menu hover and selected feedback.
Preserve full-color emoji artwork. The completion list keeps its keyboard
selection independent of pointer hover.

The picker root uses `QPalette::Base` as its background role rather than
`QPalette::Window`. This intentionally tracks the theme's content surface
(typically white in light themes and black/dark in dark themes) while still
following live palette changes.

The picker no longer uses native `QTabBar` chrome for category navigation.
Native tab styles vary too much across platforms (selected-tab shifts, base
lines, large implicit padding and icon/text alignment). Instead it uses a small
row of fixed-size, palette-aware category buttons above a `QStackedWidget`.
The buttons paint only a subtle selected/hover background and the centered emoji
or custom-category icon, so active and inactive tabs have identical geometry and
there is no separate tab-bar base line.

Desktop creates built-in category buttons on first selection. Search reads
the catalog independently of initialized widgets. The Custom page stays in
the stack while images arrive. It retains an append-only list of unique names
for this picker and account, separate from the bounded registry, and resolves
visible rows plus a small margin by name. Scrolling back can therefore restore
evicted images without moving other entries. Changing accounts clears this
list and disconnects pending page completions.

Built-in categories and search use a flow layout. Emoji buttons keep their fixed
interaction size while the layout wraps according to the current page width.
This gives the page a small minimum width and makes resizing naturally reflow
the contents instead of keeping a hidden fixed-width grid or manually moving
widgets from a resize handler.

Each category page lives inside a `QScrollArea`, so reducing the dialog height
keeps the category usable with the mouse wheel and thumb. The application-wide
`OverlayScrollBarManager` supplies the thin overlay scrollbar, but the picker
opts out of the top/bottom edge-jump buttons because those affordances are chat
navigation rather than picker navigation. The flow host updates its minimum
height from `heightForWidth()` so the scroll range follows wrapping as the
dialog width changes.

This is the same general rule used elsewhere in MatterLeast for live theme
propagation: avoid per-widget stylesheets when a palette/geometry API can express
the same behavior.

## Server search semantics

The picker mirrors the official Mattermost behavior by querying:

```text
POST /api/v4/emoji/search
{"term":"..."}
```

The server term removes surrounding shortcode colons but otherwise preserves custom-name punctuation. In particular, `foo-bar` and `foo_bar` are not collapsed into the same server query.

Built-in/local matching can still normalize spaces and hyphens for convenient client-side search; that normalization must not leak into the server custom-emoji term.

## Memory/network policy

Startup work should scale with the user's small working set, not with the number of custom emoji installed on the server.

Therefore:

- reaction-ranking names may be prewarmed;
- referenced/searched custom emoji may be downloaded;
- opening the Custom picker category may load its bounded first browse page;
- the catalog is not downloaded just because the user logged in;
- adding more custom emoji on the server must not linearly increase MatterLeast startup memory or network traffic.
## Skin-tone selection

Skin tone is a presentation preference, not a separate registry identity.

- `emoji/defaultSkinTone` stores the default tone used by the picker.
- Only generated entries marked `skinVariadic` expose tone variants; belonging
  to the People category alone is not sufficient.
- A normal picker click emits the Mattermost name with the configured tone
  suffix when the emoji supports tones.
- Holding the left mouse button on a skin-variadic emoji opens a small popup
  above the button with all six variants. Choosing one is a one-shot override
  and does not change the stored default.
- The picker caches the current preference and listens for option changes rather
  than reading persistent settings for every emoji button.



## Smooth custom-emoji downscaling

Runtime custom emoji often arrive as large PNG, JPEG or GIF files (and the
disk cache may assign a `.gif` suffix regardless of actual encoding).
Rendering those source images directly in a 16–24px reaction box lets Qt's
rich-text and icon paths choose fast/nearest-neighbor reduction, making some
diagonal artwork noticeably jagged.

`ui/EmojiRaster.h` creates a **process-local**, smoothly downsampled PNG
thumbnail only when the source exceeds its requested presentation size.
It preserves aspect ratio and transparency and leaves original assets
untouched. The key includes the source path, size, file length and
modification time. It uses `QImageReader::setDecideFormatFromContent`
so incorrect filename extensions do not corrupt the decode. Sources are
restricted to local files and Qt resources; remote URLs are not loaded.

Consumers are reaction chips (`EmojiPresentation::normalizeHtml`), other
rich-text image fragments (`EmojiPresentation::apply`), quick-reaction and
composer popup buttons (`RankedEmojiPresentation`), and the emoji chooser.
Unicode emoji are unchanged. These thumbnails are intentionally static
representations of the first image frame, matching the current static
reaction/icon widgets; animation support must remain a separate feature,
not be conflated with resampling. Temporary thumbnails are removed when
the application exits.

`EmojiSmoothScalingTest` checks that real downscaling blends alternating
columns, preserves non-square aspect ratio and rejects remote image URLs.

## Shared chooser

The standalone `ChooseEmojiDialog` is created lazily once for the application.
Each request binds its `EmojiPickerWidget` to the originating Backend and uses
its requester's native window as transient parent. Switching sessions keeps the
built-in category widgets and replaces only the custom category and search
index. A matching custom catalog size alone is not a cache identity. Backend
or requester destruction invalidates the pending selection; no custom emoji
from the previous session may remain selectable. Embedded composer pickers
continue to use their own chat's Backend.

The image-backed built-in path classification is a single lazy immutable set shared by all EmojiRegistry instances. Only runtime name/path cache entries and their directories belong to an account.

## Classic text smileys (work in progress)

The common `ClassicSmiley` matcher maps aliases to Mattermost built-in names. The independent `emoji/renderClassicSmileys` option (default true) applies only to Markdown presentation after parsing, never to wire text, stored posts or drafts. Links, inline code and fenced blocks retain literal text. The first implementation conservatively skips classic conversion in messages containing backslashes because the Markdown parser consumes escapes; named shortcode handling is unchanged.

- [x] Shared alias-to-name mapping and received-message rendering option with regression tests (CI pending).
- [ ] Precise source escape handling and live refresh of already-materialized messages.
- [x] Desktop keyboard conversion, immediate Backspace restoration, canonical shortcode serialization for send/draft and selection copy; editor tests added (CI pending).
- [ ] Android graphical composer substitution and IME; desktop IME, draft reload presentation and rich formatting edge cases still need verification.

Desktop uses an explicit QTextCharFormat property for auto-converted glyphs. Only marked glyphs serialize to `:name:`; native Unicode is unchanged. Punctuation aliases such as ` :)` convert immediately, ambiguous alphabetic/URL-like aliases wait for a typed space to avoid hijacking shortcode completion. A raw Markdown context check protects unfinished code spans and fences; automatic conversion is independent of received rendering. The persisted draft holds ordinary Markdown, not editor-only metadata.

## Emoji-only post presentation

The QtCore `EmojiMessagePolicy` classifier is shared by Widgets and Quick: a nonempty sequence of recognized emoji graphemes or shortcodes separated by whitespace selects Jumbo. Graphical Unicode formatting uses the same 4x font scale in both frontends, with explicit point/pixel font support. Quick applies it to actual post projections, not draft previews or secondary rich text. Quick's account-scoped custom/image-backed emoji resolution and trusted image projection remain part of #579; this slice does not loosen the arbitrary Markdown image-source restrictions or introduce another resolver.

The shared settings keep classic-smiley rendering under Appearance → Emoji; typing conversion and emoji insertion defaults (skin tone and gender) are in Composer → Emoji. Persisted keys are unchanged.

Quick message Markdown uses the selected account's retained registry and explicitly depends on its emoji revision as well as its identity: late resolution must reproject existing delegates even when the registry object has not changed. A formatter-only image property distinguishes registry-generated emoji from arbitrary Markdown image URLs (including a URL that points to the same cache file). Inline images use the shared font-relative dimensions and local raster helper. Quick always supplies a verified PNG thumbnail, even for a native-size image with a misleading cache suffix; an unavailable or undecodable image preserves its shortcode. The packaged image-backed emoji has the same resource path as on desktop. Authorized post attachments remain separate gallery delegates. Composer preview uses the same registry, without Jumbo sizing. The raw message and headless/console model remain unchanged. The Quick smoke test checks late resolution in the actual QML delegate and rendered pixels, not just serialized HTML.

## Animated custom emoji (development)

Animation is classified by the decoded file format and frame count, never by
its historical cache extension. Static images continue through the existing
PNG/raster presentation path. Widgets use the existing pinned QITE core even
when optional Multimedia is disabled. The inline object owns a constant
intrinsic size, and frame changes leave document contents and height alone.
The QITE handler is also registered on the temporary reading-width measurement
document.

Desktop message documents share a GUI-thread cache of scaled first frames
with a 1 MiB budget. Only registry-approved local images qualify. Keys use
the source path, file size, modification time and display dimensions.
Eviction drops the cache reference only. Existing documents keep their
fallback pixels, and the playback scheduler retains no extra subscriptions.

An opaque frame uses the same rendering approach as inline video. An
input-transparent QWidget inside the text viewport paints the frame in the
shared backing store. Frame updates dirty the child directly, skipping the
text and message background paints. Reflow clears the child so the next
viewport paint supplies the new inline rectangle. Selection uses the
document painter for the glyph, and a source that shows an alpha frame keeps
using the document painter for the life of that inline object so the frame
blends with the message background. These document paints are clipped to the
dirty frame rectangles during playback.

A single QITE GUI-thread scheduler owns the decoders and frame deadlines.
One source identity shares its decoder, and one current QPixmap is cached
per actively requested output size. A single-shot timer is armed for the
earliest due frame using monotonic time and the per-frame GIF delay.
Only due animations decode; each subscriber updates its own frame rect.
No history of decoded frames is kept. Visibility is checked before decoding,
and hide/destruction explicitly remove subscriptions. An unused output size
or a source with no remaining subscribers releases its cache immediately. Quick emoji glyphs use the same QtGui-only QITE scheduler, with no
Widgets or Multimedia dependency in the mobile frontend. They subscribe only
while the item is visible within clipping ancestors and the application is
not hidden or suspended. The static image remains a fallback. A frame update
updates only the small Quick image item, not the rich text.

Quick inline message projections reserve fixed-size transparent images for
trusted animated registry entries and pass the matching local source and
verified static fallback separately. Ordinary Markdown images cannot request
animation. Animated rich parts use a read-only TextEdit; positions come from
its actual QTextDocument line layout, including line wrapping and vertical
image alignment. The TextEdit is input-disabled: the enclosing bubble owns
long press and drag gestures. A passive TapHandler resolves links through
linkAt on short taps only, never on long press. The independent GIF nodes overlay the transparent slots.
Frame changes neither modify HTML nor trigger a height recalculation.
Ordinary and static-emoji rich parts remain Text.RichText. Quick smoke
coverage checks distinct rendered frame colors, stable message height/text
and release of scheduler subscriptions on hide. The actual Android device
still needs visual verification.

Desktop regression coverage includes simultaneous opaque frames,
transparent frame compositing, selection, wrapping and clipping. Playback
keeps the document's size and content stable across successive frames.

## Animation preference and desktop hover playback

The shared appearance setting selects no autoplay, autoplay except custom
status (default), or autoplay including custom status. Quick uses the same
preference with visibility/clipping checks. Desktop pointer hover can still
animate in every mode. A hover subscription follows delivered pointer events,
not global cursor polling, and is released on leave unless autoplay is enabled.
Hiding or clipping a presentation releases its subscription. Moving an
ancestor row can expose a clipped label without a show or move event on the
label itself; the next exposed paint rechecks eligibility and restarts
autoplay without an offscreen subscription or polling timer. Status rasters
retain their registry-resolved local source separately from their first-frame
pixmap. Static images never subscribe; the sidebar delegate uses the common
scheduler for visible eligible status rows. The model never stores frames.

## Quick Unicode layout isolation

Quick projects recognized Unicode graphemes into explicitly sized local image objects in read-only Markdown and sidebar names, rather than admitting color-glyph fallback metrics to the text layout. The shared emoji presentation scales define the nominal sizes; the reaction painter supplies a transparent raster. An immutable process-local temporary cache stores one PNG per known catalog grapheme, independent of account or message. Only parsed Unicode admits entries; arbitrary Markdown image sources remain subject to the existing image policy. Unknown graphemes retain normal font rendering. Message and channel identity, copy/send and search data stay unchanged; this is a presentation workaround, not a change to the portable formatter or Widgets.

## Desktop sidebar previews

Each delegate limits complex preview rasters to a 2 MiB budget separate
from Qt's shared avatar cache. Resolve named tokens once using the existing
local-only or normal lookup policy before checking pixels. Their positions
and image cache keys distinguish custom replacements and different accounts.
Apply opacity at composition time. Ordinary text still uses direct painting.
For 32-bit ARGB rasters the delegate drops transparent right padding when
at least a quarter of the width is empty. It preserves the origin and
charges at least the full logical area at 1x, even for short snippets. Larger
HiDPI rasters count at their actual retained pixel size.
