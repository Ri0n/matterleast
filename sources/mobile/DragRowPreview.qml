// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick

Item {
    id: preview
    property real offsetY: 0
    property var images: []
    property bool ready: false
    property int generation: 0
    enabled: false

    function clear() {
        ++generation
        ready = false
        images = []
    }

    // Snapshot the presented rows once. A texture tied to a live delegate
    // would show a different conversation after TreeView recycles that row.
    function capture(items) {
        clear()
        const ticket = generation
        const result = []
        let pending = items.length
        if (!pending)
            return
        function completed() {
            if (--pending === 0 && ticket === generation) {
                images = result
                ready = result.length > 0
            }
        }
        for (const item of items) {
            const origin = item.mapToItem(preview, 0, 0)
            const w = item.width
            const h = item.height
            if (!item.grabToImage(function(image) {
                if (ticket !== generation)
                    return
                result.push({image: image, x: origin.x, y: origin.y, width: w, height: h})
                completed()
            }))
                completed()
        }
    }

    Repeater {
        model: preview.images
        delegate: Rectangle {
            id: tile
            required property var modelData
            x: modelData.x
            y: modelData.y + preview.offsetY
            width: modelData.width
            height: modelData.height
            color: MobileTheme.windowBackground
            Rectangle {
                anchors.fill: parent
                anchors.margins: 3
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                radius: 10
                color: MobileTheme.sidebarDragBackground
                border.color: MobileTheme.accent
            }
            Image {
                anchors.fill: parent
                source: tile.modelData.image.url
                cache: false
                fillMode: Image.Stretch
            }
        }
    }
}
