// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick

Rectangle {
    color: MobileTheme.chatBackground
    clip: true
    Image {
        anchors.fill: parent
        source: Qt.resolvedUrl("artwork/chat-pattern.svg")
        sourceSize: Qt.size(320, 320)
        fillMode: Image.Tile
        horizontalAlignment: Image.AlignLeft
        verticalAlignment: Image.AlignTop
        opacity: 0.18
    }
}
