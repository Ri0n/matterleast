# Seasonal Snow native plugin

Seasonal Snow is a bundled desktop plugin using the public
`MainWindowOverlayInterface/1.0` capability. It does not depend on
`MainWindow`, `ChatArea`, or any other MatterLeast internal Qt class.

## Activation and timing

The snow effect is enabled automatically by the **local calendar date**
from December 24 through January 7, inclusive. The enabled plugin checks
the date when attached to the main window, then runs a **single-shot**
timer until the next local midnight. Outside the holiday window the
animation timer is completely stopped; there is no polling every frame
for the date. A suspended computer catches up at the next delivered
calendar timer tick.

To preview the effect in development builds outside the holiday period,
start the application with `MATTERLEAST_SNOW_PREVIEW=1`. This is a
temporary process-local test override, not a persistent setting.

## Presentation

The overlay is a transparent `QWidget` child of the main window. It
covers the window client area, including sidebars and current chat panes,
but not separate native popups or detached thread windows.

- `WA_TransparentForMouseEvents` makes the entire layer click-through.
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
- Disabling/unloading the plugin deletes the overlay and removes its
  parent event filter before the shared library is unloaded.

Only `MainWindowOverlayInterface` has been added to the public plugin
SDK. The host provides a `QWidget*` for the main window; the extension
owns its visuals, timer and cleanup.

## Distribution

The desktop build generates `matterleast-seasonal-snow` as a native
plugin and installs it into `<application directory>/plugins`, one of
the existing PluginManager discovery locations. Like other native
plugins, it can be turned off or back on under **Settings → Plugins**.
Its settings extension provides snowflake size (default 150%) and intensity
(default 100%) controls. Values are persisted by the host, restored on
re-enable and updated immediately, including outside the active season.
No snow effect is produced on startup outside the season unless preview
mode is explicitly enabled.

The `seasonal-snow-test` tests date boundaries, daily scheduling, a
live plugin instance, click-through behavior, resizing and unload.

## Animation cost and sprite cache

The six identical arms have a 60-degree rotational period. Each overlay lazily
rasterizes at most 3 sizes × 60 one-degree frames (180 pixmaps), keyed by the
current size setting, device pixel ratio and light/dark frost color. A change
replaces the old cache; leaving the season releases it. Cached sprites are
painted at their final device resolution without per-frame rotation or scaling.
No new persistent option is needed for the three size variants.

At the existing 33 ms cadence the overlay invalidates only the previous and
next sprite rectangles for changed flakes, clipped to the viewport; unchanged
and offscreen flakes do not request a paint. Normal QWidget background
propagation restores the underlying content at the old positions, and paint
visits only sprites intersecting the dirty region. Resize, theme/scale and
settings changes may still trigger a full repaint. No separate native window,
backing-store alpha clear or change to click-through/pause/unload semantics.

The existing plugin test checks frame periodicity, reuse, unclipped pixels,
DPR/theme/size invalidation and actual sparse paint regions. Real desktop CPU
and compositor measurements are still required; these tests do not establish a
percentage CPU improvement.

The optional window visibility accessor pauses only the frame timer when the core reports Hidden or Occluded. It retains sprites and positions and restarts the elapsed clock when visible/unknown. On older hosts without the capability, existing hide/minimize behavior remains. The core owns the monitor; no platform-specific polling or window enumeration in this plugin. Real desktop coverage verification remains pending.

## Wayland frame pacing experiment

On Wayland, request a native frame after a single-shot 33 ms delay instead of running an unconditional periodic animation timer. Advance only after permission, with at most one outstanding request; other platforms and older hosts fall back to the timer. Qt may deliver requests even for covered windows; this is an experiment, not a guaranteed occlusion detector. For repeatable A/B measurements use `MATTERLEAST_SNOW_PACING=timer` to bypass native pacing, and additionally `MATTERLEAST_SNOW_VISIBILITY=0` to bypass the visibility subscription. With `QT_LOGGING_RULES=matterleast.seasonal.snow.perf.debug=true`, log actual animation FPS, flake count, dirty area and DPR every five seconds while running. The metric is requested dirty area, not actual compositor CPU cost. Keep the window size, content and intensity identical, and allow the cache to warm up.
