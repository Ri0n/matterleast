#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Exercise an isolated, detached session with a fresh home and no credentials.
set -euo pipefail
root="$(mktemp -d)"
export HOME="$root"
export XDG_CONFIG_HOME="$HOME/config" XDG_DATA_HOME="$HOME/data" XDG_CACHE_HOME="$HOME/cache"
export LC_ALL=C.UTF-8 DBUS_SESSION_BUS_ADDRESS="unix:path=$HOME/absent"
socket="$HOME/session"
mux() { tmux -f /dev/null -S "$socket" "$@"; }
trap 'mux kill-server 2>/dev/null || true; rm -rf -- "$root"' EXIT
mux new-session -d -x 110 -y 24 -s check "$1 --language en"
wait_for() {
    for ((i=0; i<80; ++i)); do
        if mux capture-pane -p -t check | grep -F "$1" >/dev/null; then return; fi
        sleep 0.1
    done
    echo "Missing terminal text $1" >&2
    exit 1
}
wait_for "Password"
wait_for "F10 Quit"
# Synthetic empty profile only. Never capture a session with credentials.
mux capture-pane -p -t check
sleep 3
wait_for "Password"
wait_for "F10 Quit"
mux resize-window -t check -x 38 -y 9
wait_for "Resize"
mux resize-window -t check -x 82 -y 22
mux send-keys -t check C-l
wait_for "Password"
wait_for "F10 Quit"
mux capture-pane -p -t check
mux send-keys -t check F10
mux kill-server 2>/dev/null || true
socket="$HOME/mono"
mux new-session -d -x 80 -y 24 -s check "$1 --profile mono --language ru --no-color"
wait_for "Пароль"
wait_for "F4 Войти"
mux capture-pane -p -t check
mux resize-window -t check -x 40 -y 10
wait_for "Пароль"
mux send-keys -t check F10
