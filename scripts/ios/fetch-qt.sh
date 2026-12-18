#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Qt 6.12 publishes device archives separately from both simulator kits.
set -euo pipefail
: "${QT_IOS:?Set QT_IOS to a new absolute path}"
[[ "$QT_IOS" == /* && ! -e "$QT_IOS" ]]
mkdir -p "$(dirname "$QT_IOS")"
tmp=$(mktemp -d "$QT_IOS.tmp.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
base=https://download.qt.io/online/qtsdkrepository/mac_x64/ios/qt6_6121/qt6_6121_device
while read -r digest path; do
    echo "Fetching $path"
    curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 --max-time 600 \
        "$base/$path" -o "$tmp/module.7z"
    echo "$digest  $tmp/module.7z" | sha256sum -c -
    7z x -y "-o$tmp/kit" "$tmp/module.7z" >/dev/null
done < "$(dirname "$0")/qt.sha256"
for name in Core Quick Qml QuickControls2 Multimedia WebSockets Sql Svg; do
    file "$tmp/kit/lib/Qt$name.framework/Qt$name" | grep 'ar archive'
done
for plugin in platforms/libqios sqldrivers/libqsqlite tls/libqsecuretransportbackend; do
    file "$tmp/kit/plugins/$plugin.a" | grep 'ar archive'
done
mv "$tmp/kit" "$QT_IOS"
