// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
pragma Singleton
import QtQuick

QtObject {
    // Shared touch-fling policy in logical pixels, independent of device density.
    readonly property real maximumFlickVelocity: 10000
    readonly property real flickDeceleration: 1000
    property font chatFont
    property bool customChatFont: false
    property bool automaticImagePreviews: true
    property bool bubbleAllowTrailing: true
    property string scheme: "default"
    readonly property bool dark: colors.dark
    readonly property var colors: {
        MobileAppearance.revision
        return MobileAppearance.colors(scheme)
    }
    readonly property color windowBackground: colors.windowBackground
    readonly property color surface: colors.surface
    readonly property color headerBackground: colors.headerBackground
    readonly property color headerText: colors.headerText
    readonly property color primaryText: colors.primaryText
    readonly property color placeholderText: colors.placeholderText
    readonly property color secondaryText: colors.secondaryText
    readonly property color senderText: colors.senderText
    readonly property color accent: colors.accent
    readonly property color accentText: colors.accentText
    readonly property color divider: colors.divider
    readonly property color avatarPlaceholder: colors.avatarPlaceholder
    readonly property color sidebarSection: Qt.tint(windowBackground,
        Qt.rgba(surface.r, surface.g, surface.b, 0.72))
    readonly property color sidebarDragBackground: Qt.tint(surface,
        Qt.rgba(accent.r, accent.g, accent.b, dark ? 0.48 : 0.20))
    readonly property color sidebarSelected: Qt.tint(surface,
        Qt.rgba(accent.r, accent.g, accent.b, dark ? 0.75 : 0.30))
    readonly property color sidebarReadText: Qt.tint(primaryText,
        Qt.rgba(secondaryText.r, secondaryText.g, secondaryText.b, 0.65))
    function sidebarTextColor(muted: bool, prominent: bool): color {
        return muted ? secondaryText : prominent ? primaryText : sidebarReadText
    }

    // Chat decoration is independent of the application chrome.
    readonly property color chatBackground: colors.chatBackground
    readonly property color incomingBubble: colors.incomingBubble
    readonly property color outgoingBubble: colors.outgoingBubble
    readonly property real chatPatternOpacity: colors.chatPatternOpacity
}
