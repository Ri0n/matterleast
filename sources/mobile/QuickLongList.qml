// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

// Delegate model contains only materialized rows near the viewport. It owns
// neither the logical history nor the geometry, both are supplied by C++.
Flickable {
    id: viewport
    required property var timeline
    required property Component rowDelegate
    clip: true
    contentWidth: width
    contentHeight: Math.max(height, timeline.extent)
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick

    function syncViewport() {
        timeline.setViewport(contentY, height, width)
    }
    onContentYChanged: syncViewport()
    onHeightChanged: syncViewport()
    onWidthChanged: syncViewport()
    Component.onCompleted: {
        syncViewport()
        timeline.jumpToEnd()
    }
    Connections {
        target: viewport.timeline
        function onOffsetRequested(offset) {
            viewport.contentY = offset
        }
    }
    Repeater {
        model: viewport.timeline
        delegate: viewport.rowDelegate
    }
    ScrollBar.vertical: ScrollBar {}
}
