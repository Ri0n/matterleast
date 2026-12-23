# Seasonal Snow native plugin

Seasonal Snow is a bundled desktop plugin using the public
`MainWindowOverlayInterface/1.0`, `HeaderMenuInterface/1.0` and
`ProfileAvatarOverlayInterface/1.0` capabilities. It does not depend on
`MainWindow`, `ChatArea`, or any other MatterLeast internal Qt class.

## Activation and timing

The snow effect is enabled automatically by the **local calendar date**
from December 24 through January 7, inclusive. The enabled plugin checks
the date on enable and attachment, then runs one plugin-owned
**single-shot** timer until the next local midnight. Outside the holiday window the
animation timer is completely stopped; there is no polling every frame
for the date. A suspended computer catches up at the next delivered
calendar timer tick.

To preview the effect in development builds outside the holiday period,
start the application with `MATTERLEAST_SNOW_PREVIEW=1`. This is a
temporary process-local test override, not a persistent setting.

While the season or preview is active, the sidebar hamburger menu offers
a **Snow** submenu with three mutually exclusive presets:
- **Off**: pause the effect for the current process; retain saved parameters.
- **Light snow**: the defaults (150% size, 100% intensity).
- **Heavy snow**: the supported maxima (300% size, 250% intensity, up to
  55 flakes).

The two active presets update the live size and intensity of every window,
including subsequently attached windows, and save those values in the
plugin settings through the scoped settings host. The independent frame
rate setting is unchanged. Custom slider values remain supported; if they
do not match an active preset exactly, neither intensity choice is checked.
A fresh launch or plugin re-enable restores automatic snow with the saved
size and intensity; users can disable the plugin persistently in Settings → Plugins.
Off stops the animation timers and removes Wayland snow surfaces, but
normal calendar checks continue so the menu disappears outside the season.

## Sidebar hat

During the season or preview, the user's own enabled sidebar avatar wears a
red Santa hat with a white brim and pom-pom. Clicking the hat turns off
any active effect or selects and saves **Light snow** when paused. Heavy
snow is available only through the menu (or the settings sliders).
The cap becomes muted red when snow is paused and remains clickable. Its tooltip describes the next action. Outside the
season or without an available profile, the hat is hidden.

The decoration is a static, mask-shaped button painted by the plugin. On a
48-pixel avatar it fits in a 70 × 29 logical-pixel rectangle, extending 10
pixels above and 19 pixels onto the avatar. The white brim follows both
sides of the circle, the red fabric ends behind the brim and the pom-pom
hangs entirely to the right. The plugin requests up to 16 logical pixels
of right overhang from the host so it does not obscure the profile text.
The request is released on hide or unload. It does not resize the 68-pixel
header or the avatar. The sidebar's left margin remains 6 pixels; clicks
outside the hat's visible outline still reach the avatar and its presence
badge. It has no animation timer, and is destroyed when its anchor
or plugin is removed.

## Presentation

The overlay covers the main window client area, including sidebars and current
chat panes. Separate native popups and detached thread windows have their own
surfaces.

- The layer is click-through. The QWidget renderer uses
  `WA_TransparentForMouseEvents` and the Wayland surface sets
  `WindowTransparentForInput` and `WindowDoesNotAcceptFocus`.
- Sparse flakes (6–22 at 100% intensity, depending on window area) move at
  slightly different speeds (18–34 logical pixels/second) and rotate slowly
  (8–22 degrees/second). The plugin exposes live **Intensity** (25–250%),
  scaling the population with a safety cap.
- **Snowflake size** defaults to 150% of the original 3–6.5 logical-pixel
  radius (resulting radii 4.5–9.75). The three base radii are 3, 4.75 and 6.5.
  Users can choose 50–300%. Existing
  flakes resize immediately without restarting or respawning.
- Small translucent flakes and slight sideways oscillation minimize
  interference with chat text. Colors follow the current palette.
- Animation pauses whenever the main window is minimized or hidden,
  and the overlay tracks window resizing.
- Disabling or unloading the plugin destroys both the overlay and its native
  surface, and removes the parent event filter before the library unloads.

Through `MainWindowOverlayInterface` the host provides a `QWidget*` for the main
window. The plugin owns its visuals, timer and cleanup.

## Distribution

The desktop build generates `matterleast-seasonal-snow` as a native
plugin and installs it into `<application directory>/plugins`, one of
the existing PluginManager discovery locations. Like other native
plugins, it can be turned off or back on under **Settings → Plugins**.
Its settings extension provides snowflake size (default 150%), intensity
(default 100%) and a frame rate of 15–30 FPS (default 15). Values are persisted
by the host, restored on re-enable and updated immediately, including outside
the active season.
No snow effect is produced on startup outside the season unless preview
mode is explicitly enabled.

The `seasonal-snow-test` tests date boundaries, daily scheduling, a
live plugin instance, click-through behavior, resizing, hat placement and
hit-testing, synchronization with the sidebar menu, and unload.

## Animation cost and sprite cache

The six identical arms have a 60-degree rotational period. Each overlay lazily
rasterizes at most 3 sizes × 60 one-degree frames (180 pixmaps), keyed by the
current size setting, device pixel ratio and light/dark frost color. A change
replaces the old cache; pausing snow or leaving the season releases it. Cached sprites are
painted at their final device resolution without per-frame rotation or scaling.
Two physical pixels of padding beyond the stroked radius keep an alpha border
around the antialiased sprite.

A precise timer drives both renderers at the selected frame rate. Changing the
rate updates the timer interval and starts a fresh diagnostic sample. The elapsed
animation clock and sprite positions carry over. Each frame clips the old and
new bounds of changed sprites to the viewport. Paint visits only sprites
intersecting this region. Resizing or changing theme, scale, snowflake size or
intensity can repaint the entire overlay.

On Wayland with Qt 6.8 or newer, a child `QWindow` has an independent alpha
backing store. The plugin clears and redraws only the affected area of that
store, so a snow frame leaves the main window's backing store and widgets
idle. The subsurface needs its own window-sized shared-memory buffers. The
plugin releases the surface on hide or minimize and recreates it on restore or
native parent replacement. The QWidget renderer serves other platforms and
older Qt Wayland versions. It uses Qt's normal background propagation to
restore pixels at the old positions. [Qt Wayland input-region implementation](https://github.com/qt/qtwayland/blob/v6.8.3/src/client/qwaylandwindow.cpp#L433-L455)

The optional [window visibility accessor](plugins.md#window-visibility-host)
stops the frame timer on Hidden or Occluded, keeps sprites and positions, and
restarts the elapsed clock on Visible or Unknown. Without the accessor, the
main widget's hide and minimize events still stop the timer.

## Measuring animation cost

Set `MATTERLEAST_SNOW_VISIBILITY=0` for a comparison without the visibility
subscription. Set `QT_LOGGING_RULES=matterleast.seasonal.snow.perf.debug=true`
to log animation ticks per second, flake count, requested dirty area and DPR
every five seconds. Measure submitted buffer commits separately from animation
ticks. For an A/B run, keep the window size, theme, content and intensity the
same, and allow the sprite cache to warm up before sampling.

### KDE Wayland comparison

The synthetic comparison used Qt 6.10.2 on Kubuntu 26.04, with a 2304 × 1008
window containing a channel tree and rich-text rows, 22 flakes, DPR 1 and a
target frame rate of 30 FPS.
CPU is given as a percentage of one logical CPU. Samples used `perf stat`
with `task-clock` after a 3.2 s warm-up. The frame rate comes from counting
buffer commits in a separate `WAYLAND_DEBUG=client` run.

| Revision | Client CPU | Buffer commits/s |
| --- | ---: | ---: |
| First sprite cache (`0aea00db`) | 11.7% | 30.3 |
| Frame pacing experiment (`b1526953`) | 10–12% | 29.4 |
| Dedicated snow surface | 3.1% | 30.3 |

A `perf record` call graph on the shared QWidget store showed
`QWidgetPrivate::drawWidget`, `QLabel::paintEvent`, `QTreeView::paintEvent`
and `QTextEngine::shapeText`. The client used about 11.5% CPU with the chat
on Wayland, 7.9% with the chat offscreen, and 3.3% with a flat Wayland
window. In the chat profile, `QBackingStore::beginPaint` and
`QBackingStore::flush` accounted for roughly 3.5% and 1.5% of client
samples, respectively. Qt reused shared-memory buffers and sent
`damage_buffer` rectangles with each commit. The native renderer sent
about 0.38% of the window area as damage per frame and produced zero
main-window commits during the sampled animation.
[Qt 6.10.2 Wayland backing store](https://github.com/qt/qtbase/blob/v6.10.2/src/plugins/platforms/wayland/qwaylandshmbackingstore.cpp#L169-L196)

In the same scenario, whole-process KWin CPU was about 13.3% with the
first sprite cache and 16.5% with the snow surface, measured from
`/proc`. The client's peak RSS was about 20 MiB higher. The separate
surface therefore trades some compositor time and memory for less
client CPU. The minimized sample stayed below 0.01% client CPU.

### Tests

The plugin test checks sprite reuse, unclipped pixels, DPR, live frame rate
changes, sparse QWidget painting, pause and unload. Running the overlay
lifecycle test on a Wayland session with Qt 6.8 or newer also checks the native
surface's alpha format, input flags, geometry and destruction on hide and unload.

The Snow input workflow builds the plugin separately with Qt 6 and runs
`tests/snow-input` on X11 (Xvfb with XTest) and Windows (SendInput).
Use an isolated interactive desktop because the test moves the system pointer
and clicks. It checks a real button before attachment, during animation,
after resize and after disable. Offscreen Qt cannot exercise OS hit testing.
