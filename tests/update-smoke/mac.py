# SPDX-License-Identifier: MIT
"""Drive the real DMG preparation, detached swap, launch and rollback."""
import pathlib
import platform
import subprocess
import sys
import time
from feed import serve

root = pathlib.Path(sys.argv[1]).resolve()
for case in ("rollback", "upgrade"):
    folder = root / ("installed " + case)
    bundle = folder / "MatterLeast.app"
    events = folder / "events"
    folder.mkdir()
    subprocess.run(["ditto", root / "1/MatterLeast.app", bundle], check=True)
    original = bundle.stat().st_ino
    with serve(root, root / f"{case}.dmg", "macos-" + platform.machine(), case) as requests:
        subprocess.run([bundle / "Contents/MacOS/MatterLeast"], timeout=100, check=True)
        deadline = time.monotonic() + 105
        while time.monotonic() < deadline:
            log = events.read_text()
            if case == "rollback" and "rollback relaunched" in log:
                break
            if case == "upgrade" and "launch 2.0 retained" in log and not list(folder.glob(".matterleast-*")):
                break
            time.sleep(0.5)
        else:
            raise RuntimeError(f"No confirmed {case}: {log}, requests={requests}")
        assert requests == ["/feed.json", "/feed.json.sig", "/update.dmg"], requests
        assert log.startswith("launch 1.0 fresh\nlaunch 2.0 retained\n"), log
        assert (original == bundle.stat().st_ino) == (case == "rollback")
        version = subprocess.check_output(["plutil", "-extract", "CFBundleShortVersionString",
                                           "raw", bundle / "Contents/Info.plist"], text=True).strip()
        assert version == ("1.0" if case == "rollback" else "2.0"), version
        if case == "rollback":
            assert "forced early exit\nlaunch 1.0 retained" in log, log
        print(f"PASS {case}: {version}\n{log}", flush=True)
