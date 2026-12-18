#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
: "${IOS_SDK:?Set IOS_SDK first}"
: "${IOS_SSL:?Set IOS_SSL to a new absolute installation prefix}"
[[ "$IOS_SSL" == /* && "$IOS_SDK" == /* && ! -e "$IOS_SSL" ]]
src=$(mktemp -d)
trap 'rm -rf "$src"' EXIT
# OpenSSL 3.5.10. Override the target compiler so no xcrun is involved.
sha=938b2b47eb2a7c2d12fd0f23aa14b560249883ca
git -C "$src" init -q
git -C "$src" fetch --depth=1 https://github.com/openssl/openssl.git "$sha"
git -C "$src" checkout -q --detach "$sha"
cd "$src"
if [[ ${1:-device} == simulator ]]; then
    target=iossimulator-x86_64-xcrun
    export CFLAGS="-target x86_64-apple-ios18.0-simulator -isysroot $IOS_SDK -O2"
else
    target=ios64-xcrun
    export CC=clang AR=llvm-ar RANLIB=llvm-ranlib
    export CFLAGS="-target arm64-apple-ios${IOS_MIN:-18.0} -isysroot $IOS_SDK -O2"
fi
./Configure "$target" no-shared no-module no-tests no-apps no-docs \
    --prefix="$IOS_SSL" --libdir=lib
make -j"${JOBS:-4}" build_libs
make install_dev
