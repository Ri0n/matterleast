#!/usr/bin/env bash
# Test the release's actual ELF dependency closure, without shipping a test
# executable or touching a user's keyring. Extraction avoids container FUSE.
set -euo pipefail
image=$(realpath "$1")
probe=$(realpath "$2")
qt_test=$(realpath "$3")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
"$image" --appimage-extract >/dev/null
root="$work/squashfs-root"
cp "$probe" "$root/usr/bin/keyring-probe"
# QtTest is a probe-only dependency from the exact Qt SDK used for this
# build. Add it to the disposable extraction, never to the release image.
cp -L "$qt_test" "$root/usr/lib/libQt6Test.so.6"
patchelf --set-rpath '$ORIGIN' "$root/usr/lib/libQt6Test.so.6"
patchelf --set-rpath '$ORIGIN/../lib' "$root/usr/bin/keyring-probe"
mkdir -m 700 "$work/home" "$work/runtime"
export HOME="$work/home" XDG_RUNTIME_DIR="$work/runtime"
export XDG_DATA_HOME="$HOME/.local/share" XDG_CONFIG_HOME="$HOME/.config"
export XDG_CURRENT_DESKTOP=XFCE DESKTOP_SESSION=xfce
unset LD_LIBRARY_PATH LD_PRELOAD QT_PLUGIN_PATH QML2_IMPORT_PATH
export MATTERLEAST_TEST_PACKAGED_KEYRING=1
timeout 60s dbus-run-session -- bash -ec '
    printf "%s" matterleast-ci-only | gnome-keyring-daemon --unlock --components=secrets
    # Verify the host service first, independently of the packaged client.
    printf "%s" test | secret-tool store --label="MatterLeast CI" app matterleast-ci
    test "$(secret-tool lookup app matterleast-ci)" = test
    secret-tool clear app matterleast-ci

    LD_DEBUG=libs "$1/usr/bin/keyring-probe" packagedKeyringRoundTrip 2>"$2/loader.log" || {
        cat "$2/loader.log"
        exit 1
    }
    # Assert what was actually initialized, not just what files are present.
    for soname in libsecret-1.so.0 libglib-2.0.so.0 libgobject-2.0.so.0 libgio-2.0.so.0; do
        loaded=$(sed -n "s/.*calling init: //p" "$2/loader.log" | grep -F "/$soname" | head -n 1)
        test "$(realpath "$loaded")" = "$(realpath "$1/usr/lib/$soname")"
        echo "$soname: $loaded"
    done
' -- "$root" "$work"
