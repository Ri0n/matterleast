#!/bin/bash
set -eu
export LIBGL_ALWAYS_SOFTWARE=1 XDG_SESSION_TYPE=wayland
export XDG_RUNTIME_DIR=$(mktemp -d)
cd "$XDG_RUNTIME_DIR"
case "$1" in
 kwin) /usr/local/bin/kwin_wayland --x11-display "$DISPLAY" --width 900 --height 700 --socket wayland-0 >server.log 2>&1 & ;;
 sway) echo 'xwayland disable' >sway.conf; WLR_BACKENDS=x11 WLR_RENDERER=pixman sway -c "$PWD/sway.conf" >server.log 2>&1 & ;;
 mutter) mutter --nested --wayland --no-x11 >server.log 2>&1 & ;;
esac
c=$!
trap 'tail -15 server.log; kill "$c" 2>/dev/null || true' EXIT
for i in {1..60}; do test -S wayland-0 -o -S wayland-1 && break; sleep .2;done
sleep 2
export WAYLAND_DISPLAY=$(find . -name 'wayland-*' -type s -printf '%f' |head -1)
wayland-info >info
grep -E 'ext_idle|wl_seat' info
xdotool mousemove 200 150 click 1
xdotool getmouselocation
xdotool getmouselocation --shell | grep -q "^WINDOW=0$" || xdotool windowfocus "$(xdotool getmouselocation --shell | sed -n s/^WINDOW=//p)" || true
xdotool getwindowfocus getwindowname 2>/dev/null || true
WAYLAND_DEBUG=client /tmp/sample >sample.out 2>trace & task=$!
sleep 5.5
xdotool key a
sleep 4
xdotool mousemove 220 170
sleep 66
xdotool key b
wait $task
cat sample.out
grep -E 'ext_idle_notification_v1.*(idled|resumed)|presence:|get_.*idle_notification' trace
awk '$1>=6 && $1<=8 && $2>=0 && $2<2500{k=1} $1>=10 && $1<=12 && $2>=0 && $2<2500{m=1} $1>=72 && $1<=75 && $2>60000 && !$3{idle=1} $1>=76 && $1<=79 && $2>=0 && $2<2500 && $3{back=1} END{exit !(k&&m&&idle&&back)}' sample.out
