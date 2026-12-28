# SPDX-License-Identifier: MIT
"""Only the initial install uses adb. All upgrades go through PackageInstaller."""
import pathlib
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from feed import PORT, serve

PKG = "org.example.updatesmoke"
ROOT = pathlib.Path(sys.argv[1])


def adb(*args):
    return subprocess.check_output(["adb", *args], text=True, timeout=40)


def wait_for(test, description, seconds=70):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if test():
            return
        time.sleep(1)
    raise RuntimeError(f"Timed out waiting for {description}")


def version(number):
    dump = adb("shell", "dumpsys", "package", PKG)
    return f"versionName={number}.0" in dump and f"versionCode={number} " in dump


def launch():
    adb("shell", "am", "force-stop", PKG)
    adb("logcat", "-c")
    print(adb("shell", "am", "start", "-W", "-n", PKG + "/org.qtproject.qt.android.bindings.QtActivity"), flush=True)


def expect(event):
    wait_for(lambda: event in adb("logcat", "-d", "-s", "UpdateSmoke:I"), event)


def tap_installer(labels):
    # Restrict input to an enabled system installer control, independent of DPI.
    adb("shell", "uiautomator", "dump", "/sdcard/window.xml")
    xml = adb("shell", "cat", "/sdcard/window.xml")
    for node in ET.fromstring(xml).iter("node"):
        if (node.get("package") not in ("com.android.packageinstaller", "com.google.android.packageinstaller")
                or node.get("text", "").lower() not in labels or node.get("enabled") != "true"):
            continue
        x, y, right, bottom = map(int, re.findall(r"\d+", node.get("bounds")))
        adb("shell", "input", "tap", str((x + right) // 2), str((y + bottom) // 2))
        return True
    return False


def run():
    adb("reverse", f"tcp:{PORT}", f"tcp:{PORT}")
    adb("install", str(ROOT / "1.apk"))
    if not version(1):
        raise RuntimeError("Incorrect baseline")
    adb("shell", "appops", "set", PKG, "REQUEST_INSTALL_PACKAGES", "allow")
    for case, event in [("signature", "signature verification failed"),
                        ("digest", "SHA-256 mismatch"),
                        ("foreign", "APK verification failed"),
                        ("cancel", "Installation cancelled"),
                        ("upgrade", "No updates available")]:
        print("Running", case, flush=True)
        asset = ROOT / ("other.apk" if case == "foreign" else "2.apk")
        with serve(ROOT, asset, "android-arm64", case) as requests:
            launch()
            expect("launch 1.0 " + ("fresh" if case == "signature" else "retained"))
            if case in ("cancel", "upgrade"):
                expect("Ready to install")
                labels = ["cancel"] if case == "cancel" else ["update", "install"]
                wait_for(lambda: tap_installer(labels), str(labels))
            if case == "upgrade":
                # PackageManager exposes the new version before the installer finishes.
                expect("package replaced")
                wait_for(lambda: version(2), "installed version 2")
                launch()
                expect("launch 2.0 retained")
            expect(event)
            if not version(2 if case == "upgrade" else 1):
                raise RuntimeError(f"Unexpected installed version after {case}")
            if requests.count("/update.apk") != (0 if case == "signature" else 1):
                raise RuntimeError(f"Unexpected package requests: {requests}")
            print("PASS", case, requests, flush=True)


try:
    run()
except Exception:
    subprocess.run(["adb", "logcat", "-d", "-s", "UpdateSmoke:I", "AndroidRuntime:E", "ActivityTaskManager:I", "Qt:W", "qt.network.ssl:W"])
    subprocess.run(["adb", "logcat", "-d", "-t", "150"])
    subprocess.run(["adb", "shell", "cat", "/sdcard/window.xml"])
    raise
