# Maintainer workflow

This document contains repository-wide workflow rules that are useful to contributors and coding agents but are not architecture for any single subsystem.

## Pull requests and commits

- Development branches and ordinary PRs may contain multiple incremental commits. Preserve useful history while the work is in progress; there is no requirement to keep the PR itself at one commit.
- Mark intermediate commits with `[skip ci]` when that exact commit does not need a build/test run. Commits representing a state that needs validation must omit `[skip ci]` so CI runs normally.
- Merge ordinary code changes into `master` with squash merge. The resulting master commit must have a descriptive message that summarizes the implemented behavior and important rationale.
- Do not merge code changes before the required CI jobs are green for the code state being merged.
- If a change has meaningful manual-regression risk, keep it available for manual testing after CI rather than treating compilation alone as sufficient validation.

## CI and packaging

Run [Dead code audit](../tools/dead-code-audit/README.md) manually for a desktop Qt 6
reachability report. Review other platform builds before removing candidates.

The build workflow disables automatic Git maintenance during source checkout.
The version resolver removes its temporary bare repository on exit, so a
background commit-graph writer can race cleanup and fail the job.

Official Launchpad source packaging and protected publication are documented in
[the PPA guide](../packaging/ppa/README.md). This independent path keeps
release CPack assets unchanged and monitors Launchpad without holding a runner.

Native runtime packages recommend Qt-major-matched Adwaita style and Wayland integration (DEB also recommends the GTK platform theme). These are weak runtime dependencies, not SDK requirements or forced theme selection. AppImage remains independent of host Qt style plugins.

`build.yaml` and `packages.yml` call `desktop.yml` for Ubuntu, Debian and
Windows. The `package` input selects the distribution build. Both callers run
on packaging PRs, so the event type alone cannot select the build mode.
Keep Linux dependencies and CMake options in `.github/scripts/configure-deb.sh`.
The Windows package job consumes the install identity resolved by Packages.
PRs skip that identity and the distribution Windows job, while still testing
Linux packages and the Windows CI installer. The desktop workflow only needs
read access to the source and receives no signing secrets.

Commit/PR CI is primarily a compatibility gate, with these build/test targets:

- Ubuntu 22.04 with distribution Qt 5.15.3.
- Ubuntu 24.04 with distribution Qt 6.4.2.
- Debian 13 with distribution Qt 6.8.2 (also verifies one DEB and
  matching debug-symbol package). After packaging, the profile DM test also
  runs on a virtual KWin Wayland screen. CTest uses the offscreen plugin,
  so this check invokes the test binary directly to exercise focus return.
- Windows 2025 with Qt 6.12.1.
- Ubuntu-hosted osxcross with Qt 6.12.1 for both macOS DMG builds
  and Linux-side bundle checks.

Push and pull request runs skip the native Apple Silicon job, including pushes to
`master`. Dispatch CI manually for the native suite and Apple image audits.
Nightly and stable packages require both Linux cross-builds. Native macOS checks run only on manual dispatch.

Keep full multiplatform release packaging out of commit CI. The Debian 13
test-package job is the narrow exception because it catches package metadata
and split-symbol regressions before a release. Changes to SDK packaging also run
the Fedora RPM job on PRs, without invoking unrelated release builds.
Full release packaging lives
in `.github/workflows/packages.yml`, invoked manually or by Nightly and Release.

Linux package jobs that enable `BUILD_TESTING` explicitly install the
`openssl` command-line tool. The bundled CA test generates certificate
fixtures at CMake configure time; Qt TLS and the QCA OpenSSL backend alone
do not guarantee that the CLI is installed. This is a build/test dependency,
not a new runtime package requirement.

Stable and nightly builds publish amd64 terminal DEBs for Ubuntu 24.04,
Ubuntu 26.04 and Debian 13. Release passes `include_ubuntu_tui` to Packages
and requires both Ubuntu DEBs in the exact asset list before publication.
Manual stable Packages runs keep their default target set.

Keep terminal dependencies and CMake flags in `.github/scripts/tui.sh`.
CI and Packages use the same DEB build. Debian 13 release packaging uses
system QCA for the desktop, then installs `libssl-dev` for the terminal
client’s bundled QCA. Keep the CI terminal filename unversioned so it stays
outside the desktop installer test’s versioned package glob.

Normal releases start by creating `release/vX.Y[.Z]` at reviewed master HEAD.
This is a temporary publication request, not a maintenance branch. The release
workflow creates the immutable tag only after verifying package artifacts,
publishes the release and promotes the signed stable pointer. Only then does a
separate cleanup job delete the request branch, after confirming that its tag
and branch still name the original source and that source remains reachable from
master. A compare-and-delete Git push lease protects against concurrent branch
changes. Failed publications retain their branch for diagnosis; manual/tag-driven
releases and Android backfill requests are unaffected. Create a maintenance
branch from the immutable tag if backports are ever needed.

The packaging workflow owns release artifacts for Ubuntu 22.04, Ubuntu 24.04, Ubuntu 26.04, Fedora 44, a portable Linux AppImage, Windows and macOS DMGs (ARM64 and x86-64). Ubuntu 24.04 is packaged only with Qt 6. The release workflow must verify the complete expected artifact set before publishing a GitHub release.

Stable releases additionally build Ubuntu 26.10 (amd64, distribution Qt 6), including runtime, debug symbols and plugin SDK DEBs. Release explicitly enables `include_ubuntu_2610` in the reusable Packages workflow. Nightly, regular CI and manual Packages runs retain the existing targets. The non-LTS target uses the official `ubuntu:26.10` container on an Ubuntu 26.04 hosted runner and verifies the container OS version before building. It shares the existing Ubuntu DEB compilation, unit tests, dependency checks, package-layout and SDK audits. Publication requires all five 26.10 assets (runtime, symbols, SDK, Calls and Calls symbols); no separate packaging implementation.

The native x64 Windows CI and distribution jobs enable
`MATTERLEAST_COMPACT_MSVC_RUNTIME` for Release builds. Both standalone
helpers link the CRT statically. Stage the toolchain's redistributable
CRT DLLs in each version's bin directory so updates and rollback keep
the matching runtime. Refresh these DLLs with toolchain security updates.
This Widgets deployment omits Qt's optional software OpenGL and DirectX
shader compiler payloads. Revisit those exclusions when adding GPU paths.
The Windows job checks CRT imports and saves the application link map
separately from downloadable packages.

Windows NSIS packaging uses CPack components because the plugin SDK installs separate `Runtime` and `Development` components. CPack's NSIS generator overwrites `CPACK_NSIS_DEFINES` when component packaging is active, so project-owned installer VERSIONINFO must not be injected through that variable. Keep the VERSIONINFO directives in a preserved top-level NSIS template slot such as the project-supplied `CPACK_NSIS_BRANDING_TEXT_CODE`; the Windows package job verifies `ProductName`, `FileDescription`, `CompanyName`, `FileVersion` and `ProductVersion` on the resulting installer and should fail if this invariant regresses.

The native DEB packages deliberately use each distribution's Qt.
Every Debian-family release build additionally produces a matching
`matterleast-dbgsym` package from `RelWithDebInfo` binaries; runtime
ELFs retain `.gnu_debuglink` while symbol files live under
`/usr/lib/debug`. Release asset verification requires all matching
symbol packages. Native DEB/RPM runtime packages exclude the public plugin SDK;
separate `matterleast-dev` / `matterleast-devel` assets contain only the SDK.
Ordinary package CI audits the manifests without building a second package-based
smoke plugin. Full package jobs also compile the external smoke plugin against
an extracted SDK package, not a build-tree export. The separate `Installed
plugin SDK smoke test` workflow is manual-only: use it to diagnose dependency
installation in a clean Ubuntu container with an existing Ubuntu 24.04 DEB
artifact and the matching source ref. It is not a release or nightly gate;
package jobs already audit the SDK payload and compile the external plugin.
Native DEB release/nightly builds additionally enable the optional
`matterleast-calls-gstreamer` component on Ubuntu 24.04, 26.04, 26.10
(stable only) and Debian 13. Ubuntu 22.04 retains its normal packages:
its system GStreamer 1.20 is below the plugin's 1.24 minimum. Calls
depends on the exact matching application version; the core only suggests
the plugin. The common package audit checks the actual multiarch payload,
runtime dependency metadata and separation from the core. The Calls ELF is stripped using the same debug-symbol splitter, producing a
separate `matterleast-calls-gstreamer-dbgsym` package depending on the exact
matching Calls version. GitHub release and nightly asset validation
and nightly retention include these additional files. Launchpad source
packaging is a separate workflow and is not changed by this release job.
See [Debian debug symbols](debian-debug-symbols.md).
 The AppImage has a different role: it bundles the newest Qt version that is still supported on the AppImage build baseline. It is built and smoke-tested on Ubuntu 24.04/XCB, currently with Qt 6.11.2, so users affected by old distribution Qt/XInput bugs have a self-contained alternative without changing their system Qt. Keep the AppImage build host at Ubuntu 24.04 while that is the oldest supported AppImage target; AppImage does not make glibc backward-compatible.

The AppImage toolchain is downloaded by immutable GitHub release-asset IDs and checked against recorded SHA-256 digests. When updating linuxdeploy or linuxdeploy-plugin-qt, update the asset ID and digest together. The Qt deployment must include the XCB and Wayland platform plugins, SQLite driver and SVG image plugin. Qt 6.11 consolidated the Wayland QPA entry point into `libqwayland.so`; do not use the older `libqwayland-egl.so` / `libqwayland-generic.so` names from older linuxdeploy-plugin-qt documentation. MatterLeast only needs the SQLite Qt SQL driver; prune the other `libqsql*.so` plugins from the Qt deployment source before running linuxdeploy, because official Qt binaries also contain drivers whose external vendor libraries (for example Mimer SQL) are not part of the AppImage and must not become accidental runtime dependencies. The Ubuntu 24.04 smoke test intentionally forces XCB because the package also serves as the workaround path for old XInput behavior.

The Linux desktop package jobs enable `MATTERLEAST_BUILD_AD_OPENLDAP`.
The optional `matterleast-ad-openldap` DEB/RPM requires the matching client
and the distribution's SASL GSSAPI module. The DEB has separate debug symbols.
The AppImage ships the provider, OpenLDAP, MIT Kerberos, Cyrus SASL and its
GSSAPI module. AppRun selects the bundled mechanism while retaining the host
ticket cache, Kerberos configuration and LDAP trust settings. CI loads the
extracted plugin with an empty ticket cache and checks GSSAPI discovery and
library origins. A real LDAPS bind still requires a configured domain.

The AppImage explicitly deploys libsecret and the GLib family from the same
Ubuntu build baseline, because QtKeychain opens libsecret dynamically and
linuxdeploy cannot discover it from the executable's DT_NEEDED entries.
Mixing a newer host GObject with bundled older GLib caused an undefined
g_string_copy symbol on Arch. The host Secret Service is still accessed via
D-Bus; no keyring daemon or host KDE/Qt libraries are bundled for that purpose.
The package job checks the deployed SONAMEs and exercises the existing
SessionTokenStore test binary against the extracted image's libraries in
isolated Ubuntu and Arch Secret Service sessions. The probe is not shipped,
uses only synthetic credentials, and checks actual loader paths. Native
packages continue to use system libraries. Live CI verification is pending.

Linux desktop/AppStream metadata uses the reverse-DNS ID `io.github.Ri0n.MatterLeast` for the desktop file, icon and AppStream component. The AppStream developer ID is separately `io.github.ri0n`: developer IDs must contain only lowercase ASCII letters, digits and punctuation even when the corresponding GitHub login uses uppercase characters. Do not reintroduce screenshots that point at the pre-fork `nuclear868/mattermost-qt` repository; only add AppStream screenshots when the image is maintained at a stable MatterLeast-owned URL. Keep AppStream metadata valid under `appstreamcli` because linuxdeploy's AppImage plugin treats validator warnings as packaging failures.

Windows GUI-mode QtTest binaries can fail without forwarding assertion text to the CI console.
For `backend-multi-server-login-test`, `channel-post-source-live-sync-test`,
`post-drag-selection-test` and `post-reaction-interaction-test`,
CTest passes a QtTest file-output argument on Windows and preserves test order and exit status.
The workflow prints the first-run logs on failure. Do not rerun these fixtures just to obtain assertions.
For captured regression steps, pass an explicit `-o path,txt`, print that file, and propagate the
original test exit code. Exclude a test from the later CTest pass only when that captured step has
already executed it; capturing output must not turn a failure into a successful job.
Windows CI and packaging share the captured QtTest fixtures in `desktop.yml`.
Keep `thread-post-source-integration-test`, `post-author-grouping-test` and
`channel-member-invite-test` on the native Windows platform in both modes.
Running them through CTest selects `offscreen`, changes the widget environment
and can leave the Windows log without assertion text. Only the captured
`theme-icon-widgets-test` needs `offscreen`.
Linux CTest coverage remains unchanged.
For a hanging Windows integration test, sample the original process with a
noninvasive CDB attach before QtTest's watchdog expires. The thread-tabs step
logs entry into each QtTest function. Live log reads are best effort because
QtTest can hold an exclusive file handle. Continue to stack sampling if the
log is locked and read the complete log after process exit. Use
`-pvr` rather than `-pv` to avoid suspending the target, and local linker
symbols rather than the network symbol server. A slow debugger must not
leave the test suspended if CI terminates the debugger. Do not
rerun the test or change QtTest's own timeout. Preserve its exit status when
it exits; a separate bounded CI process deadline fails and terminates an
unresponsive process if the QtTest watchdog cannot do so.
Windows CI keeps linker PDBs for symbol resolution without changing Release
optimization flags.

The hidden-history loopback test measures bounded cursor requests, not wall-clock
performance. Resolve synthetic cursor IDs directly and observe a quiet interval
across event-loop polls, rather than calling qWait inside a QtTest retry predicate.
Its idle watchdog allows ten seconds on loaded CI workers; viewport checks and
the existing request-count limits remain unchanged.

### F-Droid distribution

The project-operated F-Droid repository publishes the latest stable signed
Android ARM64 APK from GitHub Releases. It does not rebuild or re-sign it.
`packaging/fdroid/metadata/` pins the release APK's public signing certificate.
The separate F-Droid index key is backed up by the maintainer and configured
as Actions secrets `FDROID_KEYSTORE_BASE64`, `FDROID_KEYSTORE_PASSWORD` and
`FDROID_KEY_PASSWORD` (alias `fdroid`). Never change the index key during
normal publication: its fingerprint identifies the repository to clients.

`.github/workflows/fdroid.yml` builds the signed indexes and QR-code page
with fdroidserver, verifies the package identity, version, checksum and index
signature, then deploys only metadata and graphics to Cloudflare Workers
Static Assets. It requires `CLOUDFLARE_ACCOUNT_ID` and
`CLOUDFLARE_API_TOKEN` with Workers Scripts write access to an account with
a configured workers.dev subdomain. The Worker forwards only canonical
versioned APK paths, follows GitHub's release-asset redirects and streams the
response, including range requests, without storing the APK. Older stable
APK paths remain usable from cached client indexes.

Relevant pull requests test the real index generation with a disposable key
and perform a Wrangler dry run without publication credentials. Changes
merged to master deploy automatically, and Release calls the same workflow
after verifying the uploaded assets. Publication can also be retried with
`gh workflow run fdroid.yml --ref master` without rebuilding the app. The
successful run summary contains the repository URL, fingerprint and QR-code
page. F-Droid publication is independent of stable update-pointer promotion
and release-branch cleanup. Nightly builds are excluded because their Android
versionCode is shared within a release series. The Android-only 3.7 bookmark
hotfix used 3007001. The startup fix uses 3007002 to update both previous builds.
Use NDK 30.0.16248370 for the official Qt 6.12 Android libraries. An older
libc++ can break Qt Multimedia loading before the Activity creates its view.
The signed APK must cold-start twice on the Android 15 emulator. The public
version and asset name remain unchanged. Official Android APKs disable
the optional self-installer at compile time. GitHub update pointers remain
available to older or explicitly enabled clients, and desktop self-update
is unchanged.

### macOS application bundles

Both macOS DMGs target macOS 14.4 with pinned Qt 6.12.1. CI and Packages
build both DMGs in a Linux osxcross container.
The toolkit builds the image and generates the CMake toolchain. MatterLeast
selects the locked Qt version, QCA SDK and deployment target and handles
bundle layout, signing and DMG verification in `.github/osxcross/`.
Manual CI uses one Apple Silicon runner to mount both images,
verify signatures and dependencies with Apple tooling, launch the relocated
ARM64 application, and run the native ARM64 unit and integration suite.
Only the two Linux-produced images are published. The native build is for
testing and does not replace either artifact.

The cross workflow `.github/workflows/macos-cross.yml` uses matching target
Qt and Linux host Qt tools, imports the released architecture-specific QCA SDK and shared
OpenSSL runtime, and saves a separate ccache per architecture before packaging. Linux host moc
needs an explicit target-framework search path: its macOS-only fallback for
CMake's framework -I arguments is not compiled into the Linux executable.
The cross deployment walks Mach-O load commands, stages Qt frameworks and
runtime plugins, thins binaries, rewrites rpaths and signs the relocated
bundle with rcodesign. The pinned rcodesign verifier reports an empty CMS
blob for an ad-hoc signature. Only its exact known report is accepted; a
disposable signed binary copy is mutated and must fail with a code digest
mismatch. Apple signature verification is available through manual CI.
Zapp creates the HFS+/UDIF image without a loop device or privileged container.

Standalone cross builds audit both images and smoke-test ARM64 by default.
The Intel image is structurally verified on Apple Silicon without executing
Intel code. For native Intel testing, dispatch `.github/workflows/macos.yml`
with architecture `x86_64`. No scheduled or release job requires a macOS host.

The native macOS job uses the same pinned, SHA-256-verified upstream universal ccache
binary as Psi's macOS profile. Do not install ccache via Homebrew: missing Intel
bottles can trigger source builds of LLVM, Rust and OpenSSL on a hosted runner.
Use existing Ninja when available, disable Homebrew auto-update and install-upgrade,
and use the architecture-specific Actions cache for ccache objects. Save compilation
results before tests and deployment so failures in later steps do not force a complete
rebuild. A Linux preflight checks the pinned QCA release tag/commit and
architecture-specific SDK SHA-256 digests before allocating a macOS runner.
The macOS job imports the exact QCA SDK from that release with
`MATTERLEAST_QCA_SDK_ROOT`, and rejects disagreement between the SDK and Qt
versions. The independent locked shared OpenSSL dependency archive supplies the
CLI for test fixture generation; no Homebrew OpenSSL is used.

The desktop target installs a `MatterLeast.app` bundle; the bundled native
plugin belongs under `Contents/PlugIns/matterleast`, separate from Qt's plugin
categories. QtKeychain uses the existing locked fallback configuration; the
prebuilt QCA core and `qca-ossl` provider use the same `libssl.3.dylib` and
`libcrypto.3.dylib` in `Contents/Frameworks` as QtNetwork. Only
`Contents/PlugIns/crypto/libqca-ossl.dylib` is needed; Cyrus SASL is omitted.
The shared translation and CA resources are embedded as on Windows. The application icon is rendered from the existing
`img/MatterLeast.svg` into an ICNS resource.

`scripts/package-macos.sh` stages the Runtime component and uses the matching
Qt SDK's macdeployqt to relocate frameworks and plugins and sign the result
ad hoc. Unused database drivers are excluded without permanently modifying the
Qt SDK. No Apple signing key, Apple account, notarization or system policy
modification is needed or performed. This signature checks bundle integrity;
it does not establish a trusted developer identity for Gatekeeper. Do not
advertise the bundle as notarized or as accepted by corporate execution policy.
Full Developer ID distribution and any corporate RSA detached plugin
signatures require a separate post-deployment signing design, since macdeployqt
modifies Mach-O contents.

`scripts/check-macos-bundle.py` audits bundle metadata, native Mach-O
architectures, deployment targets, signatures and absolute dependencies, then (unless invoked with --audit-only) runs a relocated copy
on the native runner, confirming that QtNetwork selects the pinned OpenSSL
runtime from the bundle (no dyld search-path overrides) and a real bundled
seasonal plugin loads before graceful shutdown. Unpackaged tests use the SDK
library/plugin directories; the local HTTPS/WSS CA test requires TLS 1.3 in
the macOS job. The manual native package job also mounts the final DMG read-only and
checks its app signature and Applications link. Manual CI checks both cross-built DMGs with the same
native audit through `scripts/audit-macos-dmg.sh`. Both stable and rolling nightly
assets are required by publication and participate in existing retention.
The cross-built clients use macos-arm64.json and macos-x86_64.json. The
desktop controller stages only beside a writable MatterLeast.app outside mounted
images and App Translocation. The installed prepare.sh mounts read-only, checks
the bundle metadata, architecture and ad-hoc signatures and copies with ditto.
After explicit restart, a standalone helper waits for the old PID, verifies
the staged signature again, and uses RENAME_SWAP on the same volume. A marker
after 15 seconds in the event loop or a normal quit acknowledges launch.
Early exit without that marker restores the prior bundle. On a 90-second
timeout the backup remains under .matterleast-* beside the installed app.
This prevents swapping underneath a potentially running process. Keychain
access after an ad-hoc-signed update and microphone access require real Mac
verification; the launch smoke is not a substitute for either.

## Windows widget theme compatibility

Qt 6 selects the `windowsvista` widget style on Windows 10. That style
repaints native controls with a light palette even when Qt correctly detects
the application's dark system color scheme. At startup MatterLeast selects
`Fusion` on Windows 10 only, while leaving the native `windows11` style
untouched on Windows 11. Keep this conditional: forcing a palette or the
Fusion style globally would regress Windows 11 and Linux desktop integration.

Windows 10 runtime verification requires switching **app mode** (not only the
taskbar/Windows mode) in Settings → Personalization → Colors while MatterLeast
is open. Check both directions, including login/settings dialogs and palette-
derived icons, without restarting the application. Windows CI runs on Windows
Server 2025 and cannot substitute for this manual Windows 10 check.

## Documentation

- Architectural decisions and hard-to-rediscover invariants belong in the repository, not only in chat history.
- Start from [README.md](README.md) and follow only the documentation path relevant to the task.
- Keep landing pages short and put details in focused child documents.
- Avoid duplicating the same rule across several files; link to the authoritative location instead.
- Move obsolete design material to `deprecated/` so old and current contracts cannot be confused.

## Scope discipline

Prefer changes at the layer that owns the behavior. In particular, presentation-only behavior should normally be modeled in presentation/source layers rather than by corrupting authoritative backend state or hiding rows with layout hacks.

Keep public API surface small. Helpers and parsing/implementation details that do not need to be public should remain private to their implementation.

## Android APK builds

The optional Firebase smoke build reuses the native CMake build and portable
Gradle dependency cache but must not reuse the standard APK's Gradle daemon,
project intermediates or artifact-transform state. Stop the first daemon
before moving the generated Android project; give Firebase a fresh Gradle
user home linked only to the existing modules-2 and wrapper/dists caches.
This isolates the suspected cause of a repeated AGP mergeReleaseNativeLibs
null-path failure without forcing another full native compilation.


### Offline Windows cross-compilation (experimental)

The [PoC SDK](../packaging/windows-cross/README.md) extends the reviewed
ci-toolkit Qt/MinGW image pinned by GHCR digest, with source-pinned static QCA
and WinCrypto and QtKeychain installed as CMake SDKs, and Qite sources.
Only image preparation uses network access; the application checkout, build
output and signing inputs are external mounts. Explicit SDK selection checks
Qt and dependencies.lock.json revisions and must not fall back to rebuilding. The CI proof runs with networking
disabled and verifies the target PE files and a detached plugin signature.
It is not a replacement for native Windows release packaging until the
cross-deployment runtime closure, installer and update smoke are verified.

### Shared build checkout

Use `Ri0n/ci-toolkit/actions/checkout-source@<commit SHA>` for MatterLeast
builds. Pin it and `setup-osxcross` to the same reviewed toolkit commit.
The checkout action fetches the event revision (or an explicit `ref`) and
writes `.version` using the toolkit's resolver. Set `version` for release
builds and read the step's `version` output
for artifact names. Let CMake read `.version` without passing a second override.
The default depth is one and checkout credentials are discarded by default.
Opt in to `persist-credentials: true` in jobs that perform authenticated Git
writes, including the release publication job that pushes an immutable tag.
Credentials must be enabled independently for each such checkout.
Use plain checkout for external repositories, tooling-only jobs and comparisons
of historical worktrees that must retain their own versions.

Release tags use `vMAJOR.MINOR`. Increment major for a significant release
and minor for maintenance releases. Explicit versions take precedence over
existing `.version` files. Otherwise CI counts first-parent commits on master
since the most recent two-component release tag on that line, up to the
newest first-parent commit reachable from the actual branch head.
Five commits after `v3.2` yield `3.2.5`.
Branch-only commits do not advance the count. Rebasing or merging master
can change the base. At the tag the version is simply `3.2`. The source
checkout stays shallow. A temporary Git repository fetches commit and tag
metadata with `--filter=tree:0`. Nightlies keep a separate unique build ID.

### Android APK

The Android APK workflow (`android-debug.yml`, filename retained) produces a
signed optimized ARM64 Release APK by default, including ordinary PR/master CI.
PR, release, nightly and Firebase APKs use one native library with static Qt,
FFmpeg, OpenSSL, QtKeychain and QCA. The pinned ci-toolkit image extends the
Qt SDK with independently cached QtKeychain and QCA layers. Update the
corresponding android-deps lock in ci-toolkit, publish the tested image and
change its digest together with dependencies.lock.json. A source override
for a tag without the static packaging script keeps the shared Qt toolchain.
The manifest versionName includes the full CMake version. versionCode is
`major * 1000000 + minor * 1000` regardless of the counter. This lets a test APK replace the current release with the same versionCode and
signing certificate using `adb install -r` without clearing app data.
Manual runs accept a `version` override and `build_type=Debug` for an
unoptimized APK. The `firebase_apk` option works with either type. Release and Debug retain the same
package ID and persistent project certificate; fork PRs still do not receive
signing secrets. APK output is labeled by build type and signed only after
package inspection. The audit rejects installer permission, receiver and code
markers in the packaged manifest, DEX and native libraries, and contacts
permissions in the manifest. Standard APKs also enforce an audited permission
allowlist. The app uses private files, SAF and app-owned MediaStore Downloads
rows (API 29+); Gradle removes QtCore's legacy shared-storage declarations.
Legacy Bluetooth access is limited to API 30 and earlier; Telecom owns audio
routing. Firebase builds may contribute push-transport permissions but may not
declare broad storage/media or contacts access. Shared QM catalogs and Qt
permission tables contain some feature names even when the corresponding
capability is absent;
check installer API references and mangled C++ symbols rather than translation
context names. Only the optional Firebase build permits the Google Play
services read-only installation-session queries, verified by DEX disassembly;
no installer permissions or writable installer calls are allowed. Packages
calls this same workflow in release mode with the
requested package version. It publishes a signed
matterleast-VERSION-android-arm64.apk, checks the APK package ID, versionName,
ABI, signature and alignment, and skips the unrelated optional Firebase smoke
and host Quick smoke jobs (ordinary Android CI still covers them). Stable
releases require one standard APK as part of the full release asset set; nightly requires
the APK with the same buildId in its filename. Nightly cleanup manages APKs
with their build. The signing secrets must be inherited through both reusable
workflow levels. No private Firebase resources are included.

Stable releases also call `ios-linux.yml` directly with the release version. The publisher requires `matterleast-VERSION-ios-arm64-unsigned.ipa` before tagging. This experimental iOS 18+ device archive requires separate signing and provisioning. Nightly and normal PR builds omit the IPA. See [iOS](ios.md) for the SDK comparison and manual simulator test.

To add a missing standard APK to an existing stable release, create
release-android/vMAJOR.MINOR[.PATCH] on current master after its CI passes.
The Android release backfill workflow resolves the existing immutable tag,
builds only the missing standard APK from the tagged SHA, and uploads it
without changing other assets, tag or update pointer. It verifies the uploaded
SHA-256 and size, refuses to replace existing assets, and does nothing if the
standard APK is present. GitHub immutable releases cannot accept backfill
assets. Older tags retain their original CA configuration; existing extra-CA
assets are left intact. A CI APK with versionName 0.0.0 must never be relabeled
as a stable APK. The branch is an explicit one-time publication request;
re-run a failed workflow if necessary.

Manual `Packages` dispatch with the nightly channel and no explicit install ID generates a UTC/commit-based nightly identity once in the Windows job. Both configuration and staged runtime verification consume that same output. The publishing `Nightly release` workflow remains responsible for its buildId and must pass it explicitly; a missing publisher identity is still rejected. Stable package identity and the strict CMake policy are unchanged. Fedora 44 exposes Qt metatype probes on incomplete QObject pointer types in combined MOC translation units; declare `Q_MOC_INCLUDE` on the actual signal-owning header, before another MOC can complete that type, rather than suppressing GCC diagnostics. Regression verification: existing Windows identity tests extended; full Windows/Fedora package rerun pending.

### Bundled CA certificates

All builds include the checked-in public Russian Trusted CA bundle by default.
No separate Android variant or MATTERLEAST_EXTRA_CA_PEM secret is needed.
The same CMake default applies to desktop packages, Android (including Firebase),
and nightly builds. Use MATTERLEAST_BUNDLE_RU_CA=OFF to omit the bundle in a
custom build. Additional operator CAs remain supported through
MATTERLEAST_EXTRA_CA_CERTIFICATES. These anchors extend application-wide Qt TLS
trust without changing the OS trust store or disabling hostname, expiry or
certificate-chain checks. Android WebView and independent TLS stacks are
unchanged.

### Shared update publication
Windows, Android and macOS use the same package identity job. For stable releases,
the channel publisher downloads the final APK, DMGs and ZIP. For nightly builds the
publisher hashes the staged bytes and compares them with the uploaded assets.
Both feeds carry one JSON manifest per platform and architecture. With a configured
signing secret all four raw JSON files get detached signatures before promotion.
Clients with a pinned key require those signatures. Public builds without a
pinned key restrict the URL to the expected GitHub release asset. An APK-only
backfill that changes published bytes requires re-promoting the stable feed.

### Native update integration
Pull requests matching the workflow path filters run only the Android probe.
To test macOS, manually dispatch Native update integration on the target branch.
Manual runs exercise both controllers against the temporary signed HTTPS feed
in `tests/update-smoke`.
The Android 15 emulator uses the system installer for cancellation and upgrade.
The Mac runner (Intel by default, Apple Silicon via workflow dispatch) stages two DMGs in separate writable directories and
checks both a confirmed launch and rollback after an early process exit.
Both probes check a persisted option across replacement. Test keys and UI
automation are isolated from release builds. The Windows shortcut and launcher
test runs separately.
