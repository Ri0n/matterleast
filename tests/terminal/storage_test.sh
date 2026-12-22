#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export HOME="$work/home" TMPDIR="$work/tmp" XDG_RUNTIME_DIR="$work/runtime"
export XDG_CONFIG_HOME="$HOME/.config" XDG_CACHE_HOME="$HOME/.cache" XDG_DATA_HOME="$HOME/.local/share"
mkdir -pm 700 "$TMPDIR" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME"
printf '[test]\nfallback=yes\n' > "$XDG_CONFIG_HOME/matterleast-tui.conf"
unset DISPLAY WAYLAND_DISPLAY GNOME_KEYRING_CONTROL DBUS_SESSION_BUS_ADDRESS
probe=$1
python=$2
client=$3
scenario="$(dirname "$0")/concurrent_profiles.py"
run_profiles() {
    for action in write read; do
        for profile in desktop default lab-a; do
            ML_PROFILE="$profile" ML_ACTION="$action" "$probe"
        done
    done
    "$python" "$scenario" "$probe" "$client"
    if [[ ${ML_TEST_KEYRING:-0} == 1 ]]; then
        for pair in 'desktop default' 'desktop lab-a' 'default lab-a'; do
            if cmp -s "$HOME/${pair% *}" "$HOME/${pair#* }"; then
                echo "Unexpected shared content key"
                exit 1
            fi
        done
        ML_PROFILE=desktop ML_ACTION=read "$probe"
        ML_PROFILE=lab-a ML_ACTION=read "$probe"
        "$python" "$(dirname "$scenario")/pty_test.py" --restart "$client"
    fi
}
if [[ ${ML_TEST_KEYRING:-0} == 1 ]]; then
    export XDG_CURRENT_DESKTOP=XFCE DESKTOP_SESSION=xfce probe python client scenario
    export -f run_profiles
    dbus-run-session -- bash -euc '
        printf "%s" synthetic-only | gnome-keyring-daemon --unlock --components=secrets
        run_profiles
    '
else
    run_profiles
fi
