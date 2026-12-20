# Offline Windows cross-build PoC

This experimental SDK extends the tested `ci-toolkit` Windows x64 Qt 6.12.1
MinGW image; it **prebuilds and installs static QCA with WinCrypto and
QtKeychain**, adds the pinned Qite sources, and supplies the host OpenSSL signing CLI.
The application build links the installed CMake targets; it never compiles QCA
or QtKeychain again. QCA 3.5.2's SDK-only install rule is extended to export
the existing WinCrypto static target alongside the core.
It does not import MSVC binaries. Only the image preparation needs Internet
access. The final build uses a mounted MatterLeast checkout and an independent
build directory. Rebuild the image if any of the dependency commits change;
the entry point rejects mismatched pins before running CMake.

Use the published immutable Linux/amd64 base in `windows-cross-poc.yml`
(the CI action checks the digest's Qt/compiler configuration), or load the
identical image from an internal registry. Authenticate on the host first if
the package is private. Then, from the MatterLeast checkout:

```sh
base='ghcr.io/ri0n/ci-toolkit-windows-cross-qt6@sha256:64f6089f4c9d3dcc46c007e83d91333c0cabbcf27354a15f0bbb0a36b26d205d'
docker pull --platform linux/amd64 "$base"
bash packaging/windows-cross/build-image.sh "$base" matterleast-cross:poc
mkdir -p build-windows
# /path/to/keys holds PEM files provided by the organization; never bake
# them or the application's source checkout into the container image.
docker run --rm --network none --user "$(id -u):$(id -g)" \
  --mount "type=bind,source=$PWD,target=/src,readonly" \
  --mount "type=bind,source=$PWD/build-windows,target=/build" \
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

The existing `scripts/sign-update-manifest.sh` can be run separately in the
same image with `--entrypoint bash`, the source mounted read-only, the output
writable and the update signing key mounted read-only. Corporate manifests
will need configurable package URLs when cross-package deployment is added.

The PoC's CI deliberately runs the app build with Docker `--network none` and
read-only source/keys, builds the application, launcher, updater and snow plugin,
checks PE x86-64 architecture, verifies the installed QCA/WinCrypto and
QtKeychain static archives were linked without any bundled recompilation, and
verifies the plugin's detached signature
with a disposable RSA key. This first stage does not yet produce a redistributable
Windows package: Qt's existing native deployment uses `windeployqt`, and the
cross-built SDK must still prove a complete runtime DLL/plugin closure,
versioned portable ZIP, NSIS installer and Windows runtime/update smoke.
The base SDK also excludes FFmpeg. Do not replace native release builds yet.

After CI and packaging verification, publish an authorized SDK image by digest
and mirror that digest into the internal registry; alternatively transfer it
using `docker save` and `docker load`. Image layers must not contain corporate
source, secret keys, configuration or endpoints. Review the base Qt/toolchain
redistribution terms prior to registry publication.
