#!/usr/bin/env python3
"""Update the shared Qt Linguist catalogs without configuring or building MatterLeast."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
CATALOGS = ROOT / "translations"
SUFFIXES = {".cpp", ".cc", ".cxx", ".h", ".hh", ".hpp", ".ui", ".qml", ".js", ".mjs"}


def find_lupdate():
    for name in ("lupdate-qt6", "lupdate6", "lupdate"):
        executable = shutil.which(name)
        if executable:
            return executable
    for path in ("/usr/lib/qt6/bin/lupdate", "/usr/lib/qt5/bin/lupdate"):
        if Path(path).is_file():
            return path
    raise SystemExit("Qt Linguist lupdate not found; pass --lupdate /path/to/qt/bin/lupdate")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lupdate", default=os.environ.get("LUPDATE"))
    parser.add_argument("languages", nargs="*", help="Qt locale codes, e.g. ru de zh_CN; default: existing catalogs")
    args = parser.parse_args()
    executable = args.lupdate or find_lupdate()
    if args.lupdate and Path(executable).is_file():
        executable = str(Path(executable).resolve())
    languages = args.languages or [
        path.stem.removeprefix("matterleast_")
        for path in sorted(CATALOGS.glob("matterleast_*.ts"))
    ] or ["en", "ru"]
    if any(not re.fullmatch(r"[a-z]{2,3}(?:_[A-Z][a-z]{3})?(?:_[A-Z]{2}|_[0-9]{3})?", code)
           for code in languages):
        parser.error("Use Qt locale codes such as en, ru, de or zh_CN.")
    sources = subprocess.check_output(
        ["git", "ls-files", "-z", "--", "sources", "plugins"], cwd=ROOT
    ).decode("utf-8").split("\0")
    sources = sorted(path for path in sources
                     if not path.startswith("sources/terminal/")
                     and Path(path).suffix in SUFFIXES and (ROOT / path).is_file())
    if not sources:
        raise SystemExit("No tracked application sources found.")
    CATALOGS.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="matterleast-lupdate-") as temp:
        manifest = Path(temp) / "sources.txt"
        manifest.write_text("\n".join(str(ROOT / path) for path in sources) + "\n", encoding="utf-8")
        for language in dict.fromkeys(languages):
            catalog = CATALOGS / f"matterleast_{language}.ts"
            command = [
                executable, "-I", str(ROOT / "sources"), "-locations", "absolute",
                "-source-language", "en", "-target-language", language,
                "@" + str(manifest), "-ts", str(catalog),
            ]
            subprocess.run(command, cwd=ROOT, check=True)
            root = ET.parse(catalog).getroot()
            messages = root.findall("./context/message")
            if root.tag != "TS" or not messages:
                raise SystemExit(f"Empty or invalid catalog: {catalog}")
            print(f"{catalog.relative_to(ROOT)}: {len(messages)} messages")


if __name__ == "__main__":
    main()
