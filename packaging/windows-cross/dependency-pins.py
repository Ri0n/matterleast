#!/usr/bin/env python3
"""Read the Windows build's exact source pins without copying app sources."""
import json
import re
import sys
from pathlib import Path

source = Path(sys.argv[1])
lock = json.loads((source / "dependencies.lock.json").read_text())
pins = {name: lock[name]["commit"] for name in ("qca", "qtkeychain")}
# Qite is pinned directly in the app's FetchContent declaration (as in PPA).
cmake = (source / "CMakeLists.txt").read_text()
match = re.search(r"FetchContent_Declare\(matterleast_qite\s+GIT_REPOSITORY\s+\S+\s+GIT_TAG\s+([0-9a-f]{40})\s*\)", cmake)
if not match:
    sys.exit("Cannot resolve the exact Qite source revision")
pins["qite"] = match.group(1)
if any(not re.fullmatch(r"[0-9a-f]{40}", value) for value in pins.values()):
    sys.exit("All dependency revisions must be exact Git commits")
print(json.dumps(pins, sort_keys=True))
