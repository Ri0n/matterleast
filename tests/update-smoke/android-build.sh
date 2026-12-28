#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
fixture="$PWD/fixture"
python3 tests/update-smoke/feed.py "$fixture"
tools="$ANDROID_HOME/build-tools/35.0.0"
rev=$(python3 -c 'import json; print(json.load(open("dependencies.lock.json"))["android_openssl"]["commit"])')
[[ "$rev" =~ ^[0-9a-f]{40}$ ]]
git init -q tls
git -C tls sparse-checkout set ssl_3/x86_64
git -C tls fetch --depth=1 --filter=blob:none https://github.com/KDAB/android_openssl.git "$rev"
git -C tls checkout --detach FETCH_HEAD
for alias in app other; do
    keytool -genkeypair -keystore "$fixture/$alias.p12" -storepass android -keypass android \
        -alias "$alias" -keyalg RSA -validity 3 -dname "CN=Test $alias"
done
qt_cmake=$(find "$QT_ROOT_DIR" -type f -name qt-cmake -print -quit)
token=$(openssl rand -hex 16)
for n in 1 2; do
    "$qt_cmake" -S tests/update-smoke -B smoke -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DANDROID_PLATFORM=android-28 -DQT_ANDROID_DEPLOYMENT_TYPE=Release -DQT_ANDROID_SIGN_APK=OFF \
        -DFIXTURE="$fixture" -DGENERATION="$n" -DTOKEN="$token" -DTLS_DIR="$PWD/tls/ssl_3/x86_64"
    cmake --build smoke --target probe_make_apk --parallel 4
    apk=smoke/android-build/build/outputs/apk/release/android-build-release-unsigned.apk
    "$tools/aapt" dump badging "$apk" > "$fixture/badging"
    grep -F "package: name='org.example.updatesmoke' versionCode='$n' versionName='$n.0'" "$fixture/badging"
    "$tools/apksigner" sign --ks "$fixture/app.p12" --ks-pass pass:android --out "$fixture/$n.apk" "$apk"
done
"$tools/apksigner" sign --ks "$fixture/other.p12" --ks-pass pass:android --out "$fixture/other.apk" "$apk"
