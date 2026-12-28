#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
fixture="$PWD/fixture"
export OPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
export PATH="$OPENSSL_ROOT_DIR/bin:$PATH"
python3 tests/update-smoke/feed.py "$fixture"
token=$(openssl rand -hex 16)
for n in 1 2; do
    cmake -S tests/update-smoke -B smoke -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
        -DFIXTURE="$fixture" -DGENERATION="$n" -DTOKEN="$token"
    cmake --build smoke --target probe MatterLeastBundleUpdater --parallel 3
    mkdir -p "$fixture/$n"
    app="$fixture/$n/MatterLeast.app"
    ditto smoke/MatterLeast.app "$app"
    mkdir -p "$app/Contents/Resources"
    cp smoke/MatterLeastBundleUpdater "$app/Contents/MacOS/"
    cp sources/update/mac/prepare.sh "$app/Contents/Resources/"
    macdeployqt "$app" -no-strip -always-overwrite -codesign=-
    codesign --force --deep --sign - "$app"
    codesign --verify --deep --strict "$app"
done
for mode in upgrade rollback; do
    if [[ "$mode" == rollback ]]; then
        touch "$app/Contents/Resources/fail-startup"
        codesign --force --sign - "$app"
    fi
    hdiutil create -srcfolder "$fixture/2" -volname UpdateSmoke -format UDZO "$fixture/$mode.dmg"
done
