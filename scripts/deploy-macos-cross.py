#!/usr/bin/env python3
"""Deploy macOS bundles with osxcross. Never execute target Mach-O code on Linux."""
import argparse
import os
import plistlib
import re
import shutil
import stat
import struct
import subprocess
import tempfile
from pathlib import Path

from macos_macho import verify

LOAD_DYLIB = {"LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB",
              "LC_LOAD_UPWARD_DYLIB", "LC_LAZY_LOAD_DYLIB"}
SYSTEM = ("/usr/lib/", "/System/Library/")
# The macdeployqt plugin policy for the Widgets client, plus the Multimedia
# backends. SQL is deliberately SQLite only, as in the native packager.
PLUGIN_GROUPS = ("accessible", "iconengines", "imageformats", "multimedia",
                 "networkinformation", "platforminputcontexts", "platformthemes",
                 "printsupport", "styles", "tls")


def output(*args):
    return subprocess.check_output(args, text=True)


def run(*args):
    subprocess.run(args, check=True)


def macho(path):
    if path.is_symlink() or not path.is_file():
        return False
    with path.open("rb") as stream:
        magic = stream.read(4)
    # Check the magic before invoking file(1) (also distinguishes Java classes).
    return magic in (b"\xcf\xfa\xed\xfe", b"\xfe\xed\xfa\xcf",
                     b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca",
                     b"\xca\xfe\xba\xbf", b"\xbf\xba\xfe\xca") and \
        "Mach-O" in output("file", "-b", str(path))


def machos(root):
    return sorted(path for path in root.rglob("*") if macho(path))


def commands(path, arch):
    result = []
    command = None
    for line in output("otool", "-arch", arch, "-l", str(path)).splitlines():
        line = line.strip()
        if line.startswith("cmd "):
            command = line.split()[1]
            if command == "LC_CODE_SIGNATURE":
                result.append((command, ""))
        elif command and command in LOAD_DYLIB | {"LC_ID_DYLIB", "LC_RPATH"}:
            match = re.fullmatch(r"(?:name|path) (.+) \(offset \d+\)", line)
            if match:
                result.append((command, match[1]))
                command = None
    return result


def archs(path):
    return output("lipo", "-archs", str(path)).split()


def thin(path, arch):
    architectures = archs(path)
    if arch not in architectures:
        raise RuntimeError(f"{path}: missing {arch} slice: {architectures}")
    if architectures != [arch]:
        temporary = path.with_name(path.name + ".thin")
        run("lipo", str(path), "-thin", arch, "-output", str(temporary))
        temporary.chmod(stat.S_IMODE(path.stat().st_mode))
        temporary.replace(path)
    path.chmod(path.stat().st_mode | stat.S_IWUSR)


def copy_binary(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source.resolve(strict=True), destination)


def signature_report_valid(result):
    if result.returncode == 0:
        return True
    # rcodesign 0.29.0 emits an empty CMS blob for ad-hoc signatures, then
    # reports the absent CMS signature as a verification problem. Its CLI
    # prints actual verification problems to stdout, and this warning and
    # generic exit diagnostic to stderr. Accept only this exact combination.
    return (result.returncode == 1 and result.stdout.strip() in (
                "no cryptographic signature present",
                "CMS error: missing further values (at position 0)") and
            result.stderr.strip().splitlines() == [
                "(the verify command is known to be buggy and gives misleading results; "
                "we highly recommend using Apple's tooling until this message is removed)",
                "Error: problems reported during verification"])


def verify_signature(path):
    result = subprocess.run(["rcodesign", "verify", str(path)], text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    print(result.stdout, result.stderr, sep="", end="", flush=True)
    return signature_report_valid(result)


def check_tamper_rejected(binary):
    # Regression check on a disposable copy only: modifying a signed byte
    # must produce a digest mismatch, not the accepted empty-CMS diagnostic.
    with tempfile.TemporaryDirectory(prefix="matterleast-signature-test-") as tmp:
        copy = Path(tmp) / binary.name
        data = bytearray(binary.read_bytes())
        if data[:4] != b"\xcf\xfa\xed\xfe":
            raise RuntimeError("Expected a thin little-endian Mach-O64")
        end_of_commands = 32 + struct.unpack_from("<I", data, 20)[0]
        if end_of_commands >= len(data):
            raise RuntimeError("Invalid Mach-O load command size")
        data[end_of_commands] ^= 1
        copy.write_bytes(data)
        result = subprocess.run(["rcodesign", "verify", str(copy)], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        print(result.stdout, result.stderr, sep="", end="", flush=True)
        if signature_report_valid(result) or "code digest mismatch" not in result.stdout:
            raise RuntimeError("Signed-byte mutation did not produce a code digest mismatch")
        print("Tampered signature correctly rejected", flush=True)


class Deployment:
    def __init__(self, app, qt, arch, target, install_name_tool):
        self.app = app
        self.qt = qt
        self.contents = app / "Contents"
        self.frameworks = self.contents / "Frameworks"
        self.plugins = self.contents / "PlugIns"
        self.arch, self.target, self.install_name_tool = arch, target, install_name_tool
        self.sources = {}
        self.done = set()

    def stage_plugins(self):
        qt_plugins = self.qt / "plugins"
        for group, name in (("platforms", "libqcocoa.dylib"),
                            ("sqldrivers", "libqsqlite.dylib")):
            copy_binary(qt_plugins / group / name, self.plugins / group / name)
        for group in PLUGIN_GROUPS:
            for source in sorted((qt_plugins / group).glob("*.dylib")):
                if not source.name.endswith("_debug.dylib"):
                    copy_binary(source, self.plugins / group / source.name)

        # Qt's bundled FFmpeg may also be resolved through runtime loading.
        # Retain one copy per versioned install ID, not the development aliases.
        for directory in (self.qt / "lib", self.qt / "lib" / "ffmpeg"):
            for source in sorted(directory.glob("lib*.dylib")):
                if not re.match(r"lib(?:avcodec|avformat|avutil|avdevice|avfilter|swresample|swscale)\.", source.name):
                    continue
                real = source.resolve(strict=True)
                if real not in self.sources:
                    ids = [name for command, name in commands(real, self.arch)
                           if command == "LC_ID_DYLIB"]
                    if len(ids) != 1:
                        raise RuntimeError(f"No unique FFmpeg install ID: {real}: {ids}")
                    self.stage_dylib(real, Path(ids[0]).name)

        resources = self.contents / "Resources"
        (resources / "qt.conf").write_text(
            "[Paths]\nPrefix=.\nPlugins=PlugIns\nLibraries=Frameworks\n"
            "Translations=Resources/translations\n", encoding="utf-8")
        translations = resources / "translations"
        for prefix in ("qtbase_", "qt_", "qtmultimedia_"):
            for source in (self.qt / "translations").glob(prefix + "*.qm"):
                translations.mkdir(exist_ok=True)
                shutil.copy2(source, translations / source.name)

    def stage_dylib(self, source, name):
        real = source.resolve(strict=True)
        if real in self.sources:
            return self.sources[real]
        destination = self.frameworks / name
        if destination.exists():
            raise RuntimeError(f"Conflicting library {source}: {destination}")
        copy_binary(real, destination)
        self.sources[real] = destination
        return destination

    def resolve(self, dependency):
        # Match only SDK frameworks, never a host framework or Homebrew bottle.
        match = re.search(r"(?:^|/)([^/]+\.framework)/(.+)$", dependency)
        if match:
            framework, subpath = match.groups()
            if not framework.startswith("Qt"):
                raise RuntimeError(f"Unexpected third-party framework: {dependency}")
            destination = self.frameworks / framework
            if not destination.exists():
                source = self.qt / "lib" / framework
                print(f"Stage framework {source}", flush=True)
                shutil.copytree(source, destination, symlinks=True,
                                ignore=shutil.ignore_patterns("Headers", "PrivateHeaders",
                                                              "*.prl", "*.dSYM", "_CodeSignature"))
            library = destination / subpath
            if not library.is_file():
                raise RuntimeError(f"Missing framework binary {library} for {dependency}")
            # Always use the real versioned file, not a framework root alias.
            return library.resolve(strict=True)

        name = Path(dependency).name
        if re.fullmatch(r"libqca3-qt6(?:\.[\d.]+)?\.dylib", name):
            name = "libqca3-qt6.3.dylib"
        destination = self.frameworks / name
        if destination.is_file():
            return destination
        candidates = [p for p in (self.qt / "lib" / name,
                                  self.qt / "lib" / "ffmpeg" / name) if p.is_file()]
        if not candidates:
            raise RuntimeError(f"Unresolved Mach-O dependency: {dependency}")
        if len({p.resolve() for p in candidates}) != 1:
            raise RuntimeError(f"Ambiguous SDK library {dependency}: {candidates}")
        return self.stage_dylib(candidates[0], name)

    def deploy(self):
        self.stage_plugins()
        # Dependency closure includes the native seasonal/QCA modules and
        # all newly copied frameworks, helpers and dylibs.
        while True:
            pending = [p for p in machos(self.contents) if p not in self.done]
            if not pending:
                break
            for binary in pending:
                print(f"Deploy {binary.relative_to(self.app)}", flush=True)
                thin(binary, self.arch)
                changes = []
                rpaths = []
                for command, value in commands(binary, self.arch):
                    if command == "LC_RPATH":
                        rpaths.append(value)
                    elif command == "LC_ID_DYLIB":
                        desired = "@rpath/" + os.path.relpath(binary, self.frameworks)
                        if value != desired:
                            changes += ["-id", desired]
                    elif command in LOAD_DYLIB and not value.startswith(SYSTEM):
                        library = self.resolve(value)
                        desired = "@rpath/" + library.relative_to(self.frameworks).as_posix()
                        if value != desired:
                            changes += ["-change", value, desired]
                relative = os.path.relpath(self.frameworks, binary.parent)
                desired_rpath = "@loader_path" + ("/" + relative if relative != "." else "")
                for old in sorted(set(rpaths) - {desired_rpath}):
                    changes += ["-delete_rpath", old]
                if desired_rpath not in rpaths:
                    changes += ["-add_rpath", desired_rpath]
                if changes:
                    run(self.install_name_tool, *changes, str(binary))
                self.done.add(binary)

    def audit(self, signed, version):
        info = plistlib.loads((self.contents / "Info.plist").read_bytes())
        expected_info = {"CFBundleIdentifier": "io.github.Ri0n.MatterLeast",
                         "CFBundleShortVersionString": version,
                         "LSMinimumSystemVersion": self.target}
        for name, value in expected_info.items():
            if info[name] != value:
                raise RuntimeError(f"Unexpected {name}: {info[name]} != {value}")
        exe = self.contents / "MacOS" / info["CFBundleExecutable"]
        required = [exe, self.contents / "Resources" / "matterleast.icns",
                    self.contents / "Resources" / "licenses" / "OpenSSL-LICENSE.txt",
                    self.plugins / "platforms/libqcocoa.dylib",
                    self.plugins / "sqldrivers/libqsqlite.dylib",
                    self.plugins / "tls/libqopensslbackend.dylib",
                    self.plugins / "crypto/libqca-ossl.dylib",
                    self.frameworks / "libqca3-qt6.3.dylib",
                    self.frameworks / "libssl.3.dylib", self.frameworks / "libcrypto.3.dylib"]
        for path in required:
            if not path.is_file() or not path.stat().st_size:
                raise RuntimeError(f"Missing runtime file: {path}")
        if len(list((self.plugins / "matterleast").glob("*seasonal-snow.*"))) != 1:
            raise RuntimeError("Missing or duplicated seasonal plugin")
        if set((self.plugins / "crypto").glob("*.dylib")) != {self.plugins / "crypto/libqca-ossl.dylib"}:
            raise RuntimeError("Unexpected QCA plugins")
        ssl = {p for p in self.contents.rglob("*.dylib")
               if re.fullmatch(r"lib(?:ssl|crypto)(?:\..+)?\.dylib", p.name)}
        if ssl != {self.frameworks / "libssl.3.dylib", self.frameworks / "libcrypto.3.dylib"}:
            raise RuntimeError(f"Unexpected OpenSSL runtime files: {ssl}")
        for path in self.contents.rglob("*"):
            if path.is_symlink() and (os.path.isabs(os.readlink(path))
                                     or not path.resolve(strict=True).is_relative_to(self.contents)):
                raise RuntimeError(f"Non-relocatable symlink: {path} -> {os.readlink(path)}")
        for path in machos(self.contents):
            if archs(path) != [self.arch]:
                raise RuntimeError(f"Not a thin {self.arch} binary: {path}")
            verify(path, self.arch, self.target)
            load = commands(path, self.arch)
            for command, value in load:
                if command in LOAD_DYLIB and not value.startswith(SYSTEM):
                    if not value.startswith("@rpath/"):
                        raise RuntimeError(f"Unrelocated dependency in {path}: {value}")
                    destination = self.frameworks / value.removeprefix("@rpath/")
                    if not destination.is_file() or not destination.resolve().is_relative_to(self.frameworks):
                        raise RuntimeError(f"Unresolved dependency in {path}: {value}")
                elif command == "LC_RPATH":
                    if not value.startswith("@loader_path"):
                        raise RuntimeError(f"External rpath in {path}: {value}")
                    tail = value.removeprefix("@loader_path").lstrip("/")
                    if (path.parent / tail).resolve() != self.frameworks:
                        raise RuntimeError(f"Unexpected rpath in {path}: {value}")
            if signed:
                if ("LC_CODE_SIGNATURE", "") not in load:
                    raise RuntimeError(f"Missing code signature: {path}")
                if not verify_signature(path):
                    raise RuntimeError(f"Mach-O signature verification failed: {path}")
        if signed:
            if not (self.contents / "_CodeSignature" / "CodeResources").is_file():
                raise RuntimeError("Missing app bundle resource seal")
            check_tamper_rejected(exe)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("qt", type=Path)
    parser.add_argument("arch", choices=["arm64", "x86_64"])
    parser.add_argument("target")
    parser.add_argument("install_name_tool")
    parser.add_argument("version")
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    deploy = Deployment(args.app.resolve(), args.qt.resolve(), args.arch,
                        args.target, args.install_name_tool)
    if not args.verify_only:
        deploy.deploy()
    deploy.audit(args.verify_only, args.version)


if __name__ == "__main__":
    main()
