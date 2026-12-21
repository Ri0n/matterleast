#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Run in the target distribution against a staged Linux binary.
set -euo pipefail
binary=$(realpath "${1:?expected installed matterleast-tui path}")
output=$(realpath -m "${2:?expected output deb path}")
version=$("$binary" --version | awk '{print $NF}')
dpkg --validate-version "$version"
arch=$(dpkg --print-architecture)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
install -Dm755 "$binary" root/usr/bin/matterleast-tui
strip --strip-unneeded root/usr/bin/matterleast-tui
mkdir -p debian root/DEBIAN
cat > debian/control <<'CONTROL'
Source: matterleast-tui
Section: net
Priority: optional
Maintainer: MatterLeast contributors <noreply@users.noreply.github.com>

Package: matterleast-tui
Architecture: any
Description: Terminal Mattermost client
CONTROL
deps=$(dpkg-shlibdeps -O -e"root/usr/bin/matterleast-tui" | sed -n 's/^shlibs:Depends=//p')
test -n "$deps"
cat > root/DEBIAN/control <<CONTROL
Package: matterleast-tui
Version: $version
Section: net
Priority: optional
Architecture: $arch
Maintainer: MatterLeast contributors <noreply@users.noreply.github.com>
Depends: $deps, libqt6sql6-sqlite, ca-certificates
Description: Terminal Mattermost client with isolated profiles
 Keyboard-driven chat and threads for UTF-8 terminals.
CONTROL
dpkg-deb --root-owner-group --build root "$output"
dpkg-deb -I "$output"
