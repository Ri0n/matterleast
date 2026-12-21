# Offline Windows cross-build PoC

This experimental SDK extends the tested `ci-toolkit` Windows x64 Qt 6.12.1
MinGW image with FFmpeg 9.0.3; it **prebuilds and installs static QCA with WinCrypto and
QtKeychain**, adds the pinned Qite sources, and supplies the host OpenSSL signing CLI.
The application build links the installed CMake targets; it never compiles QCA
or QtKeychain again. QCA 3.5.2's SDK-only install rule is extended to export
the existing WinCrypto static target alongside the core.
It does not import MSVC binaries. Only the image preparation needs Internet
access. The final build uses a mounted MatterLeast checkout and an independent
build directory. Rebuild the image if any of the dependency commits change;
the entry point rejects mismatched pins before running CMake.

### Obtain the complete SDK

The [Publish Windows cross SDK workflow](../../.github/workflows/windows-cross-publish.yml)
on `master` verifies the derived image in an offline application build, then
tests both distributions on Windows before promoting the same registry manifest
to a `verified-...` tag in `ghcr.io/ri0n/matterleast-windows-cross-sdk`.
Use the digest from the successful workflow's job summary, not a candidate tag.
No rebuilding is necessary when consuming a published SDK. If Qite's CMake pin
changes without another SDK recipe change, manually run the publication workflow
on master. The SDK entry point checks dependency pins against the mounted source.

```sh
# Set sdk to the complete SDK reference (including @sha256:...) from the successful run.
: "${sdk:?Set sdk to the verified image digest from CI}"
docker pull --platform linux/amd64 "$sdk"
docker tag "$sdk" matterleast-cross:poc
```

If you need to build the SDK locally instead, use the published immutable Linux/amd64 base in `windows-cross-poc.yml`
(the CI action checks the digest's Qt/compiler configuration), or load the
identical image from an internal registry. Authenticate on the host first if
the package is private. Then, from the MatterLeast checkout:

```sh
base='ghcr.io/ri0n/ci-toolkit-windows-cross-multimedia-qt6@sha256:5e32bddaf5e6418693132142435ebceda3397bc3dfa145b73935f2143470dafd'
docker pull --platform linux/amd64 "$base"
bash packaging/windows-cross/build-image.sh "$base" matterleast-cross:poc
```

### Compile and package offline

Once the complete SDK is loaded under `matterleast-cross:poc` (either pulled or built):

```sh
mkdir -p build-windows "$HOME/.cache/matterleast-windows-ccache"
# /path/to/keys holds PEM files provided by the organization; never bake
# them or the application's source checkout into the container image.
docker run --rm --network none --user "$(id -u):$(id -g)" \
  -e WINDOWS_PACKAGE=1 \
  -e CCACHE_DIR=/ccache -e CCACHE_MAXSIZE=2G \
  -e WINDOWS_UPDATE_SIGNING_KEY_FILE=/keys/update-private.pem \
  -e WINDOWS_UPDATE_PACKAGE_URL=https://updates.example.test/packages/matterleast-9.9-windows-x64-portable.zip \
  --mount "type=bind,source=$PWD,target=/src,readonly" \
  --mount "type=bind,source=$PWD/build-windows,target=/build" \
  --mount "type=bind,source=$HOME/.cache/matterleast-windows-ccache,target=/ccache" \
  --mount "type=bind,source=/path/to/keys,target=/keys,readonly" \
  matterleast-cross:poc \
  -DMATTERLEAST_VERSION=9.9 \
  -DMATTERLEAST_PLUGIN_VERIFY_KEY_FILE=/keys/plugin-public.pem \
  -DMATTERLEAST_PLUGIN_SIGNING_KEY_FILE=/keys/plugin-private.pem \
  -DMATTERLEAST_UPDATE_VERIFY_KEY_FILE=/keys/update-public.pem \
  '-DMATTERLEAST_UPDATE_MANIFEST_URL=https://updates.example.test/{channel}/windows-x64.json'
```

Arguments are normal CMake configure options; no extra corporate config format
is required. Use `-DMATTERLEAST_EXTRA_CA_CERTIFICATES=/keys/ca.pem` to add a
trusted CA, `-DMATTERLEAST_UPDATE_DEFAULT_CHANNEL=nightly` for a different
initial channel, and `-DMATTERLEAST_ENABLE_AI=ON` for the optional ACP feature.
`BUILD_JOBS`, `WINDOWS_SOURCE_DIR`, `WINDOWS_BUILD_DIR`, and `CCACHE_DIR` can be
set via environment variables. Prefer explicit `MATTERLEAST_VERSION` or a
provided `.version` in shallow/external trees. Keep your build directory
private if configuring with private-key paths; do not export a CMake cache as
an ordinary release artifact. The private keys must remain external read-only
mounts, and only public verification keys are embedded in the binaries.

## Persistent compiler cache

The default `CCACHE_DIR=/build/ccache` already survives container removal
when the build directory is mounted. For clean or concurrent build
directories, mount a separate writable host directory (as above), or a
Docker named volume, with `CCACHE_DIR=/ccache`. Use the same container
source/build paths to maximize cache hits. The image hashes compiler
contents instead of timestamps for cache compatibility across image rebuilds.
Keep corporate compiler caches private: cached object files can contain
compiled configuration and source-derived data. Do not distribute them with
the SDK image or release artifacts.

GitHub Actions restores and saves a separate cache keyed by the SDK and
dependency recipe, before packaging, so a failed installer does not discard
successful compilation work.

## Offline release packaging

With `WINDOWS_PACKAGE=1`, the build additionally stages the Qt runtime with
the Linux host's MinGW objdump/compiler tools, then uses the existing
versioned install rules and CPack NSIS template. Branding text trimming is
only enabled on Windows hosts because Linux makensis cannot measure it.
No Wine or Windows host
tools are needed. Outputs are in `/build/packages/`:

- `matterleast-<version>-windows-x64-portable.zip` (nightly includes its build ID).
- The per-user NSIS installer.
- If both update environment variables are supplied, `windows-x64.json`
  and `windows-x64.json.sig`, signed by the mounted update key and verified
  against the configured application verification key.

The update package URL must be immutable HTTPS and use the exact ZIP filename;
upload the resulting files to the corresponding organization-controlled
endpoints, after your normal promotion and rollback checks. For nightly,
set the normal CMake channel and unique install-ID options. Leave
`WINDOWS_PACKAGE` unset for just compilation. If creating packages without
a manifest, omit both update signing environment variables.

The deployment walker resolves PE imports from the matching Qt and compiler
SDKs, failing on unresolved non-system DLLs; it explicitly deploys the Windows
platform, SQLite, Schannel, and relevant dynamically loaded Qt plugins. It
keeps the root launcher independent of the versioned runtime. When Qt
Multimedia is linked, the FFmpeg backend and its five shared libraries are
required and their redistribution notices are included in the installed
runtime. FFmpeg is the SDK's default media backend, with the native Windows
backend retained as a fallback; this SDK is not yet a replacement for the
MSVC release pipeline.

CI compiles, stages, packages and signs with Docker `--network none` and
read-only source/keys, verifies PE x86-64 architecture, prebuilt static
QCA and QtKeychain linking, archived plugin signatures and the signed manifest
hash. A separate Windows job exercises startup both from the portable ZIP and
after a silent NSIS install using the existing application health probe.
Both distributions also run the SDK's offline-built WAV decoder probe with
their own DLLs and the native media backend disabled. The probe is a separate
CI artifact, not part of the release packages.
Full native update/channel promotion and feature parity are separate gates.

Mirror a verified SDK image by digest into the internal registry; alternatively transfer it
using `docker save` and `docker load`. Image layers must not contain corporate
source, secret keys, configuration or endpoints. Review the base Qt/toolchain
redistribution terms prior to registry publication.
