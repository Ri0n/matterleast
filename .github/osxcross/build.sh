#!/usr/bin/env bash
# Compile the shipped Widgets client, not host-executable tests.
set -euo pipefail
arch="${1:?Expected arm64 or x86_64}"
qca="$PWD/.osxcross-qca"
target=$(python3 -c 'import json; print(json.load(open("dependencies.lock.json"))["macos_openssl"]["deployment_target"])')
python3 scripts/macos_macho.py "$arch" "$target" \
    "$qca/lib/libqca3-qt6.3.dylib" "$qca/lib/qca3-qt6/crypto/libqca-ossl.dylib" \
    "$qca/lib/libcrypto.3.dylib" "$qca/lib/libssl.3.dylib"
export MACOSX_DEPLOYMENT_TARGET="$target"
export OSXCROSS_EXTRA_ROOTS="$qca"
export OSXCROSS_BUILD_DIR=build-osxcross
bash /opt/ci-toolkit/osxcross/configure.sh "$arch" "$target" \
    -DCMAKE_OSX_ARCHITECTURES="$arch" -DQT_6=ON -DBUILD_TESTING=OFF -DBUILD_MULTIMEDIA=ON \
    -DMATTERLEAST_USE_KEYCHAIN=ON -DMATTERLEAST_BUNDLED_QCA=OFF \
    "-DMATTERLEAST_QCA_SDK_ROOT=$qca" -DMATTERLEAST_ENABLE_UPDATE_CHECKS=ON \
    "-DMATTERLEAST_MAC_INSTALL_ID=${INSTALL_ID:-}" \
    "-DMATTERLEAST_UPDATE_DEFAULT_CHANNEL=${UPDATE_CHANNEL:-stable}"
ccache --zero-stats
jobs=$(nproc)
if (( jobs > 4 )); then jobs=4; fi
cmake --build build-osxcross --parallel "$jobs"
ccache --show-stats
