#!/usr/bin/env bash
# Align, sign and verify the final APK before CI can publish it.
set -euo pipefail

input_apk=$1
output_apk=$2
: "${ANDROID_SIGNING_KEYSTORE_BASE64:?Configure ANDROID_SIGNING_KEYSTORE_BASE64 in repository Actions secrets}"
: "${ANDROID_SIGNING_KEY_ALIAS:?Signing key alias is required}"
: "${ANDROID_SIGNING_STORE_PASSWORD:?Signing store password is required}"
: "${ANDROID_SIGNING_KEY_PASSWORD:?Signing key password is required}"
umask 077
sdk_root=${ANDROID_SDK_ROOT:-${ANDROID_HOME:?Android SDK path is required}}
build_tools=$(find "$sdk_root/build-tools" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -1)
test -x "$build_tools/zipalign"
test -x "$build_tools/apksigner"

signing_dir=$(mktemp -d)
trap 'rm -rf "$signing_dir"' EXIT
keystore="$signing_dir/signing.keystore"

printf '%s' "$ANDROID_SIGNING_KEYSTORE_BASE64" | base64 --decode > "$keystore"
mkdir -p "$(dirname "$output_apk")"

"$build_tools/zipalign" -P 16 -f 4 "$input_apk" "$signing_dir/aligned.apk"
"$build_tools/apksigner" sign --ks "$keystore" \
  --ks-key-alias "$ANDROID_SIGNING_KEY_ALIAS" \
  --ks-pass env:ANDROID_SIGNING_STORE_PASSWORD \
  --key-pass env:ANDROID_SIGNING_KEY_PASSWORD \
  --v4-signing-enabled false --out "$output_apk" "$signing_dir/aligned.apk"
"$build_tools/zipalign" -c -P 16 4 "$output_apk"
"$build_tools/apksigner" verify --verbose --print-certs "$output_apk"
