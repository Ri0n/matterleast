#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Run after checkout. Container jobs already have fresh apt lists from bootstrap.
set -euo pipefail
target=$1
mode=$2
packages=(build-essential libxss-dev libwayland-dev libhunspell-dev pkg-config openssl)
flags=(-DBUILD_TESTING=ON -DBUILD_MULTIMEDIA=ON -DWARNINGS_AS_ERRORS=ON
       -DMATTERLEAST_USE_KEYCHAIN=ON -DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON)
qt=6
case "$target" in
    ubuntu-22.04)
        qt=5
        extra="libqt5svg5, libqt5multimedia5-plugins, gstreamer1.0-libav" ;;
    ubuntu-24.04)
        # Qt 6.4 uses GStreamer for multimedia independently of the Calls module.
        extra="libqt6svg6, gstreamer1.0-plugins-base, gstreamer1.0-plugins-good, gstreamer1.0-libav" ;;
    ubuntu-26.04|ubuntu-26.10|debian-13)
        extra="libqt6svg6, qt6-svg-plugins" ;;
    *) echo "Unsupported distribution $target" >&2; exit 1 ;;
esac

if [[ $target == debian-13 ]]; then
    packages+=(ninja-build)
    flags+=(-G Ninja -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
if [[ $mode == package || $target == debian-13 ]]; then
    packages+=(dpkg-dev fakeroot libsasl2-modules-gssapi-mit)
    read -r -a runtime <<< "${extra//,/}"
    packages+=("${runtime[@]}")
    flags+=(-DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX=/usr "-DMATTERLEAST_DEBIAN_EXTRA_DEPENDS=$extra")
else
    flags+=(-DCMAKE_BUILD_TYPE=Release -DMATTERLEAST_ENABLE_AI=ON)
fi
if [[ $mode == ci ]]; then
    flags+=("-DCMAKE_DISABLE_FIND_PACKAGE_Qt${qt}Qml=ON" "-DCMAKE_DISABLE_FIND_PACKAGE_Qt${qt}Quick=ON")
fi
if [[ $mode == ci && $target == ubuntu-24.04 ]]; then
    packages+=(gdb libqt6svg6)
else
    packages+=(libldap-dev libkrb5-dev libsasl2-dev)
    flags+=(-DMATTERLEAST_BUILD_AD_OPENLDAP=ON)
fi

if [[ $qt == 5 ]]; then
    packages+=(qtbase5-dev qttools5-dev libqt5svg5-dev qtmultimedia5-dev libqt5websockets5-dev
               libqt5sql5-sqlite qtkeychain-qt5-dev libqca-qt5-2-dev libqca-qt5-2-plugins)
    flags+=(-DQT_6=OFF)
else
    packages+=(qt6-base-dev qt6-tools-dev qt6-svg-dev qt6-multimedia-dev qt6-websockets-dev
               libqt6sql6-sqlite qtkeychain-qt6-dev)
    flags+=(-DQT_6=ON)
    if [[ $mode == ci && $target == debian-13 ]]; then
        packages+=(libssl-dev)
        flags+=(-DMATTERLEAST_BUNDLED_QCA=ON)
    else
        packages+=(libqca-qt6-dev libqca-qt6-plugins)
    fi
fi
# Jammy has GStreamer 1.20. Calls requires 1.24 or newer.
if [[ $mode == package && $target != ubuntu-22.04 ]]; then
    packages+=(libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libgstreamer-plugins-bad1.0-dev
               gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad
               gstreamer1.0-nice libx11-dev libxrandr-dev)
    flags+=(-DMATTERLEAST_BUILD_CALLS_GSTREAMER=ON)
fi

apt=(apt-get)
if (( EUID != 0 )); then
    apt=(sudo apt-get)
    "${apt[@]}" update
fi
options=(-y)
if [[ $mode == package || $target == debian-13 ]]; then options+=(--no-install-recommends); fi
DEBIAN_FRONTEND=noninteractive "${apt[@]}" install "${options[@]}" "${packages[@]}"
if [[ $target == debian-13 ]]; then
    test "$(qmake6 -query QT_VERSION)" = 6.8.2
fi
cmake -S . -B build "${flags[@]}"
