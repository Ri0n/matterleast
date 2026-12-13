// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick

Flickable {
    maximumFlickVelocity: MobileTheme.maximumFlickVelocity
    flickDeceleration: MobileTheme.flickDeceleration
    id: strip
    default property alias actions: row.data
    property alias spacing: row.spacing
    implicitWidth: 0
    implicitHeight: 48
    contentWidth: row.implicitWidth
    contentHeight: height
    clip: true
    flickableDirection: Flickable.HorizontalFlick
    boundsBehavior: Flickable.StopAtBounds
    interactive: contentWidth > width
    onContentWidthChanged: returnToBounds()
    onWidthChanged: returnToBounds()
    property Item actionRow: Row {
        id: row
        parent: strip.contentItem
        height: strip.height
    }
}
