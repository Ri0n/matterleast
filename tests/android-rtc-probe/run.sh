#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
diagnostics() {
    adb logcat -d > build-rtc/logcat.log || true
    adb shell dumpsys media.audio_flinger > build-rtc/audio.log || true
    grep -Ei 'MatterLeastRtcProbe|AudioRecord|AudioFlinger|AudioTrack|AudioPolicy|NotReadableError|chromium.*(audio|error)' build-rtc/logcat.log | tail -n 80 || true
}
trap diagnostics EXIT
adb shell dumpsys webviewupdate | tee build-rtc/webview.log
adb install -g build-rtc/probe.apk
adb logcat -c
timeout 180 adb shell am instrument -w io.github.ri0n.matterleast/.RtcProbeTest | tee build-rtc/result.log
grep -F 'result=RTC_PROBE_PASS' build-rtc/result.log
grep -F 'audio_cleanup=PASS' build-rtc/result.log
grep -F 'video_cleanup=PASS' build-rtc/result.log
