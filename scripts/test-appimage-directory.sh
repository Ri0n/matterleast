#!/usr/bin/env bash
set -euo pipefail
image=$(realpath "$1")
probe=$(realpath "$2")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
"$image" --appimage-extract >/dev/null
root="$work/squashfs-root"
lib="$root/usr/lib"
plugin="$lib/$(dpkg-architecture -qDEB_HOST_MULTIARCH)/matterleast/plugins/ad-openldap.so"
test -s "$plugin"
# Exercise the generated launcher in a disposable extraction, including hooks.
cp "$probe" "$root/usr/bin/ad-plugin-test"
patchelf --set-rpath '$ORIGIN/../lib' "$root/usr/bin/ad-plugin-test"
cat > "$root/usr/bin/matterleast" <<'PROBE'
#!/usr/bin/env bash
set -euo pipefail
lib=$1
test "$SASL_PATH" = "$lib/sasl2"
test "$KRB5_CONFIG" = "$HOME/krb5.conf"
test "$KRB5CCNAME" = MEMORY:smoke
test "$LDAPTLS_CACERT" = "$HOME/ca.pem"
LD_DEBUG=libs "$lib/../bin/ad-plugin-test" "$2" 2>plugin.log
LD_LIBRARY_PATH="$lib" LD_DEBUG=libs saslpluginviewer -c >mechanisms 2>sasl.log
grep -w GSSAPI mechanisms
PROBE
mkdir home
export HOME="$work/home"
export KRB5_CONFIG="$HOME/krb5.conf" KRB5CCNAME=MEMORY:smoke LDAPTLS_CACERT="$HOME/ca.pem"
unset LD_LIBRARY_PATH LD_PRELOAD SASL_PATH
"$root/AppRun" "$lib" "$plugin"
# The build host also has all these libraries. Reject accidental host fallback.
for name in ldap lber krb5 krb5support k5crypto sasl2 gssapi_krb5 gssapiv2; do
    log=plugin.log
    expected="$lib"
    case "$name" in
        gssapi_krb5) log=sasl.log ;;
        gssapiv2) log=sasl.log; expected="$lib/sasl2" ;;
    esac
    path=$(sed -n "s|.*calling init: \(.*\/lib$name\.so[^ ]*\).*|\1|p" "$log" | head -n1)
    test -n "$path"
    echo "$name loaded from $path"
    test "$(dirname "$(realpath -e "$path")")" = "$expected"
done
