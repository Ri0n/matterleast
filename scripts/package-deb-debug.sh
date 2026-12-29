#!/usr/bin/env bash
# Split debug symbols from a finished Debian package into a matching
# package-specific dbgsym package. Requires binutils, dpkg-deb and file.
set -euo pipefail

if [[ $# != 2 ]]; then
  echo "Usage: $0 <runtime.deb> <dbgsym.deb>" >&2
  exit 2
fi
runtime_deb=$1
debug_deb=$2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
runtime="$work/runtime"
debug="$work/debug"
mkdir -p "$runtime" "$debug/DEBIAN"
dpkg-deb --raw-extract "$runtime_deb" "$runtime"

version=$(dpkg-deb -f "$runtime_deb" Version)
arch=$(dpkg-deb -f "$runtime_deb" Architecture)
package=$(dpkg-deb -f "$runtime_deb" Package)
case "$package" in
  matterleast|matterleast-ad-openldap|matterleast-calls-gstreamer) ;;
  *) echo "Unsupported package: $package" >&2; exit 1 ;;
esac

count=0
while IFS= read -r -d '' binary; do
  if ! file -b "$binary" | grep -q '^ELF '; then
    continue
  fi
  # Limit symbol extraction to MatterLeast's own executable and its plugins;
  # dependencies from the distribution have separate distro debug packages.
  relative=${binary#"$runtime"}
  case "$package:$relative" in
    matterleast:/usr/bin/matterleast|matterleast:/usr/bin/plugins/*.so|matterleast:/usr/lib/matterleast/plugins/*.so|matterleast:/usr/lib/*/matterleast/plugins/*.so) ;;
    matterleast-ad-openldap:/usr/lib/*/matterleast/plugins/ad-openldap.so) ;;
    matterleast-calls-gstreamer:/usr/lib/*/matterleast/plugins/calls-gstreamer.so) ;;
    *) continue ;;
  esac

  target="$debug/usr/lib/debug$relative.debug"
  mkdir -p "$(dirname "$target")"
  readelf -SW "$binary" | grep -E '[[:space:]]\.debug_info[[:space:]]' >/dev/null
  objcopy --only-keep-debug "$binary" "$target"
  strip --strip-debug "$binary"
  objcopy --add-gnu-debuglink="$target" "$binary"
  test -s "$target"
  readelf -SW "$target" | grep -E '[[:space:]]\.debug_info[[:space:]]' >/dev/null
  readelf -SW "$binary" | grep -E '[[:space:]]\.gnu_debuglink[[:space:]]' >/dev/null
  if readelf -SW "$binary" | grep -E '[[:space:]]\.debug_info[[:space:]]' >/dev/null; then
    echo "Debug information remains in $relative" >&2
    exit 1
  fi
  count=$((count + 1))
done < <(find "$runtime" -type f -print0)

if (( count < 1 )); then
  echo "No MatterLeast ELF executables found for debug-symbol extraction" >&2
  exit 1
fi

cat >"$debug/DEBIAN/control" <<EOF
Package: ${package}-dbgsym
Version: $version
Architecture: $arch
Maintainer: Sergei Ilinykh <rion4ik@gmail.com>
Section: debug
Priority: optional
Depends: $package (= $version)
Description: Debug symbols for $package
 Separate debug information for the matching MatterLeast package.
EOF

# We modified the executable bytes after CPack generated its checksums.
# Regenerate md5sums so dpkg verification of the installed package succeeds.
(
  cd "$runtime"
  find . -type f ! -path './DEBIAN/*' -printf '%P\0' |
    sort -z |
    xargs -0 -r md5sum > DEBIAN/md5sums
)

dpkg-deb --build --root-owner-group "$runtime" "$runtime_deb"
dpkg-deb --build --root-owner-group "$debug" "$debug_deb"
test "$(dpkg-deb -f "$debug_deb" Version)" = "$version"
test "$(dpkg-deb -f "$debug_deb" Architecture)" = "$arch"
echo "Produced $debug_deb with debug symbols for $count ELF files"
