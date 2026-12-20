#!/usr/bin/env python3
"""Stage the Windows Qt runtime without executing target executables on Linux."""
import argparse
from functools import cache
import re
import shutil
import subprocess
from pathlib import Path


def output(*args):
    return subprocess.check_output(args, text=True)


def imports(objdump, path):
    data = output(objdump, "-p", str(path))
    if "file format pei-x86-64" not in data:
        raise ValueError(f"Not a Windows x86-64 PE image: {path}")
    return {name.lower() for name in re.findall(r"^\s*DLL Name:\s*([^\s]+)", data, re.M)}


def find_dll(folder, name):
    matches = [p for p in folder.iterdir() if p.is_file() and p.name.lower() == name]
    if len(matches) > 1:
        raise ValueError(f"Ambiguous DLL {name} in {folder}")
    return matches[0] if matches else None


def deploy(stage, qt, compiler, objdump):
    bindir = stage / "bin"
    qtbin = qt / "bin"
    plugins = qt / "plugins"
    launcher = stage / "MatterLeastLauncher.exe"
    if not (bindir / "matterleast.exe").is_file() or not launcher.is_file():
        raise ValueError("Install application and launcher before deployment")
    # Only MinGW's Windows system import archives identify OS DLLs. Do not
    # mistake Qt or arbitrary SDK import libraries for OS components.
    system_lib = Path(output(compiler, "-print-file-name=libkernel32.a").strip())
    if not system_lib.is_file():
        raise ValueError("Windows system import library directory not found")
    system_lib = system_lib.resolve().parent

    @cache
    def system_dll(name):
        return (name.startswith(("api-ms-win-", "ext-ms-win-"))
                or (system_lib / ("lib" + name.removesuffix(".dll") + ".a")).is_file())

    @cache
    def runtime_dll(name):
        candidate = find_dll(qtbin, name)
        if candidate:
            return candidate
        # Resolve the compiler's matching POSIX runtime, not another installed GCC.
        candidate = Path(output(compiler, "-print-file-name=" + name).strip())
        if candidate.is_absolute() and candidate.is_file():
            return candidate
        return None

    # A version switch never replaces a separate root runtime. Keep the stable
    # launcher independent of both Qt and MinGW redistributable DLLs.
    for name in imports(objdump, launcher):
        if runtime_dll(name) or not system_dll(name):
            raise ValueError(f"Stable launcher depends on non-system DLL: {name}")

    def install_plugin(source):
        target = stage / "plugins" / source.relative_to(plugins)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)

    for rel in ("platforms/qwindows.dll", "sqldrivers/qsqlite.dll",
                "tls/qschannelbackend.dll"):
        source = plugins / rel
        if not source.is_file():
            raise ValueError(f"Required Qt plugin missing: {source}")
        install_plugin(source)
    # These plugins are loaded dynamically rather than referenced in the PE
    # import tables. Do not ship the OpenSSL backend or non-SQLite drivers:
    # the SDK uses Schannel and QCA WinCrypto.
    for category in ("imageformats", "iconengines", "styles", "networkinformation"):
        for source in sorted((plugins / category).glob("*.dll")):
            install_plugin(source)
    certonly = plugins / "tls/qcertonlybackend.dll"
    if certonly.is_file():
        install_plugin(certonly)

    inspected = set()
    dependencies = set()
    def close_imports():
        pending = sorted(p for p in stage.rglob("*")
                         if p.is_file() and p.suffix.lower() in (".exe", ".dll")
                         and p != launcher and p not in inspected)
        while pending:
            path = pending.pop()
            if path in inspected:
                continue
            inspected.add(path)
            for name in sorted(imports(objdump, path)):
                dependencies.add(name)
                existing = find_dll(bindir, name)
                if existing:
                    pending.append(existing)
                    continue
                source = runtime_dll(name)
                if source:
                    target = bindir / source.name
                    shutil.copy2(source, target)
                    pending.append(target)
                elif not system_dll(name):
                    raise ValueError(f"Unresolved DLL {name}, imported by {path}")

    close_imports()
    if "qt6multimedia.dll" in dependencies:
        backends = sorted((plugins / "multimedia").glob("*.dll"))
        ffmpeg = plugins / "multimedia/ffmpegmediaplugin.dll"
        if not ffmpeg.is_file():
            raise ValueError("Qt Multimedia is linked but the FFmpeg backend is missing")
        ffmpeg_imports = imports(objdump, ffmpeg)
        for module in ("avcodec", "avformat", "avutil", "swscale", "swresample"):
            if not any(re.fullmatch(rf"(?:lib)?{module}-\d+\.dll", name) for name in ffmpeg_imports):
                raise ValueError(f"FFmpeg backend does not import {module}")
        for source in backends:
            install_plugin(source)
        close_imports()
        licenses = qt / "share/licenses/ffmpeg"
        for name in ("COPYING.LGPLv2.1", "LICENSE.md", "SOURCE.txt"):
            if not (licenses / name).is_file():
                raise ValueError(f"Missing FFmpeg redistribution notice: {name}")
        shutil.copytree(licenses, stage / "share/licenses/ffmpeg", dirs_exist_ok=True)

    (bindir / "qt.conf").write_text(
        "[Paths]\nPrefix=..\nPlugins=plugins\nTranslations=translations\n", encoding="ascii")
    print(f"Verified Windows import closure: {len(inspected) + 1} PE images")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--qt", type=Path, required=True)
    parser.add_argument("--compiler", required=True)
    parser.add_argument("--objdump", required=True)
    args = parser.parse_args()
    deploy(args.stage, args.qt, args.compiler, args.objdump)


if __name__ == "__main__":
    main()
