#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
export PATH="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
cmake --build build-android --target matterleast-mobile --parallel 4
test ! -d build-android/_deps/matterleast_qca-build
test ! -d build-android/_deps/matterleast_qtkeychain-build
app=$(find build-android -name 'libmatterleast-mobile*.so' -print -quit)
test -s "$app"
if grep -m1 -E '/qmltooling/|libQt6(Widgets|Test|QuickControls2(FluentWinUI3|Material|Imagine|Fusion|Universal))|libq(offscreen|minimal)_' build-android/app.map; then
  echo "::error::Unexpected Qt code in the static application"
  exit 1
fi
if grep -m1 -E 'lib(qca-ossl|qca-cyrus-sasl|sasl2)\.a\(' build-android/app.map; then
  echo "::error::Unexpected XMPP dependencies in the static application"
  exit 1
fi
for plugin in QAndroidIntegrationPlugin QTlsBackendOpenSSL QSQLiteDriverPlugin QGifPlugin QFFmpegMediaPlugin QAndroidMediaPlugin QtQuickControls2BasicStylePlugin qca_android; do
  grep -Fq "qt_static_plugin_${plugin}()" build-android/app.map
done
llvm-readelf -d "$app" | tee dynamic.txt
sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p' dynamic.txt > needed.txt
grep -Fx libc.so needed.txt
if grep -Ev '^lib(android|log|c|dl|m|z|EGL|GLESv[23]|aaudio|jnigraphics|mediandk|OpenSLES)\.so$' needed.txt; then
  echo "::error::Unexpected dynamic dependency"
  exit 1
fi
llvm-nm -D --defined-only "$app" > exports.txt
grep -w JNI_OnLoad exports.txt
grep -w main exports.txt
if grep -Ev ' (JNI_OnLoad|Java_[[:alnum:]_]+|main)$' exports.txt; then exit 1; fi
if [[ $ANDROID_BUILD_TYPE == Release ]]; then
    llvm-strip --strip-unneeded "$app" -o build-android/application.so
else
    cp "$app" build-android/application.so
fi
stat --format='%s bytes' build-android/application.so
ndk="$ANDROID_SDK_ROOT/ndk/27.2.12479018"
if [[ ! -e "$ndk" ]]; then ln -s "$ANDROID_NDK_ROOT" "$ndk"; fi
tools=$(find "$ANDROID_SDK_ROOT/build-tools" -name aapt | sort -V | tail -1)
python3 "$RUNNER_TEMP/sdk/package.py" "$RUNNER_TEMP/sdk" build-android build-android/sources/mobile/android-build "$(basename "$(dirname "$tools")")" sources/mobile
# Hosted runners share Maven Central rate limits. Keep Central as fallback.
sed -i '/mavenCentral()/i\        maven { url = uri("https://maven-central.storage-download.googleapis.com/maven2/") }' build-android/sources/mobile/android-build/build.gradle
(cd build-android/sources/mobile/android-build && bash gradlew "assemble$ANDROID_BUILD_TYPE")
apk="$ANDROID_APK_FILE"
# Firebase's AndroidX DataStore AAR can add its own native counter.
unzip -Z1 "$apk" | grep -E '\.so$' | sort | tee native-libraries.txt
main=lib/arm64-v8a/libmatterleast-mobile_arm64-v8a.so
if [[ ${1:-} == --firebase ]]; then
    sed -i '\|^lib/arm64-v8a/libdatastore_shared_counter\.so$|d' native-libraries.txt
fi
diff -u <(echo "$main") native-libraries.txt
