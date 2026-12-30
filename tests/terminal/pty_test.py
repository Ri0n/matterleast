# SPDX-License-Identifier: MIT
import fcntl
import os
import pty
import select
import signal
import struct
import subprocess
import sys
import termios
import time
import tempfile
from pathlib import Path

from fixture_server import start_server

restart_only = sys.argv[1] == "--restart"
if restart_only:
    client = sys.argv[2]
else:
    probe, client, stream_fixture = sys.argv[1:]
env = dict(os.environ, TERM="xterm-256color", LC_ALL="C.UTF-8")
for key in ("DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM"):
    env.pop(key, None)


def resize(fd, rows, cols):
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))


def controlling_tty():
    os.setsid()
    fcntl.ioctl(0, termios.TIOCSCTTY, 0)


def exercise(terminate):
    master, slave = pty.openpty()
    before = termios.tcgetattr(slave)
    flags = fcntl.fcntl(slave, fcntl.F_GETFL)
    resize(slave, 24, 80)
    child = subprocess.Popen([probe], stdin=slave, stdout=slave, stderr=slave if terminate else subprocess.PIPE,
                             env=env, preexec_fn=controlling_tty)

    def wait_for(marker):
        data = bytearray()
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            if select.select([master], [], [], 0.05)[0]:
                data.extend(os.read(master, 16384))
                assert b"Stray" not in data
                if b"\x1b[5n" in data:
                    os.write(master, b"\x1b[0n")
                    data[:] = data.replace(b"\x1b[5n", b"")
                if marker and marker in data:
                    return
            if child.poll() is not None:
                if not marker:
                    return
                break
        raise AssertionError((marker, child.poll(), data[-250:],
                              child.stderr.read() if child.stderr and child.poll() is not None else b""))

    try:
        wait_for(b"Ready")
        assert not termios.tcgetattr(slave)[3] & termios.ECHO
        if terminate:
            child.terminate()
        else:
            for part in ("Я".encode()[:1], "Я".encode()[1:]):
                os.write(master, part)
                time.sleep(0.005)
            wait_for(b"Unicode")
            for part in (b"\x1b[20", b"0~x\n", b":quit\x1b[201~"):
                os.write(master, part)
                time.sleep(0.005)
            wait_for(b"Pasted")
            os.write(master, b"\x13")
            wait_for(b"Control")
            resize(slave, 27, 91)
            wait_for(b"Resized")
            os.write(master, b"b")
            time.sleep(0.1)
            wait_for(b"Drained")
            os.write(master, b"\x1b")
        wait_for(None)
        assert child.wait(timeout=2) == 0
        if child.stderr:
            assert b"StrayErr" in child.stderr.read()
        assert termios.tcgetattr(slave) == before
        assert fcntl.fcntl(slave, fcntl.F_GETFL) == flags
    finally:
        if child.poll() is None:
            child.kill()
            child.wait()
        os.close(master)
        os.close(slave)


def exercise_client(home, mode):
    master, slave = pty.openpty()
    before = termios.tcgetattr(slave)
    flags = fcntl.fcntl(slave, fcntl.F_GETFL)
    resize(slave, 24, 110)
    local = dict(env, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CONFIG_HOME=home + "/config",
                 XDG_CACHE_HOME=home + "/cache", DBUS_SESSION_BUS_ADDRESS="unix:path=" + home + "/absent")
    if mode == "browse":
        local["TZ"] = "JST-9"  # Fixture epoch 1700000000 is 07:13 local time.
    args = [client, "--language", "ru", "--no-color"] if mode == "russian" else [client]
    if mode == "local_session":
        args += ["--profile", "lab-a"]
    if mode == "restart":
        local["DBUS_SESSION_BUS_ADDRESS"] = env["DBUS_SESSION_BUS_ADDRESS"]
        args += ["--profile", "restart"]
    child = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=subprocess.PIPE,
                             env=local, preexec_fn=controlling_tty)
    transcript = bytearray()
    server = None
    stream = None

    def stream_line():
        assert select.select([stream.stdout], [], [], 6)[0], "missing WebSocket fixture event"
        return stream.stdout.readline().strip()

    def wait(marker, repeat_input=None):
        repaint = mode in ("login", "tall") and marker and not repeat_input
        offset = len(transcript)
        deadline = time.monotonic() + 5
        next_input = 0
        while time.monotonic() < deadline:
            now = time.monotonic()
            if repeat_input and now >= next_input:
                os.write(master, repeat_input)
                next_input = now + 0.003
            if select.select([master], [], [], next_input - now if repeat_input else 0.05)[0]:
                chunk = os.read(master, 16384)
                transcript.extend(chunk)
                if b"\x1b[5n" in chunk:
                    os.write(master, b"\x1b[0n")
                if marker and marker in transcript[offset:]:
                    return
            elif repaint and len(transcript) > offset:
                # Termpaint can skip unchanged cells inside prompts or help labels.
                # Ask for a full frame once before timing out on a split marker.
                repaint = False
                os.write(master, b"\x0c")
            elif child.poll() is not None:
                if not marker:
                    return
                break
        seen = [hint for hint in (b"Thread", b"Channel", b"INSERT", b"Draft", b"Memory", b"Reply",
                                  b"Write", b"Queued", b"Files", b"commands", b"Import", b"failed", b"Other draft", b"Cannot save")
                if hint in transcript[offset:]]
        raise AssertionError((mode, marker, child.poll(), len(transcript), seen,
                              sorted(server.routes) if server and server.browse else []))

    def restart_client():
        nonlocal master, slave, child, before, flags
        os.close(master)
        os.close(slave)
        master, slave = pty.openpty()
        before = termios.tcgetattr(slave)
        flags = fcntl.fcntl(slave, fcntl.F_GETFL)
        resize(slave, 24, 110)
        server.identity.clear()
        child = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=subprocess.PIPE,
                                 env=local, preexec_fn=controlling_tty)
        wait(b"FixtureTown")
        assert server.identity.wait(4)

    try:
        wait("Пароль".encode() if mode == "russian" else b"Cannot load" if mode == "invalid" else b"Password")
        assert not termios.tcgetattr(slave)[3] & termios.ECHO
        if mode in ("login", "local_session", "cancel", "pending", "switch", "browse", "sidebar", "tall", "send", "read", "open_read", "restart", "expired", "outage", "reconnect", "split_read", "long_read", "neighbors", "files"):
            server = start_server(mode)
            if mode in ("outage", "reconnect"):
                stream = subprocess.Popen([stream_fixture], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
                server.client_config["WebsocketURL"] = f"ws://127.0.0.1:{int(stream_line())}"
            url = f"http://127.0.0.1:{server.server_port}".encode()
            os.write(master, url + b"\rsynthetic\r\x1b[Cprivate-test-value\r")
            wait(b"unencrypted")
            assert not server.identity.is_set()
            os.write(master, b"y")
            wait(b"Signing")
            assert server.identity.wait(4)
            if mode in ("login", "local_session", "switch", "browse", "sidebar", "tall", "send", "read", "open_read", "restart", "expired", "outage", "reconnect", "split_read", "long_read", "neighbors", "files"):
                server.release.set()
                wait(b"Signed in")
                if mode == "local_session":
                    if b"s Remember session" not in transcript:
                        wait(b"s Remember session")
                    location = Path(home) / "config/matterleast-tui/MatterLeastTui-lab-a/sessions"
                    os.write(master, b"s")
                    wait(b"host ID")
                    os.write(master, b"\r")
                    wait(b"s Remember session")
                    assert not list(location.glob("*"))
                    os.write(master, b"s")
                    wait(b"host ID")
                    os.write(master, b"y")
                    wait(b"Session saved locally")
                    saved, = location.iterdir()
                    assert saved.stat().st_mode & 0o077 == 0
                    assert b"private-test-value" not in saved.read_bytes()
                    os.write(master, b"\x1b[21~")
                    wait(None)
                    assert child.wait(timeout=3) == 0
                    assert b"private-test-value" not in child.stderr.read()
                    restart_client()
                    os.write(master, b"\x1bOQ")
                    wait(b"Enter Open")
                    os.write(master, b"l")
                    wait(b"Press y")
                    os.write(master, b"y")
                    deadline = time.monotonic() + 4
                    while saved.exists() and time.monotonic() < deadline:
                        time.sleep(0.02)
                    assert not saved.exists()
                elif mode == "restart":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    os.write(master, b"jt")
                    wait(b"ThreadBeacon")
                    os.write(master, b":theme bubble\r")
                    wait(b"Setting saved")
                    os.write(master, b"iLocalOnlyBeacon")
                    wait(b"LocalOnlyBeacon")
                    wait(b"Saved locally")
                    assert not server.sent and not server.drafts
                    child.kill()
                    child.wait()
                    restart_client()
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    os.write(master, b"jt")
                    wait(b"ThreadBeacon")
                    # Verify the actual rendered theme, not just the settings file.
                    start = len(transcript)
                    os.write(master, b"\x0c")
                    wait(b"Backspace Back")
                    frame = transcript[start:]
                    assert "┌".encode() in frame and "┘".encode() in frame, "Bubble theme lost on restart"
                    os.write(master, b"i")
                    wait(b"LocalOnlyBeacon")
                    assert not server.sent and not server.drafts
                    os.write(master, b"End\x1bOS")
                    wait(b"Queued")
                    assert server.created.wait(4)
                    assert len(server.sent) == 1 and server.sent[0]["root_id"] == "r" * 26
                    assert server.sent[0]["message"] == "LocalOnlyBeaconEnd"
                elif mode == "expired":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    server.deny_pin = True
                    server.identity.clear()
                    os.write(master, b"j:pin\r")
                    assert server.identity.wait(4), "endpoint rejection not verified"
                    wait(b"Action failed")
                    os.write(master, b"\x0c")
                    wait(b"RootBeacon")
                    server.identity.clear()
                    server.expired = True
                    os.write(master, b":pin\r")
                    assert server.identity.wait(4)
                    wait(b"Sign in again")
                    os.write(master, b"e")
                    wait(b"Password")
                    server.expired = False
                    server.identity.clear()
                    os.write(master, b"\x1b[Cprivate-test-value\r")
                    wait(b"unencrypted")
                    os.write(master, b"y")
                    assert server.identity.wait(4)
                    wait(b"Signed in")
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    assert not server.sent
                elif mode == "outage":
                    assert stream_line() == b"challenge"
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    os.write(master, b"jt")
                    wait(b"ThreadBeacon")
                    os.write(master, b"iOfflineDraft")
                    wait(b"OfflineDraft")
                    port = server.server_port
                    config = server.client_config
                    server.shutdown()
                    server.server_close()
                    stream.stdin.write(b"o")
                    wait(b"Retrying")
                    os.write(master, b"End\x1bOS")
                    wait(b"Queued")
                    os.write(master, b"\x0c")
                    wait(b"Waiting to retry")
                    assert not server.attempts
                    server = start_server(mode, port)
                    server.client_config = config
                    server.release.set()
                    stream.stdin.write(b"r")
                    assert stream_line() == b"listening"
                    os.write(master, b":reconnect\r")
                    assert stream_line() == b"challenge"
                    stream.stdin.write(b"h")
                    wait(b"Live")
                    assert server.created.wait(10)
                    assert len(server.attempts) == len(server.sent) == 1
                    assert server.sent[0]["message"] == "OfflineDraftEnd"
                    assert server.sent[0]["root_id"] == "r" * 26
                elif mode == "reconnect":
                    assert stream_line() == b"challenge"
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    os.write(master, b"jt")
                    wait(b"ThreadBeacon")
                    os.write(master, b"iDraftBeacon")
                    wait(b"DraftBeacon")
                    stream.stdin.write(b"d")
                    wait(b"Retrying")
                    os.write(master, b"More")
                    assert stream_line() == b"challenge"  # Automatic retry.
                    # Drain draft edits queued before the handshake before inspecting a full redraw.
                    wait(b"Connecting")
                    os.write(master, b"\x0c")
                    start = len(transcript)
                    wait(b"DraftBeaconMore")
                    assert b"Connecting" in transcript[start:], "missing pending stream status"
                    assert b"Live" not in transcript[start:], "stream shown live before hello"
                    assert not server.sent and not server.read_mark.is_set()
                    assert b"Other draft" not in transcript[start:], "own draft acknowledgement caused conflict"
                    stream.stdin.write(b"h")  # Resume the same event sequence.
                    wait(b"Live")
                    os.write(master, b"\x1b")
                    wait(b"\x1b[5n")
                    wait(b"Write")
                    stream.stdin.write(b"d")
                    wait(b"Retrying")
                    os.write(master, b":reconnect\r")
                    assert stream_line() == b"challenge"
                    stream.stdin.write(b"h")  # New stream triggers HTTP reconciliation.
                    wait(b"Live")
                    os.write(master, b"i")
                    wait(b"DraftBeaconMore")
                    assert not server.attempts
                    # The first request is rejected before admission. Only the shared outbox
                    # may retry it, with the same wire identity and thread destination.
                    server.reject_next_post = True
                    os.write(master, b"\x1bOS")
                    wait(b"Queued")
                    assert server.created.wait(10)
                    assert len(server.attempts) == 2
                    original, retry = server.attempts
                    assert original["pending_post_id"] and original["pending_post_id"] == retry["pending_post_id"]
                    for key in ("message", "root_id", "channel_id"):
                        assert original[key] == retry[key]
                    assert len(server.sent) == 1
                    post = server.sent[0]
                    assert post["root_id"] == "r" * 26 and post["channel_id"] == "c" * 26
                    assert post["message"] == "DraftBeaconMore"
                    assert not server.read_mark.is_set()
                elif mode == "split_read":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r?")
                    wait(b"Navigation shortcuts")
                    os.write(master, b"?")
                    wait(b"RootBeacon")
                    os.write(master, b"jti")
                    wait(b"INSERT")

                    def resident_kib():
                        for line in Path(f"/proc/{child.pid}/status").read_text().splitlines():
                            if line.startswith("VmRSS:"):
                                return int(line.split()[1])
                        raise AssertionError("missing RSS")

                    baseline = resident_kib()
                    for _ in range(6):
                        resize(slave, 30, 176)
                        wait(b"INSERT")
                        resize(slave, 24, 80)
                        wait(b"INSERT")
                    assert resident_kib() - baseline < 32 * 1024, "resize memory growth exceeded 32 MiB"
                    assert not server.read_mark.wait(0.35), "background channel marked read"
                    assert not server.sent
                elif mode == "open_read":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    if b"AuthorBeacon" not in transcript:
                        wait(b"AuthorBeacon")
                    assert server.read_mark.wait(4), "cold open did not acknowledge visible tail"
                elif mode == "files":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    os.write(master, b"a")
                    wait(b"1 Threads")
                    os.write(master, b"\x1b")
                    wait(b"\x1b[5n")
                    wait(b"RootBeacon")
                    sample = Path(home) / "tiny fixture.txt"
                    sample.write_bytes(b"fixture-bytes")
                    os.write(master, b":attach " + os.fsencode(sample) + b"\r")
                    wait(b"1 files")
                    sample.unlink()
                    assert not hasattr(server, "uploaded")
                    os.write(master, b"WithFile\x1bOS")
                    wait(b"Queued")
                    assert server.created.wait(4)
                    assert server.uploaded and server.sent[0]["file_ids"] == ["f" * 26]
                    assert server.sent[0]["message"] == "WithFile"
                elif mode == "long_read":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    # Settle the cold timeline at the end without foreground evidence.
                    os.write(master, b"\x1b[O/fixture\rG")
                    wait(b"TailBeacon")
                    os.write(master, b"\x1b[Igg")
                    wait(b"TopBeacon")
                    os.write(master, b"m")
                    assert not server.read_mark.wait(0.35), "top of oversized post marked read"
                    os.write(master, b"G")
                    wait(b"TailBeacon")
                    assert server.read_mark.wait(4), "measured bottom did not mark read"
                elif mode == "read":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    # Overlay cancels the cold-open intent before any paint.
                    os.write(master, b"/fixture\r?")
                    wait(b"Navigation shortcuts")
                    os.write(master, b"?")
                    wait(b"RootBeacon")
                    assert not server.read_mark.wait(0.25)
                    os.write(master, b"\x1b[Om")
                    assert not server.read_mark.wait(0.25)
                    # Keep draining the terminal through both full repaints. An
                    # unwritten frame cannot grant read permission.
                    os.write(master, b"\x1b[I")
                    wait(b"Write")
                    resize(slave, 18, 84)
                    wait(b"Write")
                    assert not server.read_mark.wait(0.25)
                    os.write(master, b"m")
                    assert server.read_mark.wait(4), "missing visible read"
                    assert server.view_requests == [("/api/v4/channels/members/me/view",
                        {"channel_id": "c" * 26, "collapsed_threads_supported": True})]
                elif mode == "neighbors":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"AfterBeacon")
                    os.write(master, b"gg")
                    wait(b"BeforeBeacon")
                    os.write(master, b"j")
                    wait("▌".encode())
                    os.write(master, b"\x1b[B\x0c")
                    wait(b"TopBeacon")
                    os.write(master, b"\x1b[B")
                    wait(b"AfterBeacon")
                    os.write(master, b"k")
                    wait(b"TopBeacon")
                    os.write(master, b"j")
                    wait(b"AfterBeacon")
                elif mode == "sidebar":
                    resize(slave, 16, 72)
                    wait(b"F3 Channels")
                    os.write(master, b"\x1bOR")
                    wait(b"Room00")
                    os.write(master, b"gg\x0c")
                    wait("█".encode())
                    os.write(master, b"\x1b[6~\x0c")
                    wait(b"Room16")
                    os.write(master, b"\x1b[5~\x0c")
                    wait(b"Room00")
                    os.write(master, b"\x1b[<0;72;14M\x1b[<0;72;14m")
                    wait(b"Room59")
                    os.write(master, b"gg")
                    wait(b"Room00")
                    resize(slave, 20, 110)
                    wait(b"Open a conversation")
                    os.write(master, b"\x04\x0c")  # Ctrl+D
                    wait(b"Room16")
                    os.write(master, b"\x15\x0c")  # Ctrl+U
                    wait(b"Room00")
                    os.write(master, b"G")
                    wait(b"Room59")
                    assert not server.read_mark.is_set()
                elif mode == "tall":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"\x0c")
                    wait(b"F2 Servers")
                    os.write(master, b"\x1b[<0;26;24M\x1b[<0;26;24m")
                    wait(b"Navigation shortcuts")
                    resize(slave, 12, 52)
                    wait(b"Scroll")
                    os.write(master, b"\x1b[6~")
                    wait(b"Open thread")
                    resize(slave, 24, 110)
                    wait(b"Write message")
                    os.write(master, b"?")
                    wait(b"FixtureTown")
                    os.write(master, b"\x07fixture\r")  # Ctrl+G
                    wait(b"TailBeacon")
                    os.write(master, b"\x1b[5~")
                    wait(b"PageBeacon")
                    os.write(master, b"gg")
                    wait(b"TopBeacon")
                    # Scrolling over a short sidebar must not move the timeline.
                    mark = len(transcript)
                    os.write(master, b"\x1b[<65;5;6M")
                    time.sleep(0.3)
                    os.write(master, b"\x0c")
                    wait(b"TopBeacon")
                    assert b"WheelBeacon" not in transcript[mark:]
                    os.write(master, b"\x1b[<65;60;6M")
                    wait(b"WheelBeacon")
                    # Return to the start while wheel pulses are still arriving
                    # faster than the 16 ms frame timer. No quiet period to coast.
                    wait(b"TopBeacon", repeat_input=b"\x1b[<64;60;6M")
                    os.write(master, b"G")
                    wait(b"TailBeacon")
                    assert not server.read_mark.is_set()
                elif mode == "send":
                    os.write(master, b"\x1bOR")
                    wait(b"FixtureTown")
                    os.write(master, b"/fixture\r")
                    wait(b"RootBeacon")
                    os.write(master, b"iChannelDraft")
                    wait(b"ChannelDraft")
                    os.write(master, b"\x1b")
                    wait(b"\x1b[5n")
                    wait(b"Write")
                    os.write(master, b":drafts\r")
                    wait(b"ChannelDraft")
                    os.write(master, b"\x1b")
                    wait(b"\x1b[5n")
                    wait(b"Write")
                    os.write(master, b"jt")
                    wait(b"ThreadBeacon")
                    # In the thread editor Backspace must delete the extra character.
                    os.write(master, b"iZ\x7f\x1b[200~jki\r\nReply\x1b[201~")
                    wait(b"Reply")
                    os.write(master, b"\x1b[A!\x7f\x1b[B")
                    resize(slave, 28, 180)
                    wait(b"Reply")
                    resize(slave, 24, 80)
                    wait(b"Reply")
                    assert not server.sent
                    os.write(master, b"\x1bOS")
                    wait(b"Queued")
                    assert server.created.wait(4)
                    server.created.clear()
                    os.write(master, b"\x1b")
                    wait(b"\x1b[5n")
                    wait(b"Channel")
                    os.write(master, b"i\x0c")
                    wait(b"ChannelDraft")
                    os.write(master, b"\x13\x13")
                    wait(b"Queued")
                    assert server.created.wait(4)
                    first, second = server.sent
                    assert first["root_id"] == "r" * 26 and not second.get("root_id")
                    assert first["message"] == "jki\nReply" and second["message"] == "ChannelDraft"
                    assert first["channel_id"] == second["channel_id"] == "c" * 26
                    assert first["pending_post_id"] != second["pending_post_id"]
                    # Both ACKs must retire their files. Block the private outbox
                    # directory in this disposable profile to fail admission.
                    outbox, = (p for p in Path(home).rglob("outbox") if p.is_dir())
                    deadline = time.monotonic() + 4
                    while any(outbox.iterdir()) and time.monotonic() < deadline:
                        time.sleep(0.02)
                    outbox.rmdir()
                    outbox.touch()
                    os.write(master, b"iKeepThisDraft\x1bOS")
                    wait(b"could not be queued")
                    assert len(server.sent) == 2
                    outbox.unlink()
                    os.write(master, b"\x1b")
                    wait(b"\x1b[5n")
                    wait(b"Write")
                    os.write(master, b"i")
                    wait(b"KeepThisDraft")
                    os.write(master, b"\x1b[21~")
                    wait(b"Unsaved local drafts")
                    assert not server.read_mark.is_set()
                elif mode == "browse":
                    os.write(master, b"\r")
                    wait(b"FixtureTown")
                    os.write(master, b"\x0c")
                    wait(b"Open a conversation")
                    os.write(master, b":sidebar 32\r")
                    wait(b"Setting saved")
                    os.write(master, b"\x0b")
                    wait(b"Switch channel")
                    os.write(master, b"fixturez\x7f\r")
                    wait(b"RootBeacon")
                    resize(slave, 24, 60)
                    wait(b"RootBeacon")
                    resize(slave, 24, 110)
                    wait(b"Replies 1")
                    # A passive repaint at the tail must never select a message.
                    def check_no_selection():
                        start = len(transcript)
                        os.write(master, b"\x0c")
                        wait(b"t Thread")
                        frame = transcript[start:]
                        assert b"RootBeacon" in frame and "▌".encode() not in frame

                    check_no_selection()
                    for scroll in (b"\x1b[<65;60;6M", b"\x1b[5~", b"\x1b[6~", b"G"):
                        os.write(master, b"k")
                        wait("▌".encode())
                        os.write(master, scroll)
                        time.sleep(0.25)
                        check_no_selection()
                    os.write(master, b":pin\r")
                    wait(b"Select a message")
                    os.write(master, b"j:pin\r")
                    wait(b"Action failed")
                    os.write(master, b"f")
                    wait(b"Hints:")
                    os.write(master, "ф".encode())
                    wait(b"ThreadBeacon")
                    # Inspect a complete repaint, including the last reply's footer.
                    start = len(transcript)
                    os.write(master, b"\x0c")
                    wait(b"Backspace Back")
                    frame = transcript[start:]
                    assert b"RootBeacon" in frame and b"ThreadBeacon" in frame
                    assert b"Replies" not in frame
                    assert frame.count(b"07:13") >= 2, "Expected HH:mm for thread root and reply"
                    resize(slave, 30, 176)
                    wait(b"Backspace Back")
                    start = len(transcript)
                    os.write(master, b"\x0c")
                    wait(b"Backspace Back")
                    frame = transcript[start:]
                    assert frame.count(b"RootBeacon") == 2, frame.count(b"RootBeacon")
                    assert b"Replies 1" in frame
                    assert b"ThreadBeacon" in frame
                    assert "┬".encode() in frame
                    resize(slave, 24, 110)
                    wait(b"Backspace Back")
                    os.write(master, b"\x7f")
                    wait(b"t Thread")  # The channel footer replaces Backspace Back.
                    resize(slave, 8, 39)
                    wait(b"Resize")
                    resize(slave, 12, 52)
                    wait(b"RootBeacon")
                    assert not server.read_mark.is_set()
                    assert b"\x1b]52;c;test" not in transcript
                elif mode == "switch":
                    os.write(master, b"a")
                    wait(b"Password")
                    # Plain uppercase, CSI u Shift+S, xterm Shift+K, shifted
                    # punctuation and UTF-8 must all reach the form as text.
                    os.write(master, url + b"\r\x1b[83;2ueCond\rprivate-test-valueJ"
                             + b"\x1b[27;2;75~\x1b[33;2u" + "Я\r".encode())
                    wait(b"unencrypted")
                    os.write(master, b"y")
                    wait(b"Signed in")
                    assert server.exact_credentials
                    os.write(master, b"\x1b[A\r")
                    wait(b"/ Filter")
                    assert b"synthetic" in transcript and b"second" in transcript
                else:
                    os.write(master, b"r")
                    wait(b"Enter Save")
                    os.write(master, b"rdlA\x7fLab\r")
                    wait(b"Renamed")
                    os.write(master, b"\x0c")
                    wait(b"rdlLab")
                    os.write(master, b"L")
                    wait(b"Server layout")
                    os.write(master, b"\taLabView\r")
                    wait(b"LabView")
                    os.write(master, b"\x1bOS")
                    wait(b"Layout saved")
                    os.write(master, b"d")
                    wait(b"Disconnected")
                    os.write(master, b"d")
                    wait(b"Already disconnected")
                    # Enter opens the selected workspace even while disconnected.
                    os.write(master, b"\r")
                    wait(b"/ Filter")
                    os.write(master, b":layout\r")
                    wait(b"Server layout")
                    os.write(master, b"\x1b")
                    wait(b"/ Filter")
                    os.write(master, b"\x1bOQ")
                    wait(b"Enter Open  F3 Channels")
                    os.write(master, b"e")
                    wait(b"Password")
                    os.write(master, b"\x1b")
                    wait(b"Enter Open")
                    # A PAT identifies the same user regardless of the typed login.
                    # The new record stays selected and can be repaired or removed.
                    os.write(master, b"a")
                    wait(b"Password")
                    os.write(master, url + b"\rduplicate-user\r\x1b[Cprivate-test-value\r")
                    wait(b"unencrypted")
                    os.write(master, b"y")
                    wait(b"already configured")
                    os.write(master, b"\x1b")
                    wait(b"x Remove")
                    offset = len(transcript)
                    os.write(master, b"e")
                    wait(b"Esc Back")
                    assert b"Password" in transcript[offset:] and b"********" not in transcript[offset:]
                    os.write(master, b"\x1b")
                    wait(b"x Remove")
                    os.write(master, b"x")
                    wait(b"Remove this account?")
                    os.write(master, b"y")
                    wait(b"Enter Open")
                    offset = len(transcript)
                    os.write(master, b"\x0c")
                    wait(b"Enter Open")
                    assert b"rdlLab" in transcript[offset:] and b"duplicate-user" not in transcript[offset:]
            elif mode == "cancel":
                os.write(master, b"\x1b")
                wait(b"Sign-in required")
                server.release.set()
            os.write(master, b"\x1b[21~")
        elif mode in ("invalid", "russian"):
            os.write(master, b"\x1b[21~")
        elif mode == "interactive":
            os.write(master, b"http://example.invalid\rsynthetic\r")
            os.write(master, b"\x1b[200~private-test-value\x1b[201~")
            wait(b"********")
            os.write(master, b"\r")
            wait(b"unencrypted")
            os.write(master, b"\x1b")
            wait(b"Password")
            resize(slave, 9, 39)
            wait(b"Resize")
            resize(slave, 10, 40)
            wait(b"Password")
            resize(slave, 18, 100)
            # Empty profiles keep a centered login form at desktop widths.
            offset = len(transcript)
            wait(b"********")
            assert b"Password" in transcript[offset:] and b"No accounts" not in transcript[offset:]
            child.send_signal(signal.SIGTSTP)
            deadline = time.monotonic() + 3
            while not os.waitpid(child.pid, os.WUNTRACED | os.WNOHANG)[0]:
                assert time.monotonic() < deadline
                time.sleep(.01)
            assert termios.tcgetattr(slave) == before
            child.send_signal(signal.SIGCONT)
            wait(b"Password")
            os.write(master, b"\x1b")
            wait(b"F3 Channels")
            os.write(master, b"\x0c")
            wait(b"F3 Channels")
            os.write(master, b"\x1bOP")
            wait(b"Remove account")
            os.write(master, b"\x1b[21~")
        else:
            child.send_signal(mode)
        wait(None)
        assert child.wait(timeout=3) == 0
        output = transcript + child.stderr.read()
        assert b"private-test-value" not in output and b"second-session" not in output
        assert termios.tcgetattr(slave) == before
        assert fcntl.fcntl(slave, fcntl.F_GETFL) == flags
    finally:
        if child.poll() is None:
            child.kill()
            child.wait()
        os.close(master)
        os.close(slave)
        if stream:
            stream.stdin.close()
            stream.wait(timeout=3)
            stream.stdout.close()
        if server:
            server.release.set()
            server.shutdown()
            server.server_close()


if restart_only:
    with tempfile.TemporaryDirectory() as home:
        exercise_client(home, "restart")
    sys.exit(0)

for args, expected in ((["--help"], 0), (["--version"], 0), (["--bad"], 2), ([], 3),
                       (["--profile", "lab-a_2"], 3), (["--profile", "a" * 32], 3),
                       (["--profile", "a" * 33], 2), (["--profile", "../desktop"], 2),
                       (["--profile", "Upper"], 2), (["--profile="], 2),
                       (["--profile=a", "--profile=b"], 2)):
    run = subprocess.run([client, *args], input=b"", capture_output=True, env=env, timeout=2)
    assert run.returncode == expected and b"\x1b" not in run.stdout + run.stderr, run
exercise(False)
exercise(True)


with tempfile.TemporaryDirectory() as home:
    for mode in ("russian", "interactive", signal.SIGHUP, signal.SIGINT, signal.SIGTERM):
        exercise_client(home, mode)

for mode in ("login", "local_session", "cancel", "pending", "invalid", "switch", "browse", "sidebar", "tall", "send", "read", "open_read", "expired", "outage", "reconnect", "split_read", "long_read", "neighbors", "files"):
    with tempfile.TemporaryDirectory() as home:
        config = Path(home) / "config/matterleast-tui/MatterLeastTui-default.conf"
        if mode == "invalid":
            config.parent.mkdir(parents=True)
            config.write_bytes(b"[workspaces]\nlayout=@ByteArray(broken)\n")
        exercise_client(home, mode)
        if mode == "invalid":
            assert b"@ByteArray(broken)" in config.read_bytes()
        if config.exists():
            assert b"private-test-value" not in config.read_bytes()
            assert b"second-session" not in config.read_bytes()
