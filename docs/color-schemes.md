# Color schemes

The shared QtCore `AppearanceCatalog` owns scheme IDs, translated built-in
names, light/dark classification and validated user entries. The shared
QtGui `AppearancePalette` owns the built-in color definitions and maps the
same 15 roles and pattern opacity to Widgets and Quick. No backend, account
or server setting owns UI appearance.

## Storage and selection

`appearance/customSchemes` is a QString JSON document:
```json
{"version":1,"schemes":{"nordic":{"name":"Nordic","dark":true,"colors":{},"chat":{}}}}
```
The example omits the required role values. `colors` contains window,
surface, header, headerText, text, muted, placeholder, link, accent,
accentText, divider and avatar; `chat` contains background, incoming,
outgoing and patternOpacity. Every color is an opaque six-digit HEX value,
opacity is a number from 0 to 1. Invalid entries are ignored; malformed or
unknown document versions fall back to built-ins. Names are bounded to 100
characters, the catalog to 128 entries and input to 1 MiB. Native/System
(`default`) is never an editable scheme. Built-in IDs remain stable; a
same-ID entry overrides all roles, and resetting removes only that entry.
New IDs are generated independently of the display name. Light/dark
classification is explicit and determines the light/dark mappings.

Desktop exposes three radio buttons (Light, Dark, Auto) and two always-visible
palette mapping selectors. An empty mapping is displayed as Native in Auto
and Built-in (automatic) in a forced mode. Auto follows the OS and can use its
unmodified native palette. Forced modes always use the matching custom or
built-in palette, independently of Qt version and native platform support.
The inactive mapping is disabled, not erased; returning to Auto restores
both saved mappings. The app observes the OS color-scheme hint without
overriding it. An invalid or missing forced mapping falls back to the matching
built-in, including when a built-in override has been reclassified.
A one-time migration from the old global palette preserves manual selection
by moving it into the corresponding mapping and selecting its mode; the
other mapping and Android's existing global selector remain unchanged.

## Desktop editor

Appearance → Edit schemes opens a modal, local editing session. Fifteen
swatches in a two-column grid open QColorDialog; a separate opacity control
and Dark scheme checkbox complete the editor. The compact preview uses
ordinary widgets, the real palette conversion and the same desktop
wallpaper tile renderer as the timeline. It intentionally does not create
a live Account, ChatArea or network-backed post widget. Preview colors
never recolor the editing controls. Switching schemes keeps edits in
the local catalog; Save As copies the current draft and leaves its source
as it was when loaded. Reset and Delete are reversible until Save.
Import and Export use a single-scheme JSON document
`{"version":1,"scheme":{...}}` with the same complete validated entry;
import generates a fresh ID and cannot overwrite another scheme.

The editor's Save stages the catalog and both palette choice lists in
the parent settings form. Other pending settings remain intact. Existing
selector widgets refresh without rebuilding the form. Invalidated selections
fall back to the empty automatic mapping. The normal preview/persistence path updates
application palette, wallpaper and existing bubbles; Cancel in the parent
restores the initial catalog, choices and selections. No restart required.
Styled reaction chips observe their immediate parent's palette changes as
well as their own because Qt stylesheet polish can prevent child palette
inheritance. The existing label updates without recreating its reaction widget.
The sidebar menu and search icons both follow the header's `ButtonText`
brush. The menu indicator stylesheet can keep the button's own palette
unchanged when the application switches schemes.
A new scheme becomes available in the selector but does not automatically
replace the active scheme. Quick can resolve and display stored custom
schemes; the editor itself is desktop-only.

## Desktop backgrounds

The sidebar and composer use the inherited `QPalette::Window` brush.
Desktop post lists, including the channel and thread, use `QPalette::Base`
in Native and unedited Light and Dark schemes. Named presets and saved
overrides keep their own chat background. The scheme editor previews the
same choice using its staged catalog.

The desktop Themes tab sets the background independently of the color scheme:
standard tinted pattern (default), solid scheme color, or a locally selected
raster image. The choice and path are global local appearance preferences,
not account state; switching mode retains the last selected path. The settings
preview and Cancel use the ordinary MLOptions transaction. Modern ignores
these values; the scheme editor continues to preview the scheme's own pattern.

A custom image is center-cropped to cover the viewport without distortion,
never stretched or tiled. The source is not copied or uploaded. A missing,
invalid or oversized file falls back to the standard pattern. Decoding occurs
only on wallpaper refresh, not during painting; the shared Qt pixmap cache
stores the bounded raster by file identity and modification metadata. The
input limit is 64 MiB / 32 megapixels, and the loaded raster is at most 1536
pixels per edge. Animated formats use a static frame. Android is unchanged.

## Verification

Regression cases in MLOptionsTest and ApplicationFontTest cover complete
palette serialization, invalid color/ID rejection, built-in overrides,
catalog rollback, live selector updates, light/dark filtering and deletion
of an active scheme. Real editor layout, native QColorDialog behavior and
platform-specific palette rendering still need interactive acceptance.

The desktop chat header uses a one-pixel divider with the live palette's
`Mid` role. Splitters respect the configured divider except for dark
palettes where it is nearly indistinguishable from the window background.
