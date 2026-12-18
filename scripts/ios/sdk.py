# SPDX-License-Identifier: MIT
"""Hash SDK files and symlink targets independently of archive metadata."""
import hashlib
import json
import os
from pathlib import Path
import sys
from collections import Counter


def manifest(root):
    result = {}
    for p in root.rglob("*"):
        name = p.relative_to(root).as_posix()
        if p.is_symlink():
            result[name] = "link:" + hashlib.sha256(os.fsencode(os.readlink(p))).hexdigest()
        elif p.is_file():
            result[name] = hashlib.sha256(p.read_bytes()).hexdigest()
    if "usr/lib/libSystem.tbd" not in result:
        raise SystemExit("Missing libSystem.tbd")
    return result


files = manifest(Path(sys.argv[1]))
data = json.dumps(files, sort_keys=True, separators=(",", ":")).encode()
digest = hashlib.sha256(data).hexdigest()
print(len(files), "entries, SHA-256", digest)
if sys.argv[2] == "write":
    Path(sys.argv[3]).write_bytes(data)
elif sys.argv[2] == "check":
    if digest != sys.argv[3]:
        raise SystemExit("Unexpected SDK digest")
elif sys.argv[2] == "compare":
    ref = json.loads(Path(sys.argv[3]).read_bytes())
    changed = sorted(k for k in files.keys() & ref.keys() if files[k] != ref[k])
    print("Identical", len(files.keys() & ref.keys()) - len(changed))
    for label, paths in (("changed", changed), ("missing", sorted(ref.keys() - files.keys())),
                         ("extra", sorted(files.keys() - ref.keys()))):
        print(label, len(paths), Counter(Path(k).suffix for k in paths).most_common(12))
        print(*paths[:8], sep="\n")
        Path(label + ".txt").write_text("\n".join(paths))
    if files != ref:
        raise SystemExit("SDK differs from Xcode")
else:
    raise SystemExit("Expected write, check or compare")
