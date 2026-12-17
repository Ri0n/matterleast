#!/usr/bin/env bash
# Compile the shipped Widgets client, not host-executable tests.
set -euo pipefail
arch=arm64
qca="$PWD/.osxcross-qca"
target=$(python3 -c 'import json; print(json.load(open("dependencies.lock.json"))["macos_openssl"]["deployment_target"])')
compiler=$(command -v oa64-clang)
sysroot=$(find /osxcross/SDK -maxdepth 1 -name 'MacOSX*.sdk' -print -quit)
test -d "$sysroot"
ar=$(find /osxcross/bin -maxdepth 1 -name 'aarch64-apple-darwin*-ar' -print -quit)
if [[ -z "$ar" ]]; then
    ar=$(find /osxcross/bin -maxdepth 1 -name 'arm64-apple-darwin*-ar' -print -quit)
fi
test -n "$ar"
tool_prefix=$(echo "$ar" | sed 's/-ar$//')
echo "Target $arch, minimum macOS $target, SDK $sysroot, compiler $compiler"
"$compiler" --version
ccache --version
python3 scripts/macos_macho.py "$arch" "$target" \
    "$qca/lib/libqca3-qt6.3.dylib" "$qca/lib/qca3-qt6/crypto/libqca-ossl.dylib" \
    "$qca/lib/libcrypto.3.dylib" "$qca/lib/libssl.3.dylib"
export MACOSX_DEPLOYMENT_TARGET="$target"
# Linux moc does not apply the macOS-only CMake framework include heuristic.
# Pass explicit framework search paths, using the target SDK's headers.
cmake -S . -B build-osxcross -G Ninja \
    "-DCMAKE_TOOLCHAIN_FILE=$PWD/.github/osxcross/toolchain.cmake" \
    "-DML_OSXCROSS_ARCH=$arch" \
    "-DML_OSXCROSS_TARGET=$target" \
    "-DML_OSXCROSS_SYSROOT=$sysroot" \
    "-DML_OSXCROSS_COMPILER=$compiler" \
    "-DML_OSXCROSS_TOOL_PREFIX=$tool_prefix" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH=/opt/qt-target/current \
    -DQt6_DIR=/opt/qt-target/current/lib/cmake/Qt6 \
    -DQT_HOST_PATH=/opt/qt-host/current \
    "-DCMAKE_AUTOMOC_MOC_OPTIONS=-F/opt/qt-target/current/lib;-I/opt/qt-target/current/include" \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
    -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache \
    -DCMAKE_EXE_LINKER_FLAGS=-Wl,-headerpad_max_install_names \
    -DCMAKE_MODULE_LINKER_FLAGS=-Wl,-headerpad_max_install_names \
    -DCMAKE_SHARED_LINKER_FLAGS=-Wl,-headerpad_max_install_names \
    -DQT_6=ON -DBUILD_TESTING=OFF -DBUILD_MULTIMEDIA=ON \
    -DMATTERLEAST_USE_KEYCHAIN=ON -DMATTERLEAST_BUNDLED_QCA=OFF \
    "-DMATTERLEAST_QCA_SDK_ROOT=$qca" -DMATTERLEAST_ENABLE_UPDATE_CHECKS=OFF
ccache --zero-stats
jobs=$(nproc)
if (( jobs > 4 )); then jobs=4; fi
cmake --build build-osxcross --parallel "$jobs"
ccache --show-stats
# Record the exact compiler-tools prefix for packaging in a separate step.
printf '%s\n' "$tool_prefix" > build-osxcross/tool-prefix.txt
