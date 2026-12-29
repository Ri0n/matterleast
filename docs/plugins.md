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
- `io.github.Ri0n.MatterLeast.HeaderMenu/1.0`
- `io.github.Ri0n.MatterLeast.ProfileAvatarOverlay/1.0`

Do not mutate an incompatible published interface in place. Introduce a new IID/version and let the core support old and new versions in parallel while compatibility is required.

The CMake package currently reports plugin API version `1.5.0`. This is deliberately not the same version namespace as the MatterLeast application release.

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

1. **Windows:** `<application directory>/plugins`. **macOS app bundles:** `Contents/PlugIns/matterleast` (unbundled developer/test executables retain the adjacent directory).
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

`HeaderMenuInterface/1.0` (SDK 1.1) is the desktop header-menu extension
for the sidebar hamburger, chat and thread menus. The plugin supplies
`QVariantHash` action descriptors, not QActions, and receives the same
semantic context at query and invocation. The sidebar is application-wide
and needs no connection. Chat/thread contexts contain the owning account,
conversation, team and thread root IDs, even in another account's docked,
tabbed or detached chat. The old `ConversationMenuInterface/1.0` and its IID
remain in the SDK; it is not mounted by the current header menus because
its context was limited to the selected account. New plugins should use
the account-aware extension. The existing Calls header button retains its
separate availability/connection policy.

Supported context and descriptor keys are documented in
`plugins/api/HeaderMenuInterface.h`. The desktop adapter queries enabled
plugins before each menu popup, removes only the previous proxy actions
and inserts the current action group. Invocation resolves the enabled
plugin by ID and rechecks that the action is still available and enabled.
Neither menu ownership nor plugin method pointers cross the boundary.
Since SDK 1.3, optional `submenu` descriptors group the plugin's leaf
actions by ID and translated title. An exclusive group uses native
mutually-exclusive checkable actions. The host owns and destroys each
submenu and its action group, and still revalidates each leaf before
invocation. Older flat descriptors remain valid; the IID is unchanged.
The semantic API is QtCore-only; native graphical plugins and their
header presentation remain desktop-only.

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
lifetimes. The optional `PluginSettingsAccessor/1.0` (SDK 1.3) permits
UI actions to request a batch of changes to the owning plugin's declared
settings. The scoped host validates every value before applying them,
rolls back already-applied settings if the plugin rejects a value, and
persists values only after the batch is accepted. It is supplied before
enable, usable only while enabled, and detached before unload. Plugin
setters must not call this writeback host recursively.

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

## Profile avatar overlay

`ProfileAvatarOverlayInterface/1.0` is a separate optional desktop capability
for decorating the user's own sidebar avatar. The host provides the stable
avatar as a `QWidget*`, with the sidebar header as its parent. A plugin may
create a sibling decoration within the header's existing bounds, but must
not alter the avatar, its layout, or its profile/presence interactions.
Interactive decorations must restrict hit testing to their visible shape.
Since SDK 1.2, a decoration that extends to the right of the avatar can
request space using the `ProfileAvatarRightOverhangProperty` dynamic
property on the avatar. Its `QVariantMap` contains plugin IDs and requested
right overhangs in logical pixels. The host adds the largest non-negative
request (bounded by the avatar width) to the profile text layout's existing
left margin. Each plugin updates or removes only its own entry when its
decoration moves, hides or is destroyed. No permanent gap or direct plugin
layout manipulation is needed; the existing interface IID is unchanged.
The host disables the avatar when no profile is available and reattaches
newly enabled plugins to the existing avatar. Plugins must clean up their
own widgets and event filters before unload, including when the anchor is
replaced or destroyed. No MatterLeast internal widget type is exposed.

The Seasonal Snow plugin uses this capability for its clickable Santa hat.

## Ownership

- `PluginManager` owns loaded `PluginHost` instances.
- `PluginHost` owns the `QPluginLoader` lifecycle for one plugin.
- host adapters translate plugin API calls into current core services.
- The desktop menus own only generated proxy actions; the plugin owns behavior.

Do not move core implementation logic into `plugins/api/`. That directory is the stable SDK boundary, not a shared internal helper library.

## Internal runtime / desktop adapter boundary

`PluginManager.cpp` owns native plugin discovery, trust, settings, Calls, semantic menu descriptors and invocation by plugin/action ID. The Widgets-only `PluginManagerDesktop.cpp` creates proxy QActions and attaches enabled overlays to the desktop window and own-profile avatar, observing plugin activation for re-enable. The runtime does not include QAction, QWidget or the overlay interface. The desktop translation unit is excluded from headless builds. The older public plugin headers and IIDs remain unchanged. Action callbacks still resolve the current enabled plugin instead of retaining a native plugin pointer.

When a local Calls provider is available, the plugin manager asks each
authenticated Backend to probe `plugins/com.mattermost.calls/config`.
The desktop DM and GM headers share the per-session result and show the start
button only after a recognizable configuration arrives. A transient transport
or server error allows another check on activation or realtime recovery.
Keep the active call's hang-up action accessible independently of the probe.
The probe never retains ICE credentials. CallsSession retrieves fresh settings
when joining.

Managed network sessions are retired on reset. The plugin manager subscribes to AccountManager registration and retirement and does not require Backend to recreate plugin connections during its own teardown.

Settings layout policy: keep PluginSettingsInterface/1.0 descriptors frontend-neutral. If richer layouts become necessary, add an optional declarative tree referring to stable setting keys, without executable code or frontend-specific coordinates. Do not introduce a new interface until a real consumer needs it. QWidget overlays are a desktop-only capability; nonvisual plugins should not require QtWidgets.

## Window visibility host

`WindowVisibilityAccessor/1.0` receives an optional `WindowVisibilityAccessingHost/1.0` before enable, like other accessors. The desktop composition root installs the host; headless/mobile runtimes inject null. Observe a Qt widget's top-level window with a QObject lifetime context. The host delivers the initial state synchronously and subsequent changes directly on the GUI thread. Destroy the context (or disconnect the returned connection) in disable before unloading plugin code. The host does not transfer ownership of windows or expose core implementation types.

One core desktop `WindowVisibilityMonitor` per top-level widget follows its current QWindow handle and coalesces Qt show/hide/state/expose events, without polling. Hidden/minimized and compositor-reported non-exposed windows can suspend presentation work. Unknown must fail open; inactivity or partial overlap is not sufficient. Native X11/Win32 coverage can be added behind the monitor without another SDK change. Qt exposure is platform-dependent; compositor-level full occlusion is not guaranteed on all configurations.

The monitor ignores redundant Expose events when the native exposure state has not changed, and logs transitions only with `QT_LOGGING_RULES=matterleast.window.visibility.debug=true`. KWin does not necessarily suspend a window merely because it is covered (KDE bug 492924). Pause only when Qt or the platform reports Hidden or Occluded.

## Account cache (SDK 1.5)

Implement `AccountCacheAccessor/1.0` and declare it in `Q_INTERFACES` to receive
a borrowed `AccountCacheHost*`. Call it on the application thread after
enable succeeds. Release the pointer when the host clears it on disable.
Use the account ID from the action context. The host supplies the plugin ID
from metadata. Only a connected, verified account can be accessed.

```cpp
const auto previous = cache->read(accountId);
if (previous.value("version").toInt() == 1)
    restoreLabels(previous.value("labels").toObject());
cache->replace(accountId, {{"version", 1}, {"labels", labels}});
```

Each plugin owns one JSON object per account, including its schema version
and any expiration policy. Empty reads mean unavailable or missing. An empty
replacement deletes the entry. A successful replacement updates memory and
schedules the normal sidebar save. A rejected write leaves the old value
intact. Limits are 128 KiB of compact JSON per plugin and 512 KiB combined
per account. Plugin disable preserves the cache for later reactivation.

Use only disposable, non-secret data. The sidebar file is owner-only and
unencrypted. Never store tokens, credentials, or authorization decisions.
A cache miss is normal after cleanup, logout, a changed identity, or when
the core snapshot needs the space. There is no synchronous disk access or
durability guarantee.

## Directory provider (SDK 1.4)

Windows and Linux desktops use a single enabled DirectoryProviderInterface/2.0
implementation. Ambiguous providers disable lookup. An empty request checks
the session identity. Subsequent requests carry only the verified domain,
an escaped user filter, query flags and an optional exact work email filter.
The provider receives no Backend, server URL, Mattermost token or password.
The receiver is a disposable QObject. Invoke its complete(QVariantMap) once on
the application thread and drop the response if the receiver has gone away.
The account service validates the returned domain, result count, login names
and email match before caching anything. A provider change invalidates queued
work and cached profiles. Both bundled providers serialize native lookups on a
private pool, drain it and remove queued callbacks before unloading.

For desktop first login, localIdentity(QObject*) returns only domain and
login through complete(QVariantMap), or an empty result. WinLDAP uses the
Windows session and OpenLDAP checks the default Kerberos cache for a valid
TGT. Neither binds LDAP nor exports credentials for this operation. Rebuild
older directory modules against the new IID. The host discards responses
after provider replacement or form disposal. Browser SSO stays in the host
and works without a directory provider.
