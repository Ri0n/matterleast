#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Run from the repository root in an isolated Linux workspace.
set -euo pipefail
: "${IOS_SDK:?Set IOS_SDK to an absolute iPhoneOS SDK path}"
: "${QT_HOST_PATH:?Set QT_HOST_PATH to the matching Linux Qt prefix}"
: "${QT_IOS:?Set QT_IOS to the iPhoneOS Qt prefix}"
: "${IOS_SSL:?Set IOS_SSL to the static arm64 iOS OpenSSL installation}"
export IOS_MIN=${IOS_MIN:-17.0}
for root in "$IOS_SDK" "$QT_HOST_PATH" "$QT_IOS" "$IOS_SSL"; do
    [[ "$root" == /* && -d "$root" ]] || { echo "Missing absolute prefix: $root" >&2; exit 1; }
done
test -f "$IOS_SDK/System/Library/Frameworks/UIKit.framework/UIKit.tbd"
test -f "$IOS_SDK/usr/lib/libSystem.tbd"
test -f "$IOS_SSL/include/openssl/ssl.h"
for lib in crypto ssl; do
    # llvm-lipo 20 crashes on thin static archives. Inspect every member.
    llvm-readobj --file-headers "$IOS_SSL/lib/lib$lib.a" | awk '
        /^Format:/ { count++; if ($0 !~ /Mach-O (arm64|aarch64)/) { print; bad=1 } }
        END { print count, "Mach-O members"; exit (!count || bad) }'
done
"$QT_HOST_PATH/libexec/moc" -v
unset CMAKE_PREFIX_PATH QML2_IMPORT_PATH QT_PLUGIN_PATH
ls "$IOS_SDK/usr/include/c++/v1/vector" "$QT_IOS/lib/cmake/Qt6/Qt6Config.cmake" || true
clang++ -target "arm64-apple-ios$IOS_MIN" -isysroot "$IOS_SDK" -v -E -x c++ /dev/null >/dev/null
cmake -S . -B build-ios -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/scripts/ios/toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DOSX_FRAMEWORK=OFF -DCMAKE_PREFIX_PATH="$QT_IOS" \
    -DQt6_DIR="$QT_IOS/lib/cmake/Qt6" -DQT_HOST_PATH="$QT_HOST_PATH" \
    -DQT_NO_APPLE_SDK_AND_XCODE_CHECK=ON -DQT_NO_SET_PLIST_LOCALIZATIONS=ON \
    -DQt6LinguistTools_DIR="$QT_HOST_PATH/lib/cmake/Qt6LinguistTools" \
    -DOPENSSL_ROOT_DIR="$IOS_SSL" -DOPENSSL_USE_STATIC_LIBS=ON \
    -DOPENSSL_INCLUDE_DIR="$IOS_SSL/include" \
    -DOPENSSL_CRYPTO_LIBRARY="$IOS_SSL/lib/libcrypto.a" \
    -DOPENSSL_SSL_LIBRARY="$IOS_SSL/lib/libssl.a" \
    -DMATTERLEAST_USE_KEYCHAIN=ON -DMATTERLEAST_ENABLE_NATIVE_PLUGINS=OFF \
    -DWARNINGS_AS_ERRORS=OFF
cmake --build build-ios --target matterleast-mobile --parallel "${JOBS:-4}"
app=build-ios/sources/mobile/MatterLeast.app
version=$(cat build-ios/matterleast-version.txt)
python3 scripts/ios/package.py "$app" "dist/matterleast-$version-ios-arm64-unsigned.ipa"
