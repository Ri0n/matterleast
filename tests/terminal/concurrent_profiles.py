# SPDX-License-Identifier: MIT
"""Run only inside storage_test.sh's disposable home."""
import json
import os
from pathlib import Path
import pty
import subprocess
import sys
import termios
import time

probe, client = sys.argv[1:]
data = Path(os.environ["XDG_DATA_HOME"])
cache = Path(os.environ["XDG_CACHE_HOME"])
env = dict(os.environ, TERM="xterm-256color", LC_ALL="C.UTF-8")
owners = {}
desktop = Path("matterleast/MatterLeast")
other = Path("matterleast-tui/MatterLeastTui-lab-a")
target = Path("matterleast-tui/MatterLeastTui-default")
old = time.time() - 9 * 86400


def start(name):
    child = subprocess.Popen([probe], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             env=dict(env, ML_PROFILE=name, ML_ACTION="read", ML_HOLD_LOCK="1"))
    owners[name] = child
    for line in child.stdout:
        if line.strip() == b"PROFILE_READY":
            return
        sys.stdout.buffer.write(line)
    raise RuntimeError(f"{name} failed to acquire its profile")


def stop(name):
    child = owners[name]
    output, _ = child.communicate(b"q", timeout=10)
    assert child.returncode == 0, output
    del owners[name]


def launch(expected, *args):
    master, slave = pty.openpty()
    try:
        before = termios.tcgetattr(slave)
        run = subprocess.run([client, *args], stdin=slave, stdout=slave,
                             stderr=subprocess.PIPE, timeout=5, env=env)
        assert run.returncode == expected, run
        assert termios.tcgetattr(slave) == before
        assert b"\x1b" not in run.stderr
    finally:
        os.close(master)
        os.close(slave)


def seed(path, content=b"synthetic"):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content)
    os.utime(path, (old, old))
    return path


def imported(root, filename):
    return seed(data / root / "imported-attachments/00000000-0000-4000-8000-000000000001" / filename)


def legacy(root):
    return [seed(cache / root / "post-cache" / f"posts-encrypted-v{v}.sqlite3{suffix}")
            for v in (1, 2) for suffix in ("", "-wal", "-shm")]


def durable(root):
    files = []
    for folder, field in (("drafts", "drafts"), ("outbox", "posts")):
        attachment = imported(root, folder)
        record = {"version": 2, field: [{"attachment_paths": [str(attachment)]}]}
        files.extend([attachment, seed(data / root / folder / "probe.json", json.dumps(record).encode())])
    return files


try:
    start("desktop")
    start("lab-a")
    controls = durable(target)
    for root in (desktop, other):
        controls.extend([*durable(root), *legacy(root)])
    other_orphan = imported(other, "old")
    controls.extend([other_orphan, imported(desktop, "old")])
    original = {path: path.read_bytes() for path in controls}
    orphan = imported(target, "old")
    obsolete = legacy(target)
    start("default")
    assert not orphan.exists()
    if env.get("ML_TEST_KEYRING") == "1":
        assert not any(path.exists() for path in obsolete)

    # A contending process must never run cleanup, even with an ancient lock.
    lock = data / target / "instance.lock"
    os.utime(lock, (old, old))
    orphan = imported(target, "late")
    launch(4)
    launch(4, "--profile", "lab-a")
    assert orphan.exists()
    # A PTY without a controlling session fails only after acquiring its own lock.
    launch(1, "--profile", "free")
    stop("default")
    assert not lock.exists()
    assert subprocess.run([probe], env=dict(env, ML_PROFILE="default", ML_ACTION="remove"),
                          timeout=15).returncode == 0
    assert not orphan.exists()
    assert all(path.read_bytes() == content for path, content in original.items())
    owners["lab-a"].kill()
    owners.pop("lab-a").wait(timeout=5)
    # Qt may reclaim a dead PID, but must never reclaim a merely old lock.
    start("lab-a")
    assert not other_orphan.exists()
    del original[other_orphan]
    stop("lab-a")
    stop("desktop")
    assert all(path.read_bytes() == content for path, content in original.items())

    (data / target.parent / "MatterLeastTui-alias").symlink_to(data / desktop)
    launch(5, "--profile", "alias")
    assert all(path.read_bytes() == content for path, content in original.items())
finally:
    for child in owners.values():
        child.kill()
        child.wait()
