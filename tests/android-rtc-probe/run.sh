#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
port=''
instrument=''
cleanup() {
    adb logcat -b all -d > build-rtc/logcat.log || true
    adb shell dumpsys activity exit-info > build-rtc/exit-info.log || true
    adb shell dumpsys meminfo > build-rtc/meminfo.log || true
    grep -Ei 'lmkd|lowmemorykiller|am_kill|am_crash|Fatal signal|renderer.*(crash|terminated)|out of memory' build-rtc/logcat.log | tail -n 60 || true
    adb shell dumpsys media.audio_flinger > build-rtc/audio.log || true
    grep -Ei 'MatterLeastRtcProbe|AudioRecord|AudioFlinger|AudioTrack|AudioPolicy|NotReadableError|chromium.*(audio|error)' build-rtc/logcat.log | tail -n 80 || true
    if [[ -n "$port" ]]; then adb forward --remove "tcp:$port" || true; fi
    adb shell am force-stop io.github.ri0n.matterleast || true
    if [[ -n "$instrument" ]]; then kill "$instrument" 2>/dev/null || true; fi
}
trap cleanup EXIT
adb shell dumpsys webviewupdate | tee build-rtc/webview.log
adb install --no-incremental -g build-rtc/probe.apk
adb logcat -c
# Wait for the newly booted guest to settle before opening Chromium.
adb shell dumpsys meminfo | head -n 12 || true
sleep 5
adb shell am instrument -w io.github.ri0n.matterleast/.RtcProbeTest > build-rtc/result.log 2>&1 &
instrument=$!
for i in $(seq 1 60); do
    kill -0 "$instrument" || { cat build-rtc/result.log; exit 1; }
    if adb logcat -d -s MatterLeastRtcProbe:I | grep -F RTC_WEBVIEW_READY >/dev/null; then
        pid=$(adb shell pidof io.github.ri0n.matterleast | tr -d '\r')
        port=$(adb forward tcp:0 "localabstract:webview_devtools_remote_$pid")
        if curl --fail --silent "http://127.0.0.1:$port/json" > build-rtc/devtools.log; then break; fi
        adb forward --remove "tcp:$port"
        port=''
    fi
    sleep 1
done
test -n "$port"
RTCD_VIDEO=1 RTCD_WEBVIEW_PORT="$port" /usr/bin/python3 tests/webrtc/rtcd_conference_poc.py | tee build-rtc/conference.log
wait "$instrument"
cat build-rtc/result.log
grep -F 'result=RTC_PROBE_PASS' build-rtc/result.log
