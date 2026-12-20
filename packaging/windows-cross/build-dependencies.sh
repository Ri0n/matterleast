#!/usr/bin/env bash
# Compile both libraries once, with the exact target Qt and compiler in the
# base SDK. Install relocatable CMake packages, not a dependency build tree.
set -euo pipefail
sdk=/opt/matterleast-sdk
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CCACHE_DISABLE=1
pin() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$sdk/pins.json" "$1"; }
qt_version=$("$QT_HOST_PATH/libexec/moc" -v 2>&1 | sed -n 's/^moc \([0-9][0-9.]*\)$/\1/p')
[[ "$qt_version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
configure() {
    local name=$1
    shift
    WINDOWS_SOURCE_DIR="$sdk/sources/$name" WINDOWS_BUILD_DIR="$work/$name" \
        bash /opt/ci-toolkit/windows/configure.sh \
        "-DCMAKE_INSTALL_PREFIX=$sdk/$name" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=OFF "$@"
    cmake --build "$work/$name" --parallel "${SDK_BUILD_JOBS:-4}"
    cmake --install "$work/$name"
    printf '%s\n' "$qt_version" > "$sdk/$name/QT-SDK-VERSION.txt"
}
# QCA 3.5.2 installs the WinCrypto archive, but only exports the core target.
# Add the provider to the existing export set, keeping its complete upstream
# link interface (Qt, QCA and Windows CNG libs). No C++ source is changed.
python3 - "$sdk/sources/qca/plugins/qca-wincrypto/CMakeLists.txt" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
source = path.read_text()
old = "    install(TARGETS qca-wincrypto\n"
new = ("    set_target_properties(qca-wincrypto PROPERTIES EXPORT_NAME WinCrypto)\n"
       "    install(TARGETS qca-wincrypto EXPORT ${QCA_CONFIG_NAME_BASE}Targets\n")
if source.count(old) != 1:
    sys.exit("Review the QCA WinCrypto export for this revision")
path.write_text(source.replace(old, new))
PY
providers=()
for provider in android botan cyrus-sasl gcrypt gnupg logger nss ossl pkcs11 softstore wincrypto; do
    enabled=no
    if [[ "$provider" == wincrypto ]]; then enabled=yes; fi
    providers+=("-DWITH_${provider}_PLUGIN=$enabled")
done
configure qca \
    "-DQCA_VERSION=$(pin qca_version)" -DQCA_INSTALL_IN_QT_PREFIX=OFF \
    -DBUILD_WITH_QT6=ON -DBUILD_TESTS=OFF -DBUILD_TOOLS=OFF \
    -DBUILD_PLUGINS=wincrypto -DLOAD_SHARED_PLUGINS=OFF \
    -DDEVELOPER_MODE=OFF -DCMAKE_DISABLE_FIND_PACKAGE_Doxygen=TRUE \
    "${providers[@]}"
test -f "$sdk/qca/lib/libqca3-qt6.a"
test -f "$sdk/qca/lib/qca3-qt6/crypto/libqca-wincrypto.a"
grep -F 'add_library(Qca3::WinCrypto STATIC IMPORTED)' "$sdk/qca/lib/cmake/Qca3-qt6/Qca3-qt6Targets.cmake"
pin qca > "$sdk/qca/QCA-SDK-COMMIT.txt"
configure qtkeychain \
    -DBUILD_WITH_QT5=OFF -DBUILD_TESTING=OFF -DBUILD_TEST_APPLICATION=OFF \
    -DBUILD_TRANSLATIONS=OFF -DBUILD_QTQUICK_DEMO=OFF -DUSE_CREDENTIAL_STORE=ON
# Check that these are static target archives and installed CMake packages.
test -f "$sdk/qtkeychain/lib/libqt6keychain.a"
test -f "$sdk/qtkeychain/lib/cmake/Qt6Keychain/Qt6KeychainConfig.cmake"
pin qtkeychain > "$sdk/qtkeychain/QTKEYCHAIN-SDK-COMMIT.txt"
