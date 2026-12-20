#!/usr/bin/env bash
# Only the image build needs network access. Keep the actual dependency source
# revisions, not MSVC libraries that are incompatible with the MinGW SDK.
set -euo pipefail
sdk=/opt/matterleast-sdk
fetch() {
    local name=$1 url=$2 commit work
    commit=$(python3 -c 'import json, re, sys; c=json.load(open(sys.argv[1]))[sys.argv[2]]; assert re.fullmatch("[0-9a-f]{40}", c); print(c)' "$sdk/pins.json" "$name")
    work=$(mktemp -d)
    git -C "$work" init --quiet
    git -C "$work" fetch --quiet --depth 1 "$url" "$commit"
    test "$(git -C "$work" rev-parse FETCH_HEAD)" = "$commit"
    mkdir -p "$sdk/sources/$name"
    git -C "$work" archive FETCH_HEAD | tar -xf - -C "$sdk/sources/$name"
    rm -rf "$work"
}
fetch qca https://github.com/psi-im/qca.git
fetch qtkeychain https://github.com/frankosterfeld/qtkeychain.git
fetch qite https://github.com/Ri0n/qite.git
