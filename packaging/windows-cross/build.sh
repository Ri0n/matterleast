#!/usr/bin/env bash
# Build a mounted checkout entirely offline. All extra arguments are CMake
# configure arguments, including paths to externally mounted signing keys.
set -euo pipefail
sdk=/opt/matterleast-sdk
src=${WINDOWS_SOURCE_DIR:-/src}
build=${WINDOWS_BUILD_DIR:-/build}
actual_pins=$(python3 "$sdk/dependency-pins.py" "$src")
if [[ "$actual_pins" != "$(cat "$sdk/pins.json")" ]]; then
    echo "Mounted source dependency pins do not match this SDK; rebuild the image" >&2
    exit 1
fi
mkdir -p "$build"
export WINDOWS_SOURCE_DIR="$src" WINDOWS_BUILD_DIR="$build"
# Consume the exact installed SDKs; never recompile their sources here.
export WINDOWS_EXTRA_ROOTS="$sdk/qca;$sdk/qtkeychain${WINDOWS_EXTRA_ROOTS:+;$WINDOWS_EXTRA_ROOTS}"
bash /opt/ci-toolkit/windows/configure.sh \
    -DQT_6=ON -DBUILD_TESTING=OFF -DBUILD_MULTIMEDIA=ON \
    "$@" \
    -DMATTERLEAST_BUNDLED_QCA=OFF -DMATTERLEAST_USE_KEYCHAIN=ON \
    "-DMATTERLEAST_QCA_SDK_ROOT=$sdk/qca" \
    "-DMATTERLEAST_QTKEYCHAIN_SDK_ROOT=$sdk/qtkeychain" \
    -DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON \
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    "-DFETCHCONTENT_SOURCE_DIR_MATTERLEAST_QITE=$sdk/sources/qite"
cmake --build "$build" --parallel "${BUILD_JOBS:-4}"
ccache --show-stats || true
if [[ "${WINDOWS_PACKAGE:-0}" == 1 ]]; then
    bash "$src/packaging/windows-cross/package.sh" "$src" "$build"
fi
