# Color schemes

The shared QtCore `AppearanceCatalog` owns scheme IDs, translated built-in
names, light/dark classification and validated user entries. The shared
QtGui `AppearancePalette` owns the built-in colors. Catalog validation, JSON
conversion and the desktop editor share `AppearanceCatalog::visitColors`.
Each entry binds its storage key and translated label to a named palette
field. No backend, account or server setting owns UI appearance.

## Storage and selection

`appearance/customSchemes` is a QString JSON document:
```json
{"version":1,"schemes":{"nordic":{"name":"Nordic","dark":true,"colors":{},"chat":{}}}}
```
The example omits the required role values. `colors` contains window,
surface, header, headerText, text, muted, placeholder, link, accent,
accentText, divider, avatar and the optional Widgets sidebar roles
sidebarBackground, sidebarText, sidebarHeader, sidebarHeaderText and
unreadChannel. The `chat` group contains background, incoming, outgoing and
patternOpacity. Missing unreadChannel falls back to sidebarText. Desktop applies this role to unread
and mentioned channel and Activity thread labels and symbolic icons. Selection uses the highlighted
foreground instead. Native themes use the current palette text color. Optional chat fields randomThreadColors (boolean), threadAccents (12 colors) and
threadBackgroundOpacity (0 to 1) customize inline threads. Except for hover and selection, colors use opaque six-digit HEX values,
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
overriding it. On macOS, when a forced or server-selected scheme conflicts
with the system light/dark mode, the desktop switches native macOS controls
to Fusion so their indicators and text use the same palette. Matching modes
and Auto restore the original native style.

On Windows, built-in and user-defined palettes use Fusion for native controls
and menus, including when Auto selects a mapped scheme. Returning to the
unmodified system palette restores the startup style. Explicit alternative
widget styles are left alone.

Document-mode tab bars refresh their entire strip on window activation and
deactivation. The macOS style changes the background even when the active
and inactive palette colors match. Partial overlay repaints must not leave
the previous window state visible between updated regions.

An invalid or missing forced mapping falls back to the matching
built-in, including when a built-in override has been reclassified.
A one-time migration from the old global palette preserves manual selection
by moving it into the corresponding mapping and selecting its mode; the
other mapping and Android's existing global selector remain unchanged.

## Desktop editor

Appearance → Edit schemes opens a modal, local editing session. The two-column
grid groups swatches under Interface, Sidebar and Chat. Sidebar pairs the
list and header backgrounds with their text colors above Unread channel. Each swatch opens
QColorDialog. Pattern opacity and the Dark scheme checkbox follow the colors. The collapsed Thread accents
section includes Random thread colors and shared reply background opacity.
Unchecking Random thread colors reveals an editable list of one to 64 swatches. Switching
modes preserves the fixed palette. Schemes without an explicit mode use
fixed colors if they contain a saved palette and random colors otherwise.
Expanding it previews the selected accent on a starter and a reply. The compact preview uses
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
brush through live theme changes.
A new scheme becomes available in the selector but does not automatically
replace the active scheme. Quick can resolve and display stored custom
schemes; the editor itself is desktop-only.

## Low contrast focus color

Desktop schemes optionally store a boolean `colors.lowContrastFocus` and two
swatches, `colors.hover` and `colors.selection`. The option defaults
to off unless a scheme enables it. The built-in dark theme Amber Dusk
(`amber-dusk`) enables it with a translucent hover and opaque selection.
Its sidebar uses the window background, and threads use ten fixed colors.
First enable for schemes without swatches blends 8% and 15% accent respectively into the window
color. Disabling hides both swatches and retains their values. Enabled
schemes require both colors. Each swatch has its own opacity control from
0% to 100% and an alpha channel in the color picker. Six-digit `#RRGGBB`
values are fully opaque. Translucent colors use Qt's `#AARRGGBB` format.
The opacity affects the fill only. Accent strips and glyphs
retain their contrast. Menu styles that repaint the background receive
the color already composited over the menu surface to avoid double tinting.

Context menus use hover for the item under the pointer and selection for
checked, pressed or keyboard-selected items. Disabled entries retain their
native appearance. Qt's Highlight stays
the accent for text selection and semantic indicators. A focus-only edit
therefore requires repainting even when the application palette is unchanged.
Checked toggles use accent ink on a borderless selection fill. Hovered and active
destinations use the full button rectangle without an outline. Channel and
Activity selections retain ordinary or unread ink at full opacity and add
a 4 px accent strip on the right, excluding row spacers. Vim mode reserves
the zone border width between the strip and the right edge.

## Desktop compact buttons

Compact buttons use a 4 px corner radius and a 1 px inset in logical
coordinates. Selection borders stay inside this outline. The channel
unread filter uses the solid toolbar selection.

With low contrast focus disabled, compact actions share the widget palette highlight at 14% on hover and
26% on press. Checked toolbar actions use solid highlight and highlighted
text. Team pills, emoji tabs and checked header controls retain their own
foreground over a tinted selection with an accent outline. Keyboard focus
uses a separate dotted outline so mouse focus cannot imply selection.

Shared and standalone post toolbars use the same symbolic button factory.
Changing saved state changes the SVG resource. The button paints it with
the current palette. Compact file actions keep their platform icons, and
media controls retain a translucent surface beneath the interaction tint.

## Desktop backgrounds

Channel and thread headers and the selected navigation tab use **Header**.
The selected sidebar tab and the Channels and Activity toolbars use **Sidebar header**.
Built-in schemes use **Window** for both **Header** and **Sidebar header**.
Quick preserves the original built-in headers. Explicit custom headers apply
to both frontends. Older schemes inherit **Header** for the sidebar header,
**Header text** for its foreground and **Text** for sidebar rows. Missing
foregrounds are adjusted for contrast against their respective backgrounds.

Local header palettes pair Window with WindowText, Text and ButtonText.
Use the same foreground for symbolic icons and the active tab close button.
Links that would disappear against the header use its foreground. The
expanded topic popup keeps its own window palette. Native inherits platform
roles. ApplicationAppearance notifies the sidebar after resolving a scheme,
including changes of server or OS mode that leave the Qt palette unchanged.
Tab colors are inputs to the widget style. The selected tab uses its header
brush and inactive tabs use **Surface**. Inactive navigation labels use
**Placeholder**, while sidebar labels retain **Text**. Native keeps the
system palette and uses Window for headers. Qt paints the complete tabs,
including shading, hover feedback, overlap and outlines. Do not overpaint
the interior with a rectangle. The standalone navigation bar uses the
height from SE_TabWidgetTabBar so styles such as Breeze have room for
the baseline. The sidebar already gets this geometry from QTabWidget.
Document mode has no pane frame. Clear HasFrame on the tab option even
in Native so Fusion joins the selected tab to the toolbar using Window
instead of the shaded panel color derived from Button.
Navigation tab close targets follow the style's close indicator and
interface font. Balance the centered title against the visible cross,
including the space inside its hit target.
A separate **Divider** sits beneath each sidebar toolbar.

The sidebar account row, shortcut footer and composer use the inherited
`QPalette::Window` brush. Only the scrolling viewports of Channels and
Activity use **Sidebar background** and **Sidebar text** for `Base` and `Text`.
Built-ins default to the desktop chat color without wallpaper. Native keeps
the system Base brush. Older custom schemes without `colors.sidebarBackground`
use `chat.background`. Once saved in the editor, the two colors are independent.
The frame and scroll bars retain their original palette.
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

The desktop chat header paints a one-pixel `Mid` divider directly above
the timeline or pinned list so no layout gap exposes the window background.
When either list moves, repaint both divider positions because the old line
lies outside the child’s exposed region. Splitters respect the configured divider except for dark
palettes where it is nearly indistinguishable from the window background.

Inline threads use a stable FNV-1a hash over the starter ID's UTF-16 code
units. A final mixing step spreads similar IDs across 360 hues. Base lightness
selects saturation and brightness. Fixed palettes use the original hash modulo the palette length. The starter and replies share a solid bar. Only replies tint
the underlying chat background, at 18/255 opacity by default. The symbolic
icon and composer bar use the solid accent. The composer retains its fixed
blend over Window independently of reply opacity. Quote cards paint
an opaque gray derived from Base and Text so the surrounding tint cannot bleed
through. Their own gray bar remains visible inside the thread bar.
