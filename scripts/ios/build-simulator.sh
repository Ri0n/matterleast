#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
export QT_HOST_PATH="$QT_ROOT_DIR"
unset CMAKE_PREFIX_PATH QML2_IMPORT_PATH QT_PLUGIN_PATH
cmake -S . -B build-sim -G Ninja \
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=x86_64 \
    -DCMAKE_OSX_SYSROOT="$(xcrun --sdk iphonesimulator --show-sdk-path)" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DCMAKE_FIND_ROOT_PATH="$QT_IOS;$IOS_SSL" -DMATTERLEAST_IOS_INTEGRATION=ON \
    -DCMAKE_CXX_FLAGS_RELEASE="-O0 -DNDEBUG" \
    -DCMAKE_BUILD_TYPE=Release -DOSX_FRAMEWORK=OFF -DCMAKE_PREFIX_PATH="$QT_IOS" \
    -DQt6_DIR="$QT_IOS/lib/cmake/Qt6" -DQT_HOST_PATH="$QT_HOST_PATH" \
    -DQT_NO_SET_PLIST_LOCALIZATIONS=ON \
    -DQt6LinguistTools_DIR="$QT_HOST_PATH/lib/cmake/Qt6LinguistTools" \
    -DOPENSSL_ROOT_DIR="$IOS_SSL" -DOPENSSL_USE_STATIC_LIBS=ON \
    -DOPENSSL_INCLUDE_DIR="$IOS_SSL/include" \
    -DOPENSSL_CRYPTO_LIBRARY="$IOS_SSL/lib/libcrypto.a" \
    -DOPENSSL_SSL_LIBRARY="$IOS_SSL/lib/libssl.a" \
    -DMATTERLEAST_USE_KEYCHAIN=ON -DMATTERLEAST_ENABLE_NATIVE_PLUGINS=OFF \
    -DWARNINGS_AS_ERRORS=OFF
cmake --build build-sim --target matterleast-mobile --parallel 4
app=build-sim/sources/mobile/MatterLeast.app
plutil -replace CFBundleSupportedPlatforms.0 -string iPhoneSimulator "$app/Info.plist"
codesign --force --sign - "$app"
