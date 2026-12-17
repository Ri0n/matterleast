#!/usr/bin/env python3
"""Audit and smoke-test the deployed bundle on a native, disposable Mac runner."""
import argparse
import json
import os
import re
import plistlib
import signal
import subprocess
import tempfile
import time
from pathlib import Path

from macos_macho import verify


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
    for plugin in ("platforms/libqcocoa.dylib", "sqldrivers/libqsqlite.dylib",
                   "tls/libqopensslbackend.dylib", "crypto/libqca-ossl.dylib"):
        if not (contents / "PlugIns" / plugin).is_file():
            raise RuntimeError(f"Missing bundled plugin: {plugin}")
    if not (contents / "Frameworks" / "libqca3-qt6.3.dylib").is_file():
        raise RuntimeError("Missing bundled QCA core")
    # A single copy of each OpenSSL 3 runtime is shared by Qt and QCA.
    expected_ssl = {contents / "Frameworks" / name
                    for name in ("libcrypto.3.dylib", "libssl.3.dylib")}
    actual_ssl = {path for path in contents.rglob("*.dylib")
                  if re.fullmatch(r"lib(?:ssl|crypto)(?:\..+)?\.dylib", path.name)}
    if actual_ssl != expected_ssl:
        raise RuntimeError(f"Unexpected OpenSSL runtime files: {actual_ssl}")
    qca_plugins = set((contents / "PlugIns" / "crypto").glob("*.dylib"))
    qca_plugin = contents / "PlugIns" / "crypto" / "libqca-ossl.dylib"
    if qca_plugins != {qca_plugin}:
        raise RuntimeError(f"Unexpected QCA plugins: {qca_plugins}")
    qca_deps = output("otool", "-arch", arch, "-L", str(qca_plugin))
    for name in ("libssl.3.dylib", "libcrypto.3.dylib"):
        if f"/{name} (compatibility version" not in qca_deps:
            raise RuntimeError(f"QCA provider is not linked to shared {name}")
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
        verify(path, arch, info["LSMinimumSystemVersion"])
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


def sample_shutdown(process, work):
    """Collect a native thread snapshot before killing a stuck process."""
    trace = work / "shutdown-sample.txt"
    try:
        result = subprocess.run(
            ["/usr/bin/sample", str(process.pid), "3", "10", "-file", str(trace)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            timeout=15, check=False,
        )
        if result.stdout:
            print(result.stdout)
        if trace.is_file():
            print(trace.read_text(errors="replace")[:100_000])
    except (OSError, subprocess.TimeoutExpired) as error:
        print(f"Could not sample stuck application: {error}")


def smoke(app, relative_exe):
    lock = json.loads((Path(__file__).resolve().parents[1] / "dependencies.lock.json").read_text())
    version = lock["macos_openssl"]["version"]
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
            # Diagnostic only: does not alter dyld's search paths.
            "DYLD_PRINT_LIBRARIES": "1",
        }
        log = work / "startup.log"
        with log.open("wb") as stream:
            process = subprocess.Popen(
                [str(copy / relative_exe), "--debug-log"], cwd=work,
                env=env, stdout=stream, stderr=subprocess.STDOUT,
            )
            try:
                deadline = time.monotonic() + 30
                plugin_loaded = False
                while time.monotonic() < deadline:
                    if process.poll() is not None:
                        raise RuntimeError(f"App exited during startup: {process.returncode}")
                    contents = log.read_text(errors="replace")
                    plugin_loaded = ("Loaded MatterLeast plugin" in contents
                                     and "io.github.Ri0n.MatterLeast.SeasonalSnow" in contents
                                     and str(copy / "Contents/PlugIns/matterleast") in contents)
                    if plugin_loaded and "MatterLeast startup: main event loop running" in contents:
                        break
                    time.sleep(0.25)
                else:
                    if not plugin_loaded:
                        raise RuntimeError("Bundled seasonal plugin did not load")
                    raise RuntimeError("Application did not reach the main event loop")
                if f'Qt TLS backend: "openssl" runtime: "OpenSSL {version} ' not in contents:
                    raise RuntimeError("QtNetwork did not select the locked OpenSSL backend")
                expected = {(copy / "Contents" / "Frameworks" / name).resolve()
                            for name in ("libssl.3.dylib", "libcrypto.3.dylib")}
                loaded = set()
                for line in contents.splitlines():
                    if not line.startswith("dyld[") or not line.endswith(
                            ("/libssl.3.dylib", "/libcrypto.3.dylib")):
                        continue
                    path = line.split("> ", 1)[-1] if "> " in line else line.split(": ", 1)[-1]
                    loaded.add(Path(path.strip()).resolve())
                if loaded != expected:
                    raise RuntimeError(f"Expected one bundled pair of OpenSSL images, got {loaded}")
                print(f"QtNetwork loaded shared OpenSSL {version} from the relocated application", flush=True)
                # Keep the real application alive through its initial UI event loop.
                time.sleep(3)
                if process.poll() is not None:
                    raise RuntimeError(f"App exited after startup: {process.returncode}")
                print(f"Sending SIGTERM to application PID {process.pid}", flush=True)
                process.send_signal(signal.SIGTERM)
                try:
                    result = process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    print("Application did not exit after SIGTERM; sampling threads", flush=True)
                    if process.poll() is None:
                        sample_shutdown(process, work)
                    raise
                if result != 0:
                    raise RuntimeError(f"App failed to shut down: {result}")
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
                print(log.read_text(errors="replace"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("arch", choices=["arm64", "x86_64"])
    parser.add_argument("--audit-only", action="store_true",
                        help="Verify the bundle without executing target code")
    args = parser.parse_args()
    bundle = args.bundle.resolve()
    relative_exe = audit(bundle, args.arch)
    if not args.audit_only:
        smoke(bundle, relative_exe)
