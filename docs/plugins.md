# Plugin architecture

MatterLeast native plugins use a deliberately narrow ABI boundary inspired by Psi's host/accessor model.

## Core rule

**No MatterLeast core type is part of the plugin ABI.**

Headers under `plugins/api/` may depend on Qt ABI types, but must not include anything from `sources/`. In particular, plugins must never receive `Backend`, `BackendChannel`, `Storage`, `ChatArea`, `PostWidget`, `NavigationUiController`, or other internal objects.

The boundary has two directions:

- **host/accessor pairs** expose a small service from MatterLeast to plugins;
- **extension interfaces** expose a plugin capability that MatterLeast may call.

The core implements adapters between these stable interfaces and the current internal architecture.

## Standalone SDK

The plugin API is an installable CMake package, not a requirement to build inside the MatterLeast source tree. Its API version is independent from the MatterLeast application version.

Install `matterleast-dev` (DEB), `matterleast-devel` (RPM), or the `Development`
component from a source build. The native SDK is header-only and can be installed
without the application; running a plugin still requires a compatible MatterLeast,
Qt major/minor and compiler ABI. The SDK depends on the matching Qt base development
package, not on Calls or MatterLeast core.

An external plugin project uses:

```cmake
find_package(MatterLeastPluginApi 1.0 CONFIG REQUIRED)

target_link_libraries(my-plugin
    PRIVATE
        MatterLeast::PluginApi
)
```

Installed public headers live under `matterleast/plugin/`, for example:

```cpp
#include <matterleast/plugin/PluginInterface.h>
#include <matterleast/plugin/ConversationAccessor.h>
#include <matterleast/plugin/ConversationMenuInterface.h>
```

The installed package exports only the stable API target and its Qt Core dependency.
`MatterLeastPluginApi_PLUGIN_INSTALL_DIR` gives the relative GNUInstallDirs plugin
installation location; use the same installation prefix as the application. It exports no MatterLeast core target or include directory.

CI contains a separate external smoke project that first installs the SDK to a clean prefix and then performs a new CMake configure/build using only `find_package(MatterLeastPluginApi ...)`. This guards against accidentally making plugin builds depend on the MatterLeast source tree.

## Lifecycle

Every native plugin implements `PluginInterface/1.0` and is a Qt plugin loaded by `QPluginLoader`.

1. Metadata is inspected without instantiating the plugin.
2. The library is loaded and cast to `PluginInterface`.
3. Every accessor interface implemented by the plugin receives its corresponding host interface.
4. Only after host injection does MatterLeast call `enable()`.
5. On shutdown/unload, `disable()` is called before the library is unloaded.

`PluginHost` explicitly allows unloading instead of relying on Qt's default `PreventUnloadHint`, and `PluginManager` shuts plugins down while `Backend` is still alive. A plugin may therefore use injected hosts during `disable()` without observing partially destroyed core state.

A plugin may implement only the capabilities it needs. It does not receive a general `PluginContext` or a pointer to the application/core.

## ABI versioning

Each capability has its own IID and version, for example:

- `io.github.Ri0n.MatterLeast.Plugin/1.0`
- `io.github.Ri0n.MatterLeast.ConversationAccessor/1.0`
- `io.github.Ri0n.MatterLeast.ConversationAccessingHost/1.0`
- `io.github.Ri0n.MatterLeast.ConversationMenu/1.0`

Do not mutate an incompatible published interface in place. Introduce a new IID/version and let the core support old and new versions in parallel while compatibility is required.

The CMake package currently reports plugin API version `1.0.0`. This is deliberately not the same version namespace as the MatterLeast application release.

The ABI guarantee is intentionally scoped to these interfaces and the compatible Qt/toolchain ABI used to build the plugin. It is not an ABI guarantee for MatterLeast internals.

## Metadata

Plugins use `Q_PLUGIN_METADATA` and currently require these fields in the metadata object:

```json
{
  "id": "org.example.plugin",
  "name": "Example plugin",
  "version": "1.0.0"
}
```

`id` must be globally stable. Duplicate IDs are rejected.

## Discovery

Native plugins are discovered in:

1. **Windows/macOS bundles:** `<application directory>/plugins`
2. **Installed Linux:** `<install libdir>/matterleast/plugins` (Debian/Ubuntu: `/usr/lib/<multiarch-triplet>/matterleast/plugins`; Fedora: `/usr/lib64/matterleast/plugins`)
3. **Uninstalled Linux developer builds only:** `<build executable directory>/plugins`
4. the platform `QStandardPaths::AppDataLocation/plugins` directory

The Linux system directory is determined from CMake's `GNUInstallDirs` and resolved **relative to the executable** at runtime, so an AppImage or a nonstandard installation prefix remains relocatable. The build-directory exception checks the executable's actual build output directory (including a multi-config `Debug`/`Release` directory) against the CMake-generated location; installed Linux builds never advertise or scan `/usr/bin/plugins`. The plugin search path list in **Settings → Plugins** comes from this same runtime policy.

Native Linux plugins install as `seasonal-snow.so` (without the usual library prefix). The SDK package is installed under `<install libdir>/cmake/MatterLeastPluginApi` rather than `/usr/lib/cmake`.

Corporate signed-only builds may instead set
`-DMATTERLEAST_PLUGIN_VERIFY_KEY_FILE=/path/to/company-public.pem`.
This embeds the RSA PKCS#1 v1.5 / SHA-256 verification PUBLIC key, and every native MatterLeast plugin must
have a valid adjacent `<binary>.sig` file. The signature is verified before
Qt plugin code is loaded. This also permits independently packaged corporate
plugins signed by the same trusted key. An external private key can be passed
to the trusted package build through `MATTERLEAST_PLUGIN_SIGNING_KEY_FILE`
to sign the bundled seasonal plugin after linking. Never bundle that private
key with MatterLeast. Signed plugins still execute unsandboxed.

Native plugins execute in-process and are **not sandboxed**. Plugin
metadata is not a signature or provenance verification. A plugin enable
checkbox is not a security boundary.

Corporate builds can enforce `-DMATTERLEAST_ENABLE_NATIVE_PLUGINS=OFF`,
disabling the entire native plugin manager. Normal builds can disable plugin
loading per launch with `--disable-native-plugins` or the environment variable
`MATTERLEAST_DISABLE_NATIVE_PLUGINS=1`. These user-controlled runtime options
are not suitable as an enterprise-enforced policy. This protects against native
MatterLeast plugins; it does not disable unrelated Qt plugins and dependencies. A permissions UI, enable/disable persistence and plugin distribution are separate layers and must not weaken the ABI boundary described here.

## Conversation capability

The first dogfood capability is the conversation/thread header menu.

`ConversationAccessor` gives a plugin a `ConversationAccessingHost`, currently providing stable operations for:

- conversation display name;
- compact Mattermost reference (`@user` / `~channel` where available);
- opening a conversation/thread;
- opening it in a new tab.

`ConversationMenuInterface` lets a plugin contribute menu actions. It returns `QVariantHash` descriptors instead of application `QAction` objects or a custom ABI struct. This keeps ownership inside MatterLeast and lets optional action properties evolve by adding keys without changing the C++ interface layout.

Supported action descriptor keys are documented in `plugins/api/ConversationMenuInterface.h`.

MatterLeast creates proxy `QAction`s and resolves the plugin object again when an action is triggered. UI objects therefore never cross the plugin boundary and stale actions cannot retain a raw plugin interface pointer after unload.

## Declarative plugin settings

An optional `PluginSettingsInterface/1.0` extension lets a plugin publish
`QVariantHash` setting descriptors, without depending on `SettingsWindow`,
`MLOptions`, or other core types. Each descriptor declares a stable `key`,
translated `title`, `type` (`integer` or `boolean`) and typed `default`.
Integer settings also declare `minimum`, `maximum`, and optional
`step`/`suffix`. An optional `description` appears beneath the control.

The settings panel is generated by MatterLeast under **Settings → Plugins**.
Select an enabled plugin to view its controls. A plugin without this interface
has no settings panel, and a disabled plugin must be enabled before editing
its settings. UI changes apply immediately through `setSettingValue()` and
are persisted under `plugins/<plugin-id>/settings/<key>` only after the
plugin accepts the value. The manager validates types and numeric bounds,
then replays persisted settings after accessor injection but **before**
`enable()` and window-overlay attachment. Native `QSettings` backends can
return INI integers and booleans as strings, so stored values are normalized
to their descriptor type before validation. Invalid old settings fall back
to the plugin default.

The settings capability has its own IID and can be adopted without changing
the existing `PluginInterface/1.0` lifecycle ABI. Plugin code owns behavior;
only the host owns persistence, configuration widgets and loaded-plugin
lifetimes.

## Main-window overlay capability

`MainWindowOverlayInterface/1.0` allows an enabled native plugin to
attach a presentation-only overlay to the main window without exposing a
MatterLeast implementation type across the plugin ABI. The host passes
only a Qt `QWidget*` for the single persistent application window, after
its construction. Account connections and View switches never attach
another overlay or change its host; even the disconnected Servers page
uses the same window. A plugin
must clean up its child widgets and event filters in `disable()` before
unload. A re-enabled plugin is attached again.

The bundled [Seasonal Snow](seasonal-snow.md) plugin exercises this
capability with a click-through, low-density holiday animation.

## Ownership

- `PluginManager` owns loaded `PluginHost` instances.
- `PluginHost` owns the `QPluginLoader` lifecycle for one plugin.
- host adapters translate plugin API calls into current core services.
- `ChatArea` owns only the generated proxy actions placed in its menu.

Do not move core implementation logic into `plugins/api/`. That directory is the stable SDK boundary, not a shared internal helper library.

## Internal runtime / desktop adapter boundary

`PluginManager.cpp` owns native plugin discovery, trust, settings, Calls, semantic menu descriptors and invocation by plugin/action ID. The Widgets-only `PluginManagerDesktop.cpp` creates proxy QActions and attaches enabled overlays to the single desktop window, observing plugin activation for re-enable. The runtime does not include QAction, QWidget or the overlay interface. The desktop method declarations remain a transitional internal API; the final target split must exclude the desktop translation unit from headless builds. Public plugin headers and IIDs are unchanged. Action callbacks still resolve the current enabled plugin instead of retaining a native plugin pointer.

Managed network sessions are retired on reset. The plugin manager subscribes to AccountManager registration and retirement and does not require Backend to recreate plugin connections during its own teardown.

Settings layout policy: keep PluginSettingsInterface/1.0 descriptors frontend-neutral. If richer layouts become necessary, add an optional declarative tree referring to stable setting keys, without executable code or frontend-specific coordinates. Do not introduce a new interface until a real consumer needs it. QWidget overlays are a desktop-only capability; nonvisual plugins should not require QtWidgets.

## Window visibility host

`WindowVisibilityAccessor/1.0` receives an optional `WindowVisibilityAccessingHost/1.0` before enable, like other accessors. The desktop composition root installs the host; headless/mobile runtimes inject null. Observe a Qt widget's top-level window with a QObject lifetime context. The host delivers the initial state synchronously and subsequent changes directly on the GUI thread. Destroy the context (or disconnect the returned connection) in disable before unloading plugin code. The host does not transfer ownership of windows or expose core implementation types.

One core desktop `WindowVisibilityMonitor` per top-level widget follows its current QWindow handle and coalesces Qt show/hide/state/expose events, without polling. Hidden/minimized and compositor-reported non-exposed windows can suspend presentation work. Unknown must fail open; inactivity or partial overlap is not sufficient. Native X11/Win32 coverage can be added behind the monitor without another SDK change. Qt exposure is platform-dependent; compositor-level full occlusion is not guaranteed on all configurations.

The monitor ignores redundant Expose events when the native exposure state has not changed, and logs transitions only with `QT_LOGGING_RULES=matterleast.window.visibility.debug=true`. KWin does not necessarily suspend a window merely because it is covered (KDE bug 492924); do not substitute focus loss for proven full occlusion. Native compositor support and CPU regression measurements are pending.

The unreleased window visibility interface also exposes optional one-shot frame permission (observeFrames/requestFrame). The desktop implementation currently enables it only on Wayland; it coalesces native QWindow requests and handles its own QWindow UpdateRequest without invoking QWidgetWindow's default full-window repaint. Clients invalidate their dirty region themselves. The permission is a scheduling hint, not evidence of occlusion. Never use a periodic retry while waiting; reset the pending client state on hide/suspend and resume on visibility. Real compositor acceptance is pending.
