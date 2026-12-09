// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
pragma Singleton
import QtQuick

QtObject {
    property font chatFont
    property bool customChatFont: false
    property bool automaticImagePreviews: true
    readonly property color windowBackground: "#15212d"
    readonly property color chatBackground: "#152532"
    readonly property color surface: "#203442"
    readonly property color sidebarSection: Qt.tint(windowBackground,
        Qt.rgba(surface.r, surface.g, surface.b, 0.72))
    readonly property color sidebarDragBackground: Qt.tint(surface,
        Qt.rgba(accent.r, accent.g, accent.b, 0.48))
    readonly property color sidebarSelected: Qt.tint(surface,
        Qt.rgba(accent.r, accent.g, accent.b, 0.75))
    readonly property color headerBackground: "#1d3548"
    readonly property color headerText: "#f2f7fa"
    readonly property color incomingBubble: "#2b3e4d"
    readonly property color outgoingBubble: "#215d75"
    readonly property color primaryText: "#f2f7fa"
    readonly property color placeholderText: "#788d9e"
    readonly property color secondaryText: "#b7ced9"
    // Read conversations are less prominent, but still brighter than muted
    // ones. Use the current palette rather than reducing the whole row opacity.
    readonly property color sidebarReadText: Qt.tint(primaryText,
        Qt.rgba(secondaryText.r, secondaryText.g, secondaryText.b, 0.65))
    function sidebarTextColor(muted: bool, prominent: bool): color {
        return muted ? secondaryText : prominent ? primaryText : sidebarReadText
    }
    readonly property color senderText: "#94d9ef"
    readonly property color accent: "#2284a9"
    readonly property color divider: "#365163"
    readonly property color avatarPlaceholder: "#3b6578"
}
