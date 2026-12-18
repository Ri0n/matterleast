#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Exercise the real linker and packager without using Apple SDK files.
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
app="$tmp/MatterLeast.app"
mkdir "$app"
cat > "$tmp/configure.cmake" <<'EOF'
set(MACOSX_BUNDLE_EXECUTABLE_NAME MatterLeast)
set(MACOSX_BUNDLE_GUI_IDENTIFIER io.github.ri0n.matterleast)
set(MACOSX_BUNDLE_BUNDLE_NAME MatterLeast)
set(MACOSX_BUNDLE_SHORT_VERSION_STRING 1.0)
set(MACOSX_BUNDLE_BUNDLE_VERSION 1.0)
set(CMAKE_OSX_DEPLOYMENT_TARGET 17.0)
configure_file(sources/mobile/ios/Info.plist.in "${CMAKE_CURRENT_LIST_DIR}/MatterLeast.app/Info.plist")
EOF
cmake -P "$tmp/configure.cmake"
for platform in ios ios-simulator; do
    target=arm64-apple-ios17.0
    if [[ $platform == ios-simulator ]]; then target+=-simulator; fi
    echo 'int main(void) { return 0; }' | clang -target "$target" -c -x c - -o "$tmp/test.o"
    lld -flavor darwin -arch arm64 -platform_version "$platform" 17.0 17.0 -no_adhoc_codesign \
        -o "$app/MatterLeast" "$tmp/test.o"
    if [[ $platform == ios ]]; then
        python3 scripts/ios/package.py "$app" "$tmp/test.ipa"
        unzip -Z1 "$tmp/test.ipa" | grep -Fx Payload/MatterLeast.app/MatterLeast
    else
        if python3 scripts/ios/package.py "$app" "$tmp/bad.ipa" 2>"$tmp/error"; then
            echo 'Simulator binary accepted as device code' >&2
            exit 1
        fi
        grep -Fq 'wrong platform' "$tmp/error"
    fi
done
