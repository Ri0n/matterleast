#!/bin/sh
set -eu
data=$(mktemp -d)
trap 'rm -rf "$data"' EXIT
mkdir -p "$data/dbus-1/services"
cat > "$data/dbus-1/services/org.freedesktop.secrets.service" <<EOF
[D-BUS Service]
Name=org.freedesktop.secrets
Exec=/bin/sleep 6
EOF
XDG_DATA_HOME="$data" XDG_DATA_DIRS="$data" MATTERLEAST_TEST_STALLED_SERVICE=1 \
    dbus-run-session -- "$@"
