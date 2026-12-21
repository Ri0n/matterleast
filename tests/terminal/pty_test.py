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

probe, client = sys.argv[1:]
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
    child = subprocess.Popen([probe], stdin=slave, stdout=slave, stderr=subprocess.PIPE,
                             env=env, preexec_fn=controlling_tty)

    def wait_for(marker):
        data = bytearray()
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            if select.select([master], [], [], 0.05)[0]:
                data.extend(os.read(master, 16384))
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
                              child.stderr.read() if child.poll() is not None else b""))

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
        assert termios.tcgetattr(slave) == before
        assert fcntl.fcntl(slave, fcntl.F_GETFL) == flags
    finally:
        if child.poll() is None:
            child.kill()
            child.wait()
        os.close(master)
        os.close(slave)


for args, expected in ((["--help"], 0), (["--version"], 0), (["--bad"], 2), ([], 3),
                       (["--profile", "lab-a_2"], 3), (["--profile", "a" * 32], 3),
                       (["--profile", "a" * 33], 2), (["--profile", "../desktop"], 2),
                       (["--profile", "Upper"], 2), (["--profile="], 2),
                       (["--profile=a", "--profile=b"], 2)):
    run = subprocess.run([client, *args], input=b"", capture_output=True, env=env, timeout=2)
    assert run.returncode == expected and b"\x1b" not in run.stdout + run.stderr, run
exercise(False)
exercise(True)
