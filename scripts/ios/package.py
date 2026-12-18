# SPDX-License-Identifier: MIT
"""Package one self-contained static iPhoneOS bundle, without signing it."""
import plistlib
import struct
import subprocess
import sys
import zipfile
from pathlib import Path


def check_binary(path, minimum):
    with path.open("rb") as binary:
        magic, cpu, _, kind, count, size, _, _ = struct.unpack("<8I", binary.read(32))
        if (magic, cpu, kind) != (0xfeedfacf, 0x100000c, 2):
            raise ValueError("expected a thin arm64 Mach-O executable")
        commands = binary.read(size)
    offset = 0
    ios = False
    for _ in range(count):
        cmd, length = struct.unpack_from("<II", commands, offset)
        if length < 8 or offset + length > len(commands):
            raise ValueError("malformed Mach-O load command")
        if cmd == 0x32:  # LC_BUILD_VERSION
            platform, version = struct.unpack_from("<II", commands, offset + 8)
            actual = (version >> 16, version >> 8 & 255, version & 255)
            parts = tuple(map(int, minimum.split(".")))
            if platform != 2 or actual != parts + (0,) * (3 - len(parts)):
                raise ValueError("wrong platform or deployment target")
            ios = True
        if cmd in (0xc, 0x80000018, 0x8000001f, 0x80000023):
            start = struct.unpack_from("<I", commands, offset + 8)[0]
            name = commands[offset + start:offset + length].split(b"\0")[0]
            if not name.startswith((b"/System/Library/", b"/usr/lib/")):
                raise ValueError(f"unbundled dependency {name!r}")
        offset += length
    if not ios:
        raise ValueError("missing iPhoneOS build version")


def package(app, output, version):
    info = plistlib.loads((app / "Info.plist").read_bytes())
    if (app.name != "MatterLeast.app" or info["CFBundleExecutable"] != "MatterLeast"
            or info["CFBundleIdentifier"] != "io.github.ri0n.matterleast"
            or info["CFBundleSupportedPlatforms"] != ["iPhoneOS"]
            or info["UIDeviceFamily"] != [1, 2]
            or info["CFBundleVersion"] != version or info["CFBundleShortVersionString"] != version):
        raise ValueError("invalid device bundle metadata")
    exe = app / "MatterLeast"
    check_binary(exe, info["MinimumOSVersion"])
    if not exe.stat().st_mode & 0o111:
        raise ValueError("missing executable bit")
    for pixels in (120, 152, 167, 180):
        subprocess.run(["rsvg-convert", "-w", str(pixels), "-h", str(pixels),
                        "-b", "white", "-o", app / f"Icon{pixels}.png",
                        Path(__file__).resolve().parents[2] / "img/MatterLeast.svg"], check=True)
    info["CFBundleIconFiles"] = ["Icon120.png", "Icon180.png"]
    info["CFBundleIconFiles~ipad"] = ["Icon152.png", "Icon167.png"]
    (app / "Info.plist").write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(app.rglob("*")):
            if path.is_symlink() or path.name in ("_CodeSignature", "embedded.mobileprovision"):
                raise ValueError(f"unexpected bundle entry {path}")
            if path.is_file():
                archive.write(path, Path("Payload") / path.relative_to(app.parent))
    with zipfile.ZipFile(output) as archive:
        if archive.testzip() is not None:
            raise ValueError("IPA checksum failure")


if __name__ == "__main__":
    package(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
