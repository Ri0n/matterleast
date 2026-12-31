#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Sourced by the terminal CI and DEB jobs after apt-get update.

install_tui_dependencies() {
    local -a as_root=()
    if (( EUID != 0 )); then as_root=(sudo); fi
    "${as_root[@]}" env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        cmake ninja-build libssl-dev pkg-config qt6-base-dev qt6-websockets-dev \
        libqt6sql6-sqlite qt6-tools-dev qt6-l10n-tools qtkeychain-qt6-dev libtermpaint-dev "$@"
}

configure_tui() {
    cmake -S . -G Ninja -DQT_6=ON -DMATTERLEAST_BUILD_TUI=ON -DMATTERLEAST_BUNDLED_QCA=ON \
        -DMATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN=ON -DCMAKE_DISABLE_FIND_PACKAGE_Qt6Gui=ON "$@"
}

build_tui_deb() {
    local output=$1 version=$2
    install_tui_dependencies build-essential dpkg-dev
    configure_tui -B tui-deb -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
    cmake --build tui-deb --target matterleast-tui --parallel 4
    cmake --install tui-deb --prefix "$PWD/tui-stage"
    mkdir -p package
    bash scripts/package-tui-deb.sh tui-stage/bin/matterleast-tui "$output"
    test "$(dpkg-deb -f "$output" Version)" = "$version"
    test "$(dpkg-deb -f "$output" Architecture)" = amd64
}
