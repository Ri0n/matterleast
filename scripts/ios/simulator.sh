#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
app=build-sim/sources/mobile/MatterLeast.app
device=$(xcrun simctl list devices available -j | python3 -c '
import sys, json
devices = json.load(sys.stdin)["devices"]
print(next(d["udid"] for os, group in devices.items() if "iOS-18-" in os
           for d in group if d["name"].startswith("iPhone")))')
bundle=io.github.ri0n.matterleast
xcrun simctl boot "$device"
xcrun simctl bootstatus "$device" -b > "$RUNNER_TEMP/boot.log" &
boot=$!
wait "$boot"
bash scripts/ios/server.sh bash scripts/ios/check-login.sh "$device" "$bundle" "$app"
