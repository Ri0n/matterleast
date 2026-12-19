#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
device=$1
bundle=$2
app=$3
xcrun simctl install "$device" "$app"
data=$(xcrun simctl get_app_container "$device" "$bundle" data)
mkdir -p "$data/Documents"
rm -f "$data/Documents/integration.txt"
cp "$RUNNER_TEMP/ios-server/fixture.json" "$data/Documents/"
export SIMCTL_CHILD_QT_QUICK_BACKEND=software SIMCTL_CHILD_QT_FORCE_STDERR_LOGGING=1
xcrun simctl launch --console "$device" "$bundle" &
pid=$!
for attempt in {1..90}; do
    if [[ -f "$data/Documents/integration.txt" ]] && grep -qx PASS "$data/Documents/integration.txt"; then
        echo "iOS Mattermost login, channel selection and message display passed"
        sleep 1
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
