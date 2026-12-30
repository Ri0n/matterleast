#!/bin/bash
# SPDX-License-Identifier: MIT
set -eu
export LIBGL_ALWAYS_SOFTWARE=1 XDG_SESSION_TYPE=wayland
export XDG_RUNTIME_DIR=$(mktemp -d)
cd "$XDG_RUNTIME_DIR"
case "$1" in
    kwin) /usr/local/bin/kwin_wayland --x11-display "$DISPLAY" --width 900 --height 700 --socket wayland-0 >server.log 2>&1 & ;;
    sway) echo 'xwayland disable' >sway.conf; WLR_BACKENDS=x11 WLR_RENDERER=pixman sway -c "$PWD/sway.conf" >server.log 2>&1 & ;;
    mutter) mutter --nested --wayland --no-x11 >server.log 2>&1 & ;;
esac
server=$!
trap 'tail -10 server.log; kill "$server" 2>/dev/null || true' EXIT
for i in {1..60}; do
    if [[ -S wayland-0 || -S wayland-1 ]]; then break; fi
    sleep .2
done
sleep 2
export WAYLAND_DISPLAY=$(find . -name 'wayland-*' -type s -printf '%f' | head -1)
wayland-info >info
grep -E 'ext_idle|wl_seat|idle_inhibit' info
xdotool mousemove 200 150 click 1
xdotool windowfocus "$(xdotool getmouselocation --shell | sed -n s/^WINDOW=//p)"

# The monitor has no window. Input goes to the parent of the nested desktop.
WAYLAND_DEBUG=client /tmp/sample >sample.out 2>trace & task=$!
at_tick() {
    until grep -q "^$1 " sample.out; do
        kill -0 "$task" || { tail -20 trace; exit 1; }
        sleep .1
    done
}
at_tick 6
xdotool key a
at_tick 10
xdotool mousemove 220 170
at_tick 15
WAYLAND_DEBUG=client mpv --no-config --vo=wlshm --no-audio --stop-screensaver=yes --length=12 \
    'av://lavfi:testsrc=size=320x200:rate=10' >player.log 2>&1 & player=$!
at_tick 20
xdotool mousemove 230 180
wait "$player" || { tail -20 player.log; exit 1; }
at_tick 92
xdotool key b
wait "$task" || { tail -15 trace; exit 1; }
cat sample.out
grep -F 'VO: [wlshm]' player.log | cut -c1-80
grep 'create_inhibitor' player.log
grep 'idle_inhibitor_v1.*destroy' player.log
grep 'MatterLeast presence:' trace
mode=mutter
if grep -q 'get_input_idle_notification' trace; then
    mode=input
elif grep -q 'get_idle_notification' trace; then
    mode=v1
else
    test "$1" = mutter
    grep -q 'using Mutter IdleMonitor' trace
fi
if [[ $mode != mutter ]]; then
    grep -q 'using Wayland ext-idle-notify-v1' trace
    grep -Eq 'ext_idle_notification_v1.*resumed' trace
fi
# Sample index, idle milliseconds, activity heartbeat decision.
awk -v mode="$mode" '
    $1==0 && $2<0 && !$3 {startup=1}
    $1>=7 && $1<=9 && $2>=0 && $2<2000 {key=1}
    $1>=11 && $1<=13 && $2>=0 && $2<2000 {mouse=1}
    $1==15 && $2>=2500 {before=1}
    $1==25 && (mode=="v1" ? $2==0 : $2>=2000) {video=1}
    $1==34 && $2>=3000 && (mode!="v1" || $2<=8500) {after=1}
    $1==92 && $2>60000 && !$3 {idle=1}
    $1>=93 && $1<=95 && $2>=0 && $2<2000 && $3 {resume=1}
    $1==96 && $2<0 && !$3 {restart=1}
    END {
        print mode, "startup", startup+0, "keyboard", key+0, "mouse", mouse+0, "before", before+0, "video", video+0, "after", after+0, "idle", idle+0, "resume", resume+0, "restart", restart+0
        exit !(startup && key && mouse && before && video && after && idle && resume && restart)
    }
' sample.out
