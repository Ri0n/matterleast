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
# Use the already-supported bundled QCA/WinCrypto and QtKeychain paths. This
# keeps their usual static linking and provider selection unchanged.
bash /opt/ci-toolkit/windows/configure.sh \
    -DQT_6=ON -DBUILD_TESTING=OFF -DBUILD_MULTIMEDIA=ON \
    -DMATTERLEAST_BUNDLED_QCA=ON -DMATTERLEAST_USE_KEYCHAIN=ON \
    "$@" \
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    "-DFETCHCONTENT_SOURCE_DIR_MATTERLEAST_QCA=$sdk/sources/qca" \
    "-DFETCHCONTENT_SOURCE_DIR_MATTERLEAST_QTKEYCHAIN=$sdk/sources/qtkeychain" \
    "-DFETCHCONTENT_SOURCE_DIR_MATTERLEAST_QITE=$sdk/sources/qite"
cmake --build "$build" --parallel "${BUILD_JOBS:-4}"
