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
parser.add_argument("--firebase", action="store_true")
parser.add_argument("--readelf", type=pathlib.Path)
parser.add_argument("--aapt", type=pathlib.Path, required=True)
args = parser.parse_args()
if args.release and not args.readelf:
    parser.error("--release requires --readelf")

apk = args.apk
manifest = subprocess.check_output([args.aapt, "dump", "xmltree", apk, "AndroidManifest.xml"], text=True)
installer_markers = (
    "android.permission.REQUEST_INSTALL_PACKAGES",
    "ApkInstaller",
    "android/content/pm/PackageInstaller",
    "canRequestPackageInstalls",
    "android.settings.MANAGE_UNKNOWN_APP_SOURCES",
    # The shared, embedded QM catalogs contain Mattermost::AndroidUpdates
    # even when its implementation is not linked. Check the C++ symbol instead.
    "10Mattermost14AndroidUpdates",
)
for marker in installer_markers:
    if marker in manifest:
        raise SystemExit(f"Unexpected APK installer marker in manifest: {marker}")
permissions = set(re.findall(r"^uses-permission(?:-sdk-23)?: name='([^']+)'",
                             subprocess.check_output([args.aapt, "dump", "permissions", apk], text=True),
                             re.MULTILINE))
if "android.permission.INTERNET" not in permissions:
    raise SystemExit("Missing INTERNET permission or unreadable manifest permissions")
print("Declared permissions:", ", ".join(sorted(permissions)))
# FCM has additional transport permissions. The ordinary distribution must
# not silently acquire additional permissions through Qt or Gradle updates.
standard_permissions = {
    "android.permission." + name for name in (
        "ACCESS_NETWORK_STATE", "BLUETOOTH", "CAMERA", "INTERNET",
        "MODIFY_AUDIO_SETTINGS", "POST_NOTIFICATIONS", "RECORD_AUDIO",
        "MANAGE_OWN_CALLS", "WAKE_LOCK", "USE_FULL_SCREEN_INTENT",
        "FOREGROUND_SERVICE", "FOREGROUND_SERVICE_MICROPHONE",
        "FOREGROUND_SERVICE_MEDIA_PROJECTION")
} | {"io.github.ri0n.matterleast.DYNAMIC_RECEIVER_NOT_EXPORTED_PERMISSION"}
forbidden_permissions = {
    "android.permission." + name for name in (
        "READ_CONTACTS", "WRITE_CONTACTS", "READ_EXTERNAL_STORAGE",
        "WRITE_EXTERNAL_STORAGE", "MANAGE_EXTERNAL_STORAGE",
        "READ_MEDIA_AUDIO", "READ_MEDIA_IMAGES", "READ_MEDIA_VIDEO",
        "READ_MEDIA_VISUAL_USER_SELECTED")
}
unexpected = permissions & forbidden_permissions
if not args.firebase:
    unexpected |= permissions - standard_permissions
if unexpected:
    raise SystemExit(f"Unexpected permissions in manifest: {sorted(unexpected)}")
with zipfile.ZipFile(apk) as archive:
    entries = archive.infolist()
    for entry in entries:
        if not (re.fullmatch(r"classes(?:[0-9]+)?\.dex", entry.filename)
                or entry.filename.endswith(".so")):
            continue
        data = archive.read(entry)
        for marker in installer_markers:
            if marker.encode() in data or marker.encode("utf-16-le") in data:
                # Play services inspect install sessions to detect whether
                # Google Play is currently updating. Permit only these read-only
                # DEX calls in the optional Firebase build, never in standard APKs.
                if (args.firebase and marker == "android/content/pm/PackageInstaller"
                        and entry.filename.endswith(".dex")):
                    with tempfile.TemporaryDirectory() as directory:
                        dex = pathlib.Path(archive.extract(entry, directory))
                        # DEX strings use modified UTF-8; inspect ASCII API references as bytes.
                        code = subprocess.check_output([args.aapt.with_name("dexdump"), "-d", dex])
                    methods = set(re.findall(rb"Landroid/content/pm/(PackageInstaller(?:\$[\w$]+)?);\.([\w<>]+):", code))
                    if methods and methods <= {
                            (b"PackageInstaller", b"getAllSessions"),
                            (b"PackageInstaller$SessionInfo", b"getAppPackageName")}:
                        print(f"Firebase read-only install-session queries: {sorted(methods)}")
                        continue
                    print(f"Unexpected Firebase install-session methods: {sorted(methods)}")
                raise SystemExit(f"Unexpected APK installer marker in {entry.filename}: {marker}")
    print("APK permissions and installer-code audit passed.")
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
            # Include dlopen-only plugins, not just the application's DT_NEEDED graph.
            system = {"libandroid.so", "libc.so", "libdl.so", "libEGL.so", "libGLESv2.so",
                      "libjnigraphics.so", "liblog.so", "libm.so", "libmediandk.so",
                      "libaaudio.so", "libz.so"}
            packaged = {pathlib.PurePosixPath(item.filename).name for item in native}
            for item in native:
                path = archive.extract(item, directory)
                dynamic = subprocess.check_output([args.readelf, "-d", path], text=True)
                needed = set(re.findall(r"\(NEEDED\).*?\[([^]]+)\]", dynamic))
                missing = needed - packaged - system
                if missing:
                    raise SystemExit(f"{item.filename}: unresolved or unaudited dependencies {sorted(missing)}")
                if item.compress_type != zipfile.ZIP_DEFLATED:
                    raise SystemExit(f"Uncompressed native library: {item.filename}")
            symbols = subprocess.check_output([args.readelf, "--dyn-syms", "-W", library], text=True)
            exports = set(re.findall(r"\b(?:GLOBAL|WEAK)\s+DEFAULT\s+\d+\s+(\S+)", symbols))
            unexpected = sorted(s for s in exports if s != "main" and not s.startswith(("Java_", "JNI_")))
            if "main" not in exports or unexpected:
                raise SystemExit(f"Invalid application exports (main={'main' in exports}): {unexpected[:10]}")
            print(f"Checked {len(native)} ELF dependencies and application exports: {sorted(exports)}")
            sections = subprocess.check_output([args.readelf, "-SW", library], text=True)
            if re.search(r"\s\.(?:z?debug_|z?debug\s)", sections):
                raise SystemExit("Application library still contains DWARF debug sections")
        badging = subprocess.check_output([args.aapt, "dump", "badging", apk], text=True)
        if re.search(r"^application-debuggable\b", badging, re.MULTILINE):
            raise SystemExit("Release APK is debuggable")
        print("Release checks passed: ARM64 only, no DWARF in app library, non-debuggable manifest.")
