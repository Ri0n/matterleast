#!/usr/bin/env bash
set -euo pipefail
app=io.github.ri0n.matterleast
adb shell getprop ro.product.cpu.abilist
# Let the emulator finish first-boot setup before starting the app.
adb shell wm size 720x1280
adb shell wm density 320
adb shell input keyevent KEYCODE_WAKEUP
adb shell wm dismiss-keyguard
if [[ -f previous.apk ]]; then adb install -r previous.apk; fi
adb install -r "$1"
adb logcat -c
trap 'adb logcat -d -v brief | grep -Ei "AndroidRuntime|matterleast|Qt[.: ]|linker|UnsatisfiedLink|dlopen|fatal signal|FATAL EXCEPTION" | tail -100 || true' EXIT
for trial in 1 2; do
  adb shell am force-stop "$app"
  adb shell am start -W -n "$app/.MatterLeastActivity"
  for attempt in {1..15}; do
    sleep 2
    adb shell dumpsys window > windows.txt
    if grep -F 'mCurrentFocus=' windows.txt | grep -F "$app/"; then break; fi
    # The Pixel launcher can stall during emulator provisioning.
    if grep -Ei 'mCurrentFocus=.*Application Not Responding: com.google.android.apps.nexuslauncher' windows.txt; then
      adb shell am force-stop com.google.android.apps.nexuslauncher
    fi
  done
  for frame in {1..12}; do
    sleep 4
    adb exec-out screencap -p > "screen-$trial.png"
    # Wait for content below the system bars, not just a focused splash window.
    if convert "screen-$trial.png" -gravity center -crop 90%x75%+0+0 +repage -colorspace Gray -depth 8 gray:- | python3 -c 'import sys; data=sys.stdin.buffer.read(); sys.exit(max(data)-min(data) < 90)'; then break; fi
    test "$frame" -lt 12
  done
  adb shell pidof "$app"
  adb shell dumpsys activity activities > activity.txt
  grep -E 'ResumedActivity|topResumedActivity|mResumedActivity' activity.txt | grep -F "$app/.MatterLeastActivity"
  adb shell dumpsys window > windows.txt
  grep 'mCurrentFocus=' windows.txt | grep -F "$app/"
done
