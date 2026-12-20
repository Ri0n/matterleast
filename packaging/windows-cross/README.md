# Offline Windows cross-build PoC

This experimental SDK extends the tested `ci-toolkit` Windows x64 Qt 6.12.1
MinGW image; it adds the locked source revisions of QCA (the existing static
WinCrypto provider), QtKeychain and Qite, and the host OpenSSL signing CLI.
It does not import MSVC binaries. Only the image preparation needs Internet
access. The final build uses a mounted MatterLeast checkout and an independent
build directory. Rebuild the image if any of the dependency commits change;
the entry point rejects mismatched pins before running CMake.

Build the base using the `docker/windows` recipe of the reviewed `ci-toolkit`
commit used by `windows-cross-poc.yml`, or load the identical base image from
an internal registry. Then, from the MatterLeast checkout:

```sh
bash packaging/windows-cross/build-image.sh \
  ci-toolkit-windows-cross-qt6:local matterleast-cross:poc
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
checks PE x86-64 architecture, and verifies the plugin's detached signature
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
