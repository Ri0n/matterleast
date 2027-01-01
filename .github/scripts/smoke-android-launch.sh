#!/usr/bin/env bash
set -euo pipefail
app=io.github.ri0n.matterleast
adb shell getprop ro.product.cpu.abilist
adb install -r "$1"
adb logcat -c
trap 'adb logcat -d -v brief | grep -Ei "AndroidRuntime|matterleast|Qt[.: ]|linker|UnsatisfiedLink|dlopen|fatal signal|FATAL EXCEPTION" | tail -100 || true' EXIT
for trial in 1 2; do
  adb shell am force-stop "$app"
  adb shell am start -W -n "$app/.MatterLeastActivity"
  sleep 12
  adb exec-out screencap -p > "screen-$trial.png"
  adb shell pidof "$app"
  adb shell dumpsys activity activities > activity.txt
  grep -E 'ResumedActivity|topResumedActivity|mResumedActivity' activity.txt | grep -F "$app/.MatterLeastActivity"
  adb shell dumpsys window > windows.txt
  grep 'mCurrentFocus=' windows.txt | grep -F "$app/"
  adb shell input keyevent KEYCODE_HOME
done
