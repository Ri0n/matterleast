#!/usr/bin/env bash
# Mount and verify an existing image with Apple tools, without repackaging it.
set -euo pipefail
dmg="$1"
arch="$2"
mode="${3:---audit-only}"
case "$mode" in
    --audit-only) ;;
    --smoke) test "$(uname -m)" = "$arch" ;;
    *) echo "Unknown audit mode: $3" >&2; exit 2 ;;
esac
test -f "$dmg"
hdiutil verify "$dmg"
mount_dir="$(mktemp -d)"
hdiutil attach "$dmg" -readonly -nobrowse -mountpoint "$mount_dir"
trap 'hdiutil detach "$mount_dir"; rmdir "$mount_dir"' EXIT
test "$(readlink "$mount_dir/Applications")" = /Applications
if [[ "$mode" == --smoke ]]; then
    python3 scripts/check-macos-bundle.py "$mount_dir/MatterLeast.app" "$arch"
else
    python3 scripts/check-macos-bundle.py "$mount_dir/MatterLeast.app" "$arch" --audit-only
fi
# Exercise the installed preparation path on the native audit runner.
work=$(mktemp -d)
trap 'rm -rf "$work"; hdiutil detach "$mount_dir"; rmdir "$mount_dir"' EXIT
bundle="$mount_dir/MatterLeast.app"
version=$(plutil -extract CFBundleShortVersionString raw "$bundle/Contents/Info.plist")
cp "$bundle/Contents/Resources/prepare.sh" "$work/prepare.sh"
cp "$dmg" "$work/update.dmg"
bash "$work/prepare.sh" "$work/update.dmg" "$version" "$arch"
test -x "$work/MatterLeast.app/Contents/MacOS/MatterLeastBundleUpdater"
