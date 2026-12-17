#!/usr/bin/env python3
"""Audit and smoke-test the deployed bundle on a native, disposable Mac runner."""
import os
import plistlib
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def output(*command):
    return subprocess.check_output(command, text=True)


def audit(app, arch):
    contents = app / "Contents"
    with (contents / "Info.plist").open("rb") as source:
        info = plistlib.load(source)
    if info["CFBundleIdentifier"] != "io.github.Ri0n.MatterLeast":
        raise RuntimeError("Unexpected bundle identifier")
    if info["LSMinimumSystemVersion"] != "14.4":
        raise RuntimeError("Unexpected minimum macOS version")
    exe = contents / "MacOS" / info["CFBundleExecutable"]
    if output("lipo", "-archs", str(exe)).split() != [arch]:
        raise RuntimeError("Application has the wrong architecture")
    for plugin in ("platforms/libqcocoa.dylib", "sqldrivers/libqsqlite.dylib"):
        if not (contents / "PlugIns" / plugin).is_file():
            raise RuntimeError(f"Missing bundled Qt plugin: {plugin}")
    subprocess.run(["codesign", "--verify", "--deep", "--strict", str(app)], check=True)
    # A relocated app cannot rely on the build runner's Homebrew or Qt paths.
    # Check the selected slice of every Mach-O, including optional plugins.
    for path in contents.rglob("*"):
        if path.is_symlink() or not path.is_file():
            continue
        if "Mach-O" not in output("file", "-b", str(path)):
            continue
        if arch not in output("lipo", "-archs", str(path)).split():
            raise RuntimeError(f"Missing native architecture in {path}")
        deps = output("otool", "-arch", arch, "-L", str(path))
        for line in deps.splitlines():
            if not line.startswith(("\t", " ")):
                continue
            dependency = line.strip().split(" (compatibility version", 1)[0]
            if dependency.startswith("/") and not dependency.startswith(
                    ("/usr/lib/", "/System/Library/")):
                raise RuntimeError(f"External dependency in {path}: {dependency}")
        subprocess.run(["codesign", "--verify", "--strict", str(path)], check=True)
    return exe.relative_to(app)


def smoke(app, relative_exe):
    with tempfile.TemporaryDirectory(prefix="matterleast macOS smoke ") as tmp:
        work = Path(tmp)
        # Run a copy from another location, without Qt's build environment.
        copy = work / app.name
        subprocess.run(["ditto", str(app), str(copy)], check=True)
        home = work / "home"
        home.mkdir()
        env = {
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": str(home),
            "CFFIXED_USER_HOME": str(home),
            "TMPDIR": os.environ.get("TMPDIR", "/tmp"),
            "QT_QPA_PLATFORM": "cocoa",
            "QT_FORCE_STDERR_LOGGING": "1",
        }
        log = work / "startup.log"
        with log.open("wb") as stream:
            process = subprocess.Popen(
                [str(copy / relative_exe), "--debug-log"], cwd=work,
                env=env, stdout=stream, stderr=subprocess.STDOUT,
            )
            try:
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline:
                    if process.poll() is not None:
                        raise RuntimeError(f"App exited during startup: {process.returncode}")
                    contents = log.read_text(errors="replace")
                    if ("Loaded MatterLeast plugin" in contents
                            and "io.github.Ri0n.MatterLeast.SeasonalSnow" in contents
                            and str(copy / "Contents/PlugIns/matterleast") in contents):
                        break
                    time.sleep(0.25)
                else:
                    raise RuntimeError("Bundled seasonal plugin did not load")
                # Keep the real application alive through its initial UI event loop.
                time.sleep(3)
                if process.poll() is not None:
                    raise RuntimeError(f"App exited after startup: {process.returncode}")
                process.send_signal(signal.SIGTERM)
                if process.wait(timeout=15) != 0:
                    raise RuntimeError(f"App failed to shut down: {process.returncode}")
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
                print(log.read_text(errors="replace"))


if __name__ == "__main__":
    bundle = Path(sys.argv[1]).resolve()
    smoke(bundle, audit(bundle, sys.argv[2]))
