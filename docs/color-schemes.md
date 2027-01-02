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
foreground instead. Native themes use the current palette text color. Optional chat fields randomThreadColors (boolean), threadAccents (up to 64 colors) and
threadBackgroundOpacity (0 to 1) customize inline threads. Except for interaction backgrounds, colors use opaque six-digit HEX values,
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
list and header backgrounds with their text colors above Unread channel. In Simple mode each swatch opens
QColorDialog. Accepting a different RGB unlinks just that swatch. Advanced mode pairs each state’s background (BG) and foreground
(FG) on a single row. The color dialog edits interaction alpha, including
the effective menu hover alpha. Cancel restores the original automatic setting.
Pattern opacity and the Dark scheme checkbox follow the colors. The collapsed Thread accents
section includes Random thread colors and shared reply background opacity.
Unchecking Random thread colors reveals an editable list of one to 64 swatches. Switching
modes preserves the fixed palette. Schemes without an explicit mode use
fixed colors if they contain a saved palette and random colors otherwise.
Expanding it previews a starter and a reply. Adding or editing a fixed
color previews that accent. Cancel restores the previous preview. Removing
the previewed accent selects the next one, or the preceding one at the end. The compact preview uses
ordinary widgets, the real palette conversion and the same desktop
wallpaper tile renderer as the timeline. It intentionally does not create
a live Account, ChatArea or network-backed post widget. Preview colors
never recolor the editing controls. Switching schemes keeps edits in
the local catalog; Save As copies the current draft and leaves its source
as it was when loaded. Reset and Delete are reversible until Save.
Import and Export use a single-scheme JSON document
`{"version":1,"scheme":{...}}` with the same complete validated entry;
import generates a fresh ID and cannot overwrite another scheme.

### Named palette

Advanced mode exposes a collapsed **Palette** section. All rows expand
inside the main form without a nested scrollbar. Add any number of named
RGB colors within the catalog size limit. New colors start with the scheme
accent. Click a preview to change all linked swatches together.
Renaming preserves links. Removing a color leaves its consumers at their
current values.

Advanced swatches, including fixed thread accents, offer **Manual color**
and **Palette color** tabs. The manual tab embeds Qt's color picker.
Both tabs share an Opacity percentage for translucent roles. RGB-only edits
retain the original eight-bit alpha, even when its displayed percentage is rounded.
Click a palette row or press Space to link it,
choose another to switch, or activate the linked row again to unlink.
A chain icon beside each linked swatch in the main editor shows its status.
Hover over a linked swatch to see its palette name and hexadecimal value.
Switching tabs keeps the link. Only alpha remains editable on linked
translucent roles. Cancel restores the original color, link and hover mode.

Version 1 entries optionally store an ordered `palette` array of objects
with `id`, `name` and `rgb`, plus a `links` object mapping role keys and
zero-based `thread0`, `thread1` etc. to stable IDs. Ordinary color fields
always contain the resolved colors for rendering. Validation rejects
missing targets and RGB mismatches. The desktop editor seeds pristine
Mattermostish and Amber Dusk with shared colors. Numbered shades run
from dark to light within each group. Single-use values such as Avatar
stay manual except for Mattermostish’s `Base`, which starts with the Window
color and links to that role. Its destination bar uses `Surface 0` alongside
the sidebar background. Mattermostish uses unprefixed names for the navy interface
and sidebar, and `Light` names for menus, chat, its header and the composer.
Identical RGB values have independent links across these regions. In
particular, `Text`, `LightBase` and `LightAccentText` all start white.
Amber Dusk uses `Base 0` for Window, `Base 1` for the sidebar, header and menus,
and `Base 2` for the normal chat and composer backgrounds. Its fixed accents link where they share a palette RGB.
The 12 generated fallback thread colors are populated afterwards and never
seed palette entries.
Existing overrides retain their saved links or lack of links until reset.

### Saving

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

## Simple and Advanced themes

Schemes predating the mode field retain their custom header and sidebar
colors without activating interaction overrides. Saving unrelated edits
keeps the mode absent until the user chooses Advanced.

The desktop editor saves the mode per scheme in `colors.advanced`. Simple
uses Window for both headers and Text for header, sidebar and unread labels.
The sidebar background remains independent. Hidden Advanced values survive
saving, export and switching modes. Preview and desktop rendering resolve
these overrides on a copy of the draft. Advanced frames the Interface,
Context menus, Sidebar, Chat and Composer groups. Chat owns its header,
pattern and thread accents. Dark scheme applies to the whole scheme.

Sidebar buttons, the destination bar, chat header, chat content and composer each have independent
button foregrounds, hover pairs and active pairs. Each control follows
the nearest regional container, including floating formatting controls.
Settings and the scheme editor use Interface text for normal and hovered
buttons, retaining the general hover fill and active pair. This also applies
to imported schemes with separate general button foregrounds.
Post quick actions always use menu colors. Older version 1 entries inherit
the general button colors and divider when regional fields are absent.

Amber Dusk and Mattermostish start in Advanced. Amber Dusk keeps its wallpaper pattern disabled. Mattermostish combines a navy
interface with a white header, chat and composer. Sidebar buttons use white
on navy. Selected menus and light-region active buttons use 20% blue on
the local surface. Incoming authors and wallpaper use
Chat text. Own authors use Link. Post list viewports apply the local chat
background and foreground together so collection titles, quotes, mentions
and thread excerpts inherit readable colors even on a light timeline inside
a dark window. Advanced **Muted text** controls timestamps, thread summaries, quotes and
excerpts in Messages, second-line previews in Sidebar and shortcut hints in
Context menus. The optional version 1 colors `chatMuted`, `sidebarMuted` and
`menuMuted` default to the interface placeholder with a contrast-safe fallback
on each local background. Explicit colors apply without additional dimming.
Thread summaries inherit the timeline palette, including unread icon emphasis. Inactive
navigation tabs retain the interface placeholder on the interface surface.

First activation and Reset advanced colors derive headers and normal text
from Simple, menu background from Window and interaction fills from Accent.
Hover uses 31/255 for menus and sidebar, 36/255 for buttons and 40/255 for
chat. Selected chat uses 34/255. Other selections use Accent and Accent text.
The full scheme Reset restores the original preset.

Composer background fills the entire footer and formatting panel, including
button margins and staged attachments. The gap above the footer uses
the same surface while retaining layout spacing for Vim focus borders.
Inline replies tint the input surface.
Composer text and placeholder colors apply to the input and its previews.
Reply and editing cards derive their gray fill and bar from Composer
background and text. Their author and excerpt, along with the inline thread
excerpt, use Composer placeholder. The inline thread tint stays behind the card. Chat and
Composer each have a Text selection fill with opacity and an opaque Selection
foreground. Both default to Accent and Accent text. Selecting characters
uses the local editor palette independently of whole-message feedback.

Menus, sidebar, chat and buttons have independent normal, hover and selected text. Buttons call
the selected state Active and use it for presses, toggles and destinations.
In Advanced mode, Settings navigation uses Sidebar background and text
throughout the list, including the space below the rows. Hover and selection
use the corresponding Sidebar pairs. Simple and Native retain AlternateBase.
Both message hover toolbars follow Context menus. Menu glyphs resolve
normal, hover and selected colors at raster time, including on retained
actions. Explicit icon tints remain fixed. Autocomplete outlines the current
Enter target even when selection is transparent and focus stays in the editor.
Widgets with custom paint roles follow the appearance notification even if
Qt emits no palette change. Opaque list viewports receive direct updates.
Menu separators and the toolbar outline blend 20% menu text into the menu
background. File metadata and structured cards follow the message foreground
through hover and selection. Staged uploads use Composer text.

**Advanced → Interface → Vim focus** sets one border color for the sidebar,
chat and composer. The optional `vimFocus` color defaults to Accent.
It affects only the pane outline, including the dashed
insert-mode outline. The mode badge and selected row strip retain their colors.
The Vim outline follows only rounded corners along its outer edges. Interior seams and docked thread dividers stay square.

Hovered sidebar categories use the Sidebar buttons **Active** foreground for
the title, disclosure arrow and actions. Keyboard highlighting uses the same color.
Sidebar selection keeps its 4 px right accent strip inset by the Vim zone border. Chat applies feedback
behind bubbles below separators. The thread stripe stays above row feedback
even at full opacity. Menu keyboard focus has a separate dotted outline so
checked actions and transparent fills cannot hide the current action.
Interaction fills accept #RRGGBB and #AARRGGBB and composite once.

Version 1 imports retain earlier shared hover and selection values as defaults
for independent roles. When the mode is absent, an explicit hover and
selection pair enables Advanced styling.

## Desktop compact buttons

Compact buttons use a 4 px corner radius and a 1 px inset in logical
coordinates. Selection borders stay inside this outline. The channel
unread filter uses the solid toolbar selection.

In Simple mode, compact actions share the widget palette highlight at 14% on hover and
26% on press. Checked toolbar actions use solid highlight and highlighted
text. Team pills, emoji tabs and checked header controls retain their own
foreground over a tinted selection with an accent outline. Keyboard focus
uses a separate dotted outline so mouse focus cannot imply selection.

Shared and standalone post toolbars use the same symbolic button factory.
Changing saved state changes the SVG resource. The button paints it with
the current palette. Compact file actions keep their platform icons, and
media controls retain a translucent surface beneath the interaction tint.

## Symbolic icons

The widget or preview selects the foreground from its own palette and state.
Use `IconUtils::tintedSymbolicPixmap` for SVG resources and `tintedIconPixmap`
for supplied icons at a known logical size and device scale. Both color a copy
of the alpha mask. For controls that need a QIcon, the same engine renders
either source on demand. Keep the SVG cache independent of foreground colors.

## Desktop backgrounds

Channel and thread headers and the selected navigation tab use **Header**.
The selected sidebar tab and the Servers, Channels and Activity toolbars use **Sidebar header**.
MainWindow registers each sidebar toolbar with WindowCorners when it creates
the page, including Servers when installed later. NavigationUiController
supplies the active central and docked conversations when synchronizing gutters.
WindowCorners observes those surfaces while rounding is active. It reuses a
single mouse-transparent decoration per rounded surface, masked to its corners.
The Vim frame reads those same resolved radii. The tab separator sample is
reused until the strip geometry, style, palette, activation or display changes.
Simple presets use **Window** for both **Header** and **Sidebar header**.
Quick preserves the original built-in headers. Explicit custom headers apply
to both frontends. Older schemes inherit **Header** for the sidebar header,
**Header text** for its foreground and **Text** for sidebar rows. Missing
foregrounds are adjusted for contrast against their respective backgrounds.

Local header palettes pair Window with WindowText, Text and ButtonText.
Use the same foreground for symbolic icons and the active tab close button.
Links that would disappear against the header use its foreground. The
expanded topic popup and bookmark bar use the header palette, including
live updates. Bookmark controls use Chat header button colors and retain
full-color emoji and file artwork. Native inherits platform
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
The sidebar divider marks the Activity read boundary. The destination bar
uses the change of surface without an extra line. Chat divider colors the
header rule, date lines and attachment borders. Interface divider remains
the fallback for thread splitters and general widgets. In Advanced mode
the docked thread splitter uses Chat divider through both composers. The sidebar and chat
meet directly, with an invisible resize target on the chat side.

In Advanced mode, **Sidebar → Destination bar** controls the footer below
Channels and Activity. Normal sets the background and icon foreground.
Hover and Active each set an overlay with independent alpha and an icon
foreground. Older schemes default to Window and the sidebar button roles.
Simple and Native keep the inherited footer surface. The sidebar account
row and Simple composer use the inherited `QPalette::Window` brush. Only the scrolling viewports of Channels and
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

Desktop chat compares the resolved timeline background before wallpaper
with the header and composer backgrounds independently. Matching colors
get a one-pixel Chat divider (falling back to `Mid`) immediately above the
timeline or pinned list and immediately below the timeline, respectively.
Different colors meet directly. These rules occupy existing layout gaps.
When either list moves, repaint both header divider positions because the old line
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

## Desktop rounded corners

Appearance → Themes → Rounded corners is a global desktop preference
(`appearance/roundedCorners`, off by default). Corner radius
(`appearance/cornerRadius`) accepts 1–16 logical pixels and defaults to 5.
Disabling rounding preserves the radius and window offset and disables both inputs.
Only adjacent surfaces with different effective background colors round.
The chat compares its base color, independent of wallpaper and message content.
The timeline rounds its upper corners when it differs from the header and
its lower corners when it differs from the visible composer. Both left
corners reveal the normal sidebar list background. The right corners reveal
the header and composer respectively. A full-width thread follows the same
rules. Both sides of a docked thread divider remain square.
The composer compares the normal destination bar color, independent of hover
and selection. Header tabs shift with the corresponding left curve.
The navigation row reserves space at a rounded right edge too. At each
rounded header corner, the separator follows the arc using the active Qt
style’s tab base colors and thickness. Qt still paints the selected tab join.

Window offset (`appearance/windowOffset`) sets the window-colored margin on
each left, right or bottom edge with an outer curve. It accepts 0–16 logical
pixels and defaults to 5. Zero keeps the curves without adding margins.
Docked conversations share these margins. When rounding is enabled the
header, separators, timeline and composer share the same right edge. The
window offset replaces the timeline and composer's usual right gutter.
Detached thread windows keep their original layout.
