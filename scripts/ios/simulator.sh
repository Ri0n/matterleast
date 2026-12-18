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
device=$(xcrun simctl list devices available -j | python3 -c '
import sys, json
devices = json.load(sys.stdin)["devices"]
print(next(d["udid"] for os, group in devices.items() if "iOS-18-" in os
           for d in group if d["name"].startswith("iPhone")))')
bundle=io.github.ri0n.matterleast
xcrun simctl boot "$device"
xcrun simctl bootstatus "$device" -b > "$RUNNER_TEMP/boot.log" &
boot=$!
cmake --build build-sim --target matterleast-mobile --parallel 4
app=build-sim/sources/mobile/MatterLeast.app
plutil -replace CFBundleSupportedPlatforms.0 -string iPhoneSimulator "$app/Info.plist"
codesign --force --sign - "$app"
wait "$boot"
xcrun simctl install "$device" "$app"
data=$(xcrun simctl get_app_container "$device" "$bundle" data)
rm -f "$data/Documents/integration.txt"
export SIMCTL_CHILD_QT_QUICK_BACKEND=software SIMCTL_CHILD_QT_FORCE_STDERR_LOGGING=1
xcrun simctl launch --console "$device" "$bundle" &
pid=$!
for attempt in {1..90}; do
    if [[ -f "$data/Documents/integration.txt" ]] && grep -qx PASS "$data/Documents/integration.txt"; then
        echo "iOS startup, SQL, TLS and login mode check passed"
        xcrun simctl io "$device" screenshot simulator.png
        xcrun simctl terminate "$device" "$bundle"
        exit 0
    fi
    kill -0 "$pid" 2>/dev/null || break
    sleep 1
done
xcrun simctl io "$device" screenshot simulator.png || true
sleep 8
xcrun simctl spawn "$device" log show --last 3m --style compact --predicate 'process == "MatterLeast" OR eventMessage CONTAINS "io.github.ri0n.matterleast"' | tail -100 || true
find "$HOME/Library/Logs/DiagnosticReports" -name 'MatterLeast*.ips' -exec head -c 12000 {} \; || true
exit 1
