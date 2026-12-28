#!/usr/bin/env bash
set -euo pipefail
arch="${1:?Expected arm64 or x86_64}"
version=$(cat .version)
test "$(cat build-osxcross/matterleast-version.txt)" = "$version"
target=$(python3 -c 'import json; print(json.load(open("dependencies.lock.json"))["macos_openssl"]["deployment_target"])')
install_name_tool=$(sed -n 's/^CMAKE_INSTALL_NAME_TOOL:FILEPATH=//p' build-osxcross/CMakeCache.txt)
test -x "$install_name_tool"
test ! -e macos-stage
cmake --install build-osxcross --prefix "$PWD/macos-stage" --component Runtime
app="$PWD/macos-stage/MatterLeast.app"
test -x "$app/Contents/MacOS/MatterLeastBundleUpdater"
test -s "$app/Contents/Resources/prepare.sh"
grep -F "updates-stable/macos-$arch.json" build-osxcross/generated/UpdateTrustConfig.h
python3 scripts/deploy-macos-cross.py "$app" /opt/qt-target/current "$arch" "$target" "$install_name_tool" "$version"
# rcodesign signs the nested frameworks and plugin binaries before the app.
rcodesign sign "$app"
python3 scripts/deploy-macos-cross.py "$app" /opt/qt-target/current "$arch" "$target" "$install_name_tool" "$version" --verify-only
mkdir -p package
dmg="$PWD/package/matterleast-$version-macos-$arch.dmg"
# Zapp writes a read-only HFS+/UDZO image and adds /Applications as a symlink.
# The entire operation runs in userspace, with no macOS runner/mount required.
zapp dmg --no-config --app "$app" --title MatterLeast --format udzo --out "$dmg"
test -s "$dmg"
# UDIF images end in a 512-byte koly trailer. A native audit follows this job.
python3 - "$dmg" <<'PY'
from pathlib import Path
import sys
path = Path(sys.argv[1])
with path.open("rb") as stream:
    stream.seek(-512, 2)
    assert stream.read(4) == b"koly", "Missing UDIF trailer"
print(path, path.stat().st_size, "bytes")
PY
