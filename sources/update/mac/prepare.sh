#!/bin/bash
# SPDX-License-Identifier: MIT
# Called by the installed application after checking the image digest.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
image=$1
version=$2
arch=$3
target="${image%/*}/MatterLeast.app"
mount=$(mktemp -d "${TMPDIR:-/tmp}/matterleast-mount.XXXXXXXX")
attached=no
cleanup() {
    if [[ $attached == yes ]]; then
        hdiutil detach "$mount" || hdiutil detach -force "$mount"
    fi
    rmdir "$mount"
}
trap cleanup EXIT
hdiutil attach -readonly -nobrowse -noautoopen -mountpoint "$mount" "$image" </dev/null
attached=yes
source_app="$mount/MatterLeast.app"
[[ -d "$source_app" && ! -L "$source_app" && ! -e "$target" ]]
codesign --verify --deep --strict "$source_app"
ditto "$source_app" "$target"
plist="$target/Contents/Info.plist"
[[ $(plutil -extract CFBundleIdentifier raw "$plist") == io.github.Ri0n.MatterLeast ]]
[[ $(plutil -extract CFBundleExecutable raw "$plist") == MatterLeast ]]
[[ $(plutil -extract CFBundleShortVersionString raw "$plist") == "$version" ]]
[[ $arch == arm64 || $arch == x86_64 ]]
exe="$target/Contents/MacOS/MatterLeast"
[[ -x "$exe" && ! -L "$exe" ]]
[[ -x "$target/Contents/MacOS/MatterLeastBundleUpdater" ]]
file -b "$exe" | grep -Fq "Mach-O 64-bit executable $arch"
codesign --verify --deep --strict "$target"
