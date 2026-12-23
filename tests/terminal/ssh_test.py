# SPDX-License-Identifier: MIT
"""Exercise the installed client through a real SSH PTY and a surviving tmux server."""
import os
import pty
import select
import signal
import subprocess
import termios
import time
from contextlib import contextmanager
from pathlib import Path

from fixture_server import start_server


home = Path.home()
mux = ["tmux", "-S", home / "mux"]


def pane(field):
    return subprocess.check_output(mux + ["display-message", "-p", "-t", "check", field]).strip()


@contextmanager
def attach(columns):
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (30, columns))
    cmd = ["ssh", "-F", "/dev/null", "-tt", "-i", home / "key", "-o", "BatchMode=yes",
           "-o", "IdentitiesOnly=yes", "-o", "StrictHostKeyChecking=yes",
           "-o", f"UserKnownHostsFile={home}/known", "-p", "2222", "terminal-test@127.0.0.1"]
    child = subprocess.Popen(cmd, stdin=slave, stdout=slave, start_new_session=True)
    try:
        def expect(marker):
            # Read slowly and in small chunks. Never log the captured screen.
            deadline = time.monotonic() + 10
            received = bytearray()
            while time.monotonic() < deadline:
                if child.poll() is not None:
                    raise AssertionError(("SSH exited", child.returncode))
                if select.select([master], [], [], .1)[0]:
                    received.extend(os.read(master, 512))
                    if marker in received:
                        return
                    time.sleep(.003)
            raise AssertionError(("Missing SSH output", marker, len(received)))

        yield master, expect, child
    finally:
        if child.poll() is None:
            child.kill()
        child.wait()
        os.close(slave)
        os.close(master)


server = start_server("send")
try:
    server.release.set()
    with attach(176) as (tty, expect, ssh):
        expect(b"Password")
        os.write(tty, f"http://127.0.0.1:{server.server_port}\rsynthetic\rtest-value\r".encode())
        expect(b"unencrypted")
        os.write(tty, b"y")
        expect(b"Signed in")
        os.write(tty, b"\x1bOR")
        expect(b"FixtureTown")
        os.write(tty, b"/fixture\r")
        expect(b"RootBeacon")
        # Opening a conversation leaves the timeline without a selection.
        os.write(tty, b"jt")
        expect(b"ThreadBeacon")
        os.write(tty, b"iDraftBeacon")
        expect(b"DraftBeacon")
        original = pane("#{pane_id}:#{pane_pid}")
        ssh.kill()  # Connection loss, without a tmux detach command.

    for _ in range(100):
        if pane("#{session_attached}") == b"0":
            break
        time.sleep(.05)
    else:
        raise AssertionError("SSH client remained attached")
    assert not server.sent and not server.read_mark.is_set()
    with attach(80) as (tty, expect, ssh):
        expect(b"DraftBeacon")
        assert pane("#{pane_id}:#{pane_pid}") == original
        for _ in range(100):
            if pane("#{pane_width}") == b"80":
                break
            time.sleep(.03)
        assert pane("#{pane_width}") == b"80"
        termios.tcsetwinsize(tty, (30, 176))
        # The local PTY has no controlling session to deliver SIGWINCH.
        ssh.send_signal(signal.SIGWINCH)
        for _ in range(100):
            if pane("#{pane_width}") == b"176":
                break
            time.sleep(.03)
        assert pane("#{pane_width}") == b"176"
        os.write(tty, b"\x0c")
        expect(b"RootBeacon")
        os.write(tty, b"End\x1bOS")
        assert server.created.wait(5), "reply was not submitted"
        expect(b"Queued")
        os.write(tty, b"\x1b[21~")
        assert ssh.wait(timeout=6) == 0
    assert len(server.sent) == 1 and not server.read_mark.is_set()
    post = server.sent[0]
    assert post["channel_id"] == "c" * 26 and post["root_id"] == "r" * 26
    assert post["message"] == "DraftBeaconEnd"
finally:
    server.shutdown()
    server.server_close()
