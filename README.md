![Build status](https://github.com/Ri0n/matterleast/actions/workflows/build.yaml/badge.svg?branch=master)

# MatterLeast

MatterLeast is a native Qt client for Mattermost on desktop and Android. Support for iPhone and iPad is experimental.

This repository is a maintained fork of [turok-m-a/mattermost-qt](https://github.com/turok-m-a/mattermost-qt), originally created by nuclear868. The application, executable and package are named `matterleast`. The Debian package explicitly conflicts with the old `mattermost-qt` package.

## Screenshots

### Desktop

<p align="center">
  <img src="docs/screenshots/desktop.png" alt="MatterLeast desktop with channels, message bubbles and an open thread" width="100%">
</p>

### Android

<p align="center">
  <img src="docs/screenshots/android-channels.png" alt="Android channel list" width="30%">
  <img src="docs/screenshots/android-chat.png" alt="Android conversation with image attachments" width="30%">
  <img src="docs/screenshots/android-activity.png" alt="Android Activity view" width="30%">
</p>

## Download and install

- **[Stable releases](https://github.com/Ri0n/matterleast/releases/latest)** — Windows x64 installer and portable ZIP, macOS DMG (Apple Silicon and Intel), Linux AppImage (x86-64), native Ubuntu/Debian DEBs and Fedora RPMs, and Android ARM64 APKs.
- **[F-Droid (Android)](https://matterleast.rion4ik.workers.dev/fdroid/repo/)** — add the official MatterLeast repository to F-Droid for stable Android updates. Open the repository page or scan this QR code:

  <a href="https://matterleast.rion4ik.workers.dev/fdroid/repo/"><img src="https://matterleast.rion4ik.workers.dev/fdroid/repo/index.png" alt="Scan to add MatterLeast to F-Droid" width="200"></a>

- **iPhone and iPad (experimental, iOS/iPadOS 18+)** — [Install the unsigned IPA from Linux and renew the signature](docs/ios/install-from-linux.md) with a free Apple Account. The signing profile lasts seven days.
- **[Nightly builds](https://github.com/Ri0n/matterleast/releases/tag/updates-nightly)** — rolling development builds for testing the latest changes.
- **Ubuntu PPA:** [ppa:rion4ik/matterleast](https://launchpad.net/~rion4ik/+archive/ubuntu/matterleast), for Ubuntu 22.04, 24.04, 26.04 and 26.10 (amd64 and arm64; see the archive for published versions).

To install from the PPA:

```bash
sudo add-apt-repository ppa:rion4ik/matterleast
sudo apt update
sudo apt install matterleast
```

Subsequent versions can be installed through the normal system package update mechanism. See the [PPA documentation](packaging/ppa/README.md) for availability and architecture-specific notes.

On Android, use the standard APK unless your deployment requires the separate additional-CA build. Corporate deployments can also build their own APK with an explicit set of trusted CA certificates.

### macOS installation

Download the DMG for your Mac: `arm64` for Apple Silicon or `x86_64` for Intel.
Open it and drag MatterLeast into Applications. The public builds use ad-hoc
code signing and are **not notarized** by Apple. macOS may decline to launch
them under its normal Gatekeeper policy. Verify the download is from the
official project release; see [Apple's guidance on opening apps safely](https://support.apple.com/en-us/102445)
and respect any managed-device policy. To enable in-app updates, keep the name
`MatterLeast.app` and install in a writable folder such as `~/Applications`.
Use **Help → Check for updates** and choose **Update and restart** when ready.
A read-only installation can still be updated manually from a new DMG.

## Why MatterLeast?

MatterLeast is an alternative to the Electron-based Mattermost desktop client, with a native Qt Widgets interface on desktop and a touch-oriented Qt Quick interface on Android and iOS. Both frontends share the same application core. The project focuses on low resource usage, responsive navigation, conventional desktop behavior and a familiar mobile chat experience.

## Highlights

### Messaging and collaboration

- Public and private channels, direct and group messages, mentions, quoted replies, forwarding, pinned and saved posts.
- Markdown, syntax-highlighted code blocks, classic and bubble-style conversations, light/dark themes, custom backgrounds, emoji and reactions with frequently used emoji shortcuts.
- File attachments, image grids and media gallery, audio/video playback and voice messages.
- Drafts, scheduled messages, reminders and message priorities; delivery indicators and read receipts when the corresponding server extensions are available.
- Message search, saved search queries and recent mentions.
- Desktop aliases for channels, direct and group chats, and threads. Set a private name in the channel or thread settings. Enable aliases and choose where they appear under **Settings → Appearance → General → Aliases**.
- Thread navigation with follow/unfollow, independent reading positions and desktop tabs, docked panes or separate windows.
- Voice and video calls through Mattermost Calls on Android and on Linux with the [optional GStreamer Calls provider](plugins/calls-gstreamer/README.md). Camera availability depends on server configuration and media capabilities.

### Accounts and navigation

- Multiple Mattermost accounts, simultaneous or separate workspaces, multiple teams, and account-aware conversation navigation.
- Mattermost-compatible sidebar categories, Favorites, custom sorting, drag-and-drop organization, mute state and channel filtering.
- Activity tab with unread messages, followed threads, mentions, counters and bulk mark-as-read; Personal, Saved, Drafts and Recent Mentions destinations.
- User and channel discovery, presence and custom status, profile dialogs, and user-group management.
- Desktop tray and notifications; Android notifications and call presentation with platform-specific behavior.

### Resource usage and extensibility

- Incremental channel, user, avatar and membership loading instead of downloading the entire server directory at startup.
- Sparse, virtualized channel and thread histories with bounded materialization and stable scroll anchoring.
- WebSocket reconnect/resume, local encrypted message cache and drafts, and platform credential storage.
- Native desktop plugin SDK and optional integrations; corporate builds can enforce signed native plugins.

MatterLeast is under active development. Feature availability varies by platform, server version and installed plugins. Sharing or viewing shared screens during Calls is not yet implemented. The Linux Calls provider is a separate optional build, not a feature guaranteed in every desktop package. Android does not load arbitrary native desktop plugins.

## Platforms and CI

MatterLeast uses C++17 and CMake 3.16 or newer. The desktop frontend supports Qt 5 and Qt 6; Android uses Qt Quick with Qt 6.8 or newer.

Regular [CI](https://github.com/Ri0n/matterleast/actions/workflows/build.yaml) covers:

| Platform | Qt |
| --- | --- |
| Ubuntu 22.04 | 5.15.3 |
| Ubuntu 24.04 | 6.4.2 |
| Debian 13 | 6.8.2 |
| Windows 2025 (MSVC) | 6.12.0 |
| macOS 15 (Apple Silicon) | 6.12.1 |
| Headless models and runtime | Qt 5 / Qt 6 |
| Android ARM64 and Quick frontend smoke tests | 6.12.0 |

The [Android workflow](https://github.com/Ri0n/matterleast/actions/workflows/android-debug.yml) builds the signed APK independently. The optional [Linux Calls workflow](https://github.com/Ri0n/matterleast/actions/workflows/calls-gstreamer.yml) exercises the native GStreamer provider.

The [Packages workflow](https://github.com/Ri0n/matterleast/actions/workflows/packages.yml) additionally builds and verifies release/nightly artifacts:

| Package | Target |
| --- | --- |
| DEB | Ubuntu 22.04, 24.04, 26.04 and Debian 13 |
| DEB (stable releases only) | Ubuntu 26.10 |
| RPM | Fedora 44 |
| AppImage | Ubuntu 24.04 baseline, bundled Qt 6.11.2 |
| NSIS installer and portable ZIP | Windows x64, Qt 6.12.0 |
| DMG | macOS 14.4+, ARM64 and x86-64, Qt 6.12.1 |
| Signed APK | Android ARM64, Qt 6.12.0 |

Native DEB and RPM packages use the distribution's Qt. Debug-symbol and plugin SDK packages are available separately where provided by the packaging workflow.

Unit tests are run in CI. Compiler warnings can be promoted to errors with `-DWARNINGS_AS_ERRORS=ON`.

## Build requirements

The desktop client requires Qt Core, GUI, Widgets, Network, SQL, WebSockets and SVG, plus a compatible QCA library and QtKeychain (unless explicitly disabled). Qt Multimedia enables media playback and voice recording. Qt DBus is optional on Linux and enables freedesktop notifications. Hunspell enables spell checking on supported Linux builds.

Qt 6 is preferred by default. Select Qt 5 with `-DQT_6=OFF`.

### Ubuntu / Debian

For Qt 6 (including media support, the SQLite driver and the system crypto/keychain libraries):

```bash
sudo apt install build-essential cmake git pkg-config qt6-base-dev qt6-tools-dev qt6-svg-dev qt6-websockets-dev qt6-multimedia-dev libqt6sql6-sqlite qtkeychain-qt6-dev libqca-qt6-dev libqca-qt6-plugins libxss-dev libwayland-dev libhunspell-dev
```

For Qt 5:

```bash
sudo apt install build-essential cmake git pkg-config qtbase5-dev qttools5-dev libqt5svg5-dev libqt5websockets5-dev qtmultimedia5-dev libqt5sql5-sqlite qtkeychain-qt5-dev libqca-qt5-2-dev libqca-qt5-2-plugins libxss-dev libwayland-dev libhunspell-dev
```

For desktop-wide activity detection on Linux, keep `libxss-dev` (native X11) and `libwayland-dev` (Wayland client and scanner) installed when configuring CMake. Without these optional dependencies, automatic presence can be limited to input inside MatterLeast; CMake emits a warning. Qt D-Bus enables the Mutter idle-monitor fallback. On Fedora, the corresponding development packages are `libXScrnSaver-devel` and `wayland-devel`.

Enable multimedia with `-DBUILD_MULTIMEDIA=ON`. For the optional Linux Calls module, see its [build and packaging instructions](plugins/calls-gstreamer/README.md). It requires GStreamer 1.24 or newer and is not part of the default build.

See [configure-deb.sh](.github/scripts/configure-deb.sh) for Debian and Ubuntu dependencies, [desktop.yml](.github/workflows/desktop.yml) for shared desktop builds and [packages.yml](.github/workflows/packages.yml) for the distribution targets.

## Build instructions

It is recommended to use an out-of-tree build:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

All builds include the Russian Trusted CA bundle by default. This extends
Matterleast's application-wide Qt TLS trust (not the operating system trust
store); the added CAs can authenticate any hostname for which they issue a
valid certificate. To build without this additional trust, configure with
`-DMATTERLEAST_BUNDLE_RU_CA=OFF`.

For deployments using other private certificate authorities, embed additional public
CA certificates (PEM or DER) at build time:

```bash
cmake -S . -B build \
  "-DMATTERLEAST_EXTRA_CA_CERTIFICATES=/path/root.pem;/path/other.der"
```

The list is optional and augments Qt Network's trust store on Desktop and Android.
See [the transport documentation](docs/network-transport.md#bundled-trust-anchors-for-private-deployments)
for scope and security details.

To force a Qt 5 build:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DQT_6=OFF
cmake --build build --parallel
```

Tests can be enabled explicitly with:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### macOS

Install the native Qt 6 desktop SDK (including WebSockets and Multimedia),
Xcode command-line tools, CMake, Ninja and OpenSSL 3. Configure with
`-DMATTERLEAST_USE_KEYCHAIN=ON -DMATTERLEAST_BUNDLED_QCA=ON -DBUILD_MULTIMEDIA=ON`.
The desktop target builds `MatterLeast.app`; CI instead imports the pinned,
prebuilt QCA SDK for the exact Qt version with `MATTERLEAST_QCA_SDK_ROOT`.
The workflow deploys Qt and QCA with a single shared OpenSSL runtime for both
QCA and QtNetwork, enables TLS 1.3, and creates a DMG. See the [maintainer workflow](docs/maintainer-workflow.md#macos-application-bundles)
for packaging and signing details.

### Windows

Windows is actively built in CI with Qt 6.12.0 and MSVC. A normal Qt/CMake build works with the same source tree; the packaging workflow additionally uses Qt deployment support and CPack/NSIS to produce a self-contained installer.

### Android

Use Qt for Android (Qt 6.8 or newer, with the Qt Quick, Quick Controls 2, SVG and Multimedia modules), a compatible Android SDK/NDK and JDK. Select an Android ARM64 Qt kit in Qt Creator; CMake selects the separate Quick frontend automatically for Android. The desktop Widgets build remains independent of QML/Quick. See the [Android workflow](.github/workflows/android-debug.yml) for the reproducible toolchain and signing configuration.

## Running

From the build directory, start:

```bash
./matterleast
```

A login dialog appears on first start. After successful login, the server
URL and username are saved in application settings. When built with
QtKeychain support, the session token is saved asynchronously in the platform
credential store (Windows Credential Manager, macOS Keychain, Linux Secret
Service/KWallet). The password itself is never saved.

By default, CMake requires the Qt5/Qt6 matching QtKeychain development
package and fails configuration if it cannot find it. It never silently
disables session persistence. Explicit `-DMATTERLEAST_USE_KEYCHAIN=ON`
allows building the pinned bundled library when the system package is absent
(including on Windows); explicit `-DMATTERLEAST_USE_KEYCHAIN=OFF` builds
without saved login sessions. The default case does not download QtKeychain.
Existing build directories retain their cached option: if a build previously
selected `OFF` automatically, reconfigure it with
`-DMATTERLEAST_USE_KEYCHAIN=ON` (in Qt Creator, change the option in the
project's CMake configuration). Official release packaging explicitly enables
keychain support.

For upgrades, the old plaintext settings token is read only to resume the
existing session. After a successful secure write it is cleared from
application settings. An unavailable or locked keyring never triggers a
plaintext fallback for new tokens. Existing settings copies, backups or
filesystem snapshots are not securely wiped by this migration.

For help with missing or locked Linux keyrings, including AppImage on XFCE,
see the [Frequently asked questions](docs/faq.md).

## Locked crypto dependencies

`dependencies.lock.json` is the single source of the QCA and QtKeychain
release tags, full Git commits and minimum system-library versions. The same
lock structure is used by Iris. To update a dependency, verify the upstream
release tag and its commit, change the lock, then run CI; do not duplicate pins
in CMake or GitHub Actions.

For local message encryption, MatterLeast supports system [QCA3 (Qt Cryptographic Architecture 3)](https://psi-im.github.io/qca/) 3.0.10+ or
QCA 2.3.4+ with its OpenSSL crypto provider. CMake selects the matching Qt
major version in this order: **installed QCA 3 → installed QCA 2 →
locked QCA 3**, downloaded only if no compatible system package exists. See `dependencies.lock.json` for the current pinned version and [QCA3 releases](https://github.com/psi-im/qca/releases) for SDKs.
The shared AES-256-GCM envelope is compatible across QCA 2 and QCA 3.

Windows and AppImage jobs explicitly request reproducible bundled QCA 3.
**Source-bundled QCA 3 is fully static**: both the QCA core and selected provider are
static libraries linked into the application, with the provider registered by
`Q_IMPORT_PLUGIN(qca_ossl)`. No QCA DLL, shared library or plugin file needs
to be deployed. Native DEB and RPM jobs instead use QCA 2 development files
and the matching dynamically loaded OpenSSL provider. For a forced bundled
build, use:

```sh
cmake -S . -B build -DMATTERLEAST_BUNDLED_QCA=ON
```

In bundled mode CMake downloads QCA 3 and statically links its OpenSSL
(`qca-ossl`) provider. Building that provider needs OpenSSL development
headers and libraries (`libssl-dev` on Debian/Ubuntu, `openssl-devel`
on Fedora); these packages are **not needed for MatterLeast builds using a
compatible system QCA and its prebuilt provider**. Native distro packages
depend on their QCA runtime library and dynamically loaded OpenSSL provider.
Corporate builds using `MATTERLEAST_PLUGIN_VERIFY_KEY_FILE` verify RSA
PKCS#1 v1.5 signatures over SHA-256 via the selected QCA 2/3 provider,
with no direct OpenSSL library dependency. Build-time `openssl` CLI is
required only when signing bundled native plugins. HTTPS uses QtNetwork's TLS backend,
not QCA::TLS. Runtime message encryption fails closed if the QCA provider
or platform keyring is unavailable.

For QtKeychain, matching system development files are preferred; when
explicitly enabled without them, CMake fetches the exact pinned version
(currently 0.17.0). This leaves supported Linux distributions free to use
their system QtKeychain implementation.

## Security considerations

Cached post payloads are encrypted at rest using QCA AES-256-GCM after
compression. Locally saved draft message text is also encrypted. SQLite
topology/index fields and non-message draft metadata remain plaintext.
A distinct random device encryption key is held in the platform keyring,
not derived from the Mattermost session token. When the keyring or QCA
AES-GCM provider is unavailable, local message persistence is disabled
rather than falling back to plaintext. Legacy plaintext post-cache data is
discarded; legacy draft JSON is migrated once the keyring can be unlocked.
Already-created backups or snapshots cannot be securely wiped. This is
**at-rest encryption**, not end-to-end encryption.

A corporate build can enforce signed-only native plugins by specifying its
RSA PUBLIC verification key as a PEM file:

```bash
cmake -S . -B build \
  -DMATTERLEAST_PLUGIN_VERIFY_KEY_FILE=/secure/build/company-public.pem
```

Such a build rejects unsigned or invalidly signed MatterLeast plugins before
loading their code. It still supports corporate plugins and signed bundled
plugins. The private signing key must never be stored in the application or
source repository. In a separately secured release environment, set
`MATTERLEAST_PLUGIN_SIGNING_KEY_FILE` to sign bundled plugins during the
build. Each native library receives a RSA/SHA-256 sidecar `<library>.sig`
covering its complete linked binary; do not modify the library after signing.

To sign externally built plugins with RSA/SHA-256:

```bash
openssl dgst -sha256 -sign company-private.pem \
  -out company-plugin.so.sig company-plugin.so
```

Alternatively, `-DMATTERLEAST_ENABLE_NATIVE_PLUGINS=OFF` disables all
MatterLeast native plugins, including built-in ones. Normal builds can also
disable MatterLeast native plugins at runtime with
`--disable-native-plugins` or `MATTERLEAST_DISABLE_NATIVE_PLUGINS=1`.
Runtime switches are user-controlled and not an administrator-enforced policy.
Plugin signing does not sandbox trusted plugins or cover unrelated Qt plugins.

## Contributing

Bug reports and pull requests are welcome. MatterLeast is maintained as a lightweight native Mattermost client for desktop and Android, so changes that improve compatibility, reliability, resource usage and usability are especially useful. See the [developer documentation](docs/README.md) for architecture and contribution guidance.
