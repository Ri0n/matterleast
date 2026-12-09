# SPDX-License-Identifier: MIT
"""Report the APK footprint and validate the release package contract."""
import argparse
import pathlib
import re
import subprocess
import tempfile
import zipfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("apk", type=pathlib.Path)
parser.add_argument("--release", action="store_true")
parser.add_argument("--readelf", type=pathlib.Path)
parser.add_argument("--aapt", type=pathlib.Path)
args = parser.parse_args()
if args.release and (not args.readelf or not args.aapt):
    parser.error("--release requires --readelf and --aapt")

apk = args.apk
with zipfile.ZipFile(apk) as archive:
    entries = archive.infolist()
    native = [entry for entry in entries if entry.filename.startswith("lib/") and not entry.is_dir()]
    print(f"APK size: {apk.stat().st_size:,} bytes")
    print(f"Native libraries: {sum(entry.file_size for entry in native):,} bytes unpacked; "
          f"{sum(entry.compress_size for entry in native):,} bytes in APK")
    print("Largest entries (uncompressed / stored bytes):")
    for entry in sorted(entries, key=lambda item: item.compress_size, reverse=True)[:30]:
        print(f"{entry.file_size:12,d} {entry.compress_size:12,d}  {entry.filename}")
    print("Qt Quick Controls libraries:")
    for entry in native:
        if "QuickControls2" in entry.filename or "QtQuick_Controls_" in entry.filename:
            print(f"{entry.file_size:12,d} {entry.compress_size:12,d}  {entry.filename}")

    if args.release:
        abis = {entry.filename.split("/")[1] for entry in native}
        if abis != {"arm64-v8a"}:
            raise SystemExit(f"Unexpected release APK ABIs: {sorted(abis)}")
        main = "lib/arm64-v8a/libmatterleast-mobile_arm64-v8a.so"
        if main not in archive.namelist():
            raise SystemExit(f"Missing application library: {main}")
        if any(pathlib.PurePosixPath(entry.filename).name in {"gdbserver", "lldb-server"}
               for entry in native):
            raise SystemExit("Unexpected debugger server in release APK")
        with tempfile.TemporaryDirectory() as directory:
            library = pathlib.Path(archive.extract(main, directory))
            sections = subprocess.check_output([args.readelf, "-SW", library], text=True)
            if re.search(r"\s\.(?:z?debug_|z?debug\s)", sections):
                raise SystemExit("Application library still contains DWARF debug sections")
        badging = subprocess.check_output([args.aapt, "dump", "badging", apk], text=True)
        if re.search(r"^application-debuggable\b", badging, re.MULTILINE):
            raise SystemExit("Release APK is debuggable")
        print("Release checks passed: ARM64 only, no DWARF in app library, non-debuggable manifest.")
