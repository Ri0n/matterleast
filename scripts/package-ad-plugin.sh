#!/usr/bin/env bash
# Stage the optional CPack component alongside the renamed runtime package.
set -euo pipefail
runtime=$1
build=$2
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
version=$(tr -d '[:space:]' < "$build/matterleast-version.txt")
libdir=$(sed -n 's/^CMAKE_INSTALL_LIBDIR:PATH=//p' "$build/CMakeCache.txt")
ext=${runtime##*.}
shopt -s nullglob
case "$ext" in
  deb) files=("${runtime%/*}"/matterleast-ad-openldap_*_*.deb) ;;
  rpm) files=("${runtime%/*}"/matterleast-ad-openldap-*.rpm) ;;
  *) exit 2 ;;
esac
test "${#files[@]}" -eq 1
output="${runtime%.*}-ad-openldap.$ext"
mv "${files[0]}" "$output"
package=$(realpath "$output")
case "$package" in
  *.deb)
    test "$(dpkg-deb -f "$package" Package)" = matterleast-ad-openldap
    test "$(dpkg-deb -f "$package" Version)" = "$version"
    depends=$(dpkg-deb -f "$package" Depends)
    grep -Fq "matterleast (= $version)" <<< "$depends"
    grep -Fq libsasl2-modules-gssapi-mit <<< "$depends"
    symbols="${output%.deb}-dbgsym.deb"
    bash scripts/package-deb-debug.sh "$output" "$symbols"
    echo "ad_symbols=$symbols" >> "$GITHUB_OUTPUT"
    dpkg-deb -x "$package" "$stage"
    ;;
  *.rpm)
    test "$(rpm -qp --qf '%{NAME} %{VERSION}' "$package")" = "matterleast-ad-openldap $version"
    requires=$(rpm -qpR "$package")
    grep -Fxq "matterleast = $version" <<< "$requires"
    grep -Fxq cyrus-sasl-gssapi <<< "$requires"
    (cd "$stage" && rpm2cpio "$package" | cpio -id --quiet)
    ;;
  *) exit 2 ;;
esac
plugin="$stage/usr/$libdir/matterleast/plugins/ad-openldap.so"
test -s "$plugin"
"$build/plugins/ad-openldap/ad-plugin-test" "$plugin"
echo "ad=$output" >> "$GITHUB_OUTPUT"
