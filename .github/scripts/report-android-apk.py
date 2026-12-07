# SPDX-License-Identifier: MIT
"""Report APK footprint without extracting its contents."""
import pathlib
import sys
import zipfile

apk = pathlib.Path(sys.argv[1])
with zipfile.ZipFile(apk) as archive:
    entries = archive.infolist()
    native = [entry for entry in entries if entry.filename.startswith("lib/")]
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
