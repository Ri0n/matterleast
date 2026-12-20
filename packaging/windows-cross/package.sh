#!/usr/bin/env bash
# Generate both formats from the shared runtime install rules.
set -euo pipefail
src=$1
build=$(cd "$2" && pwd)
out="$build/packages"
version=$(cat "$build/matterleast-version.txt")
identity=$(cat "$build/matterleast-install-id.txt")
case "$identity" in
    "v$version") asset="matterleast-$version-windows-x64-portable.zip";;
    nightly-*) asset="matterleast-$version-$identity-windows-x64-portable.zip";;
    *) echo "Unexpected Windows install identity: $identity" >&2; exit 1;;
esac
# Never reuse a stage containing an old version of a binary or signature.
mkdir -p "$out"
rm -f "$out/windows-x64.json" "$out/windows-x64.json.sig"
stage=$(mktemp -d "$out/stage.XXXXXX")
trap 'rm -rf "$stage"' EXIT
cmake --install "$build" --prefix "$stage/MatterLeast" --component Runtime
test -f "$stage/MatterLeast/MatterLeastLauncher.exe"
test -f "$stage/MatterLeast/versions/$identity/MatterLeast/bin/matterleast.exe"
rm -f "$out/$asset"
(cd "$stage" && zip -q -r "$out/$asset" MatterLeast)
if ! cpack --config "$build/CPackConfig.cmake" -G NSIS -B "$out" \
    -D CPACK_COMPONENTS_ALL=Runtime; then
    find "$out" -name NSISOutput.log -exec cat {} \;
    exit 1
fi
nsis=$(find "$out/_CPack_Packages" -name project.nsi -print -quit)
test -n "$nsis"
grep -F 'InstallDir "$LOCALAPPDATA\Programs\MatterLeast"' "$nsis"
grep -F 'RequestExecutionLevel user' "$nsis"
grep -F 'SetShellVarContext current' "$nsis"
# The corporate update pointer is opt-in; the private key never enters the image.
if [[ -n "${WINDOWS_UPDATE_PACKAGE_URL:-}" || -n "${WINDOWS_UPDATE_SIGNING_KEY_FILE:-}" ]]; then
    : "${WINDOWS_UPDATE_PACKAGE_URL:?Set the exact HTTPS URL for this portable ZIP}"
    : "${WINDOWS_UPDATE_SIGNING_KEY_FILE:?Set the mounted update manifest signing key}"
    if [[ "$identity" == "v$version" ]]; then
        channel=(--channel stable --release-tag "$identity")
    else
        channel=(--channel nightly --build-id "$identity")
    fi
    # Match the public key embedded in the binaries, not merely the private
    # key used by the signing command. A custom server requires signed updates.
    verify_key=$(sed -n 's/^MATTERLEAST_UPDATE_VERIFY_KEY_FILE:FILEPATH=//p' "$build/CMakeCache.txt")
    test -n "$verify_key" && test -r "$verify_key"
    python3 "$src/scripts/make-windows-update-manifest.py" "${channel[@]}" \
        --asset "$out/$asset" --package-url "$WINDOWS_UPDATE_PACKAGE_URL" \
        --output "$stage/windows-x64.json"
    bash "$src/scripts/sign-update-manifest.sh" "$stage/windows-x64.json" "$WINDOWS_UPDATE_SIGNING_KEY_FILE"
    openssl dgst -sha256 -verify "$verify_key" \
        -signature "$stage/windows-x64.json.sig" "$stage/windows-x64.json"
    mv "$stage/windows-x64.json" "$stage/windows-x64.json.sig" "$out/"
fi
