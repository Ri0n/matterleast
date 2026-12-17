#!/usr/bin/env bash
# Build a relocatable, ad-hoc-signed application bundle from the Runtime install.
set -euo pipefail

build_dir="$1"
arch="$2"
version="$3"
test "$(uname -m)" = "$arch"
test "$(cat "$build_dir/matterleast-version.txt")" = "$version"

stage="$PWD/macos-stage"
test ! -e "$stage"
cmake --install "$build_dir" --prefix "$stage" --component Runtime
app="$stage/MatterLeast.app"
/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$app/Contents/Info.plist"
test "$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$app/Contents/Info.plist")" = "$version"
test -s "$app/Contents/Resources/matterleast.icns"
plugin_dir="$app/Contents/PlugIns/matterleast"
shopt -s nullglob
snow=("$plugin_dir"/*seasonal-snow.*)
test "${#snow[@]}" -eq 1
test -f "${snow[0]}"

# Deploy only SQLite rather than pulling in unused vendor SQL dependencies.
# Restore the Qt installation even on failure (including the action cache).
qt_plugins="$(qmake -query QT_INSTALL_PLUGINS)"
sql_backup="$(mktemp -d)"
restore_sql_plugins() {
    for plugin in "$sql_backup"/*; do
        mv "$plugin" "$qt_plugins/sqldrivers/"
    done
    rmdir "$sql_backup"
}
trap restore_sql_plugins EXIT
for plugin in "$qt_plugins"/sqldrivers/*; do
    if [[ "$(basename "$plugin")" != libqsqlite.dylib && -f "$plugin" ]]; then
        mv "$plugin" "$sql_backup/"
    fi
done

# The Runtime component includes the selected QCA provider and the exact two
# OpenSSL runtime libraries alongside QCA's core.
qca_provider="$app/Contents/PlugIns/crypto/libqca-ossl.dylib"
test -s "$qca_provider"
test -s "$app/Contents/Frameworks/libqca3-qt6.3.dylib"
test -s "$app/Contents/Frameworks/libssl.3.dylib"
test -s "$app/Contents/Frameworks/libcrypto.3.dylib"
test -s "$app/Contents/Resources/licenses/OpenSSL-LICENSE.txt"

# Qt deploys and signs nested frameworks and plugins before the outer bundle.
# Explicitly include both loadable modules in the dependency scan.
macdeployqt "$app" "-executable=${snow[0]}" "-executable=$qca_provider" -codesign=- -verbose=2
codesign --verify --deep --strict --verbose=2 "$app"
