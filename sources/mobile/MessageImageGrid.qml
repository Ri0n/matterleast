// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: grid
    property var media: []
    property var service: null
    signal mediaActivated(int index)
    readonly property var gridLayout: MobileImageLayout.calculate(media, Math.floor(width))
    implicitHeight: gridLayout.height
    height: implicitHeight
    Repeater {
        model: grid.media.length
        delegate: Rectangle {
            id: tile
            required property int index
            readonly property var file: grid.media[index]
            readonly property var tileGeometry: grid.gridLayout.items[index] || ({})
            x: tileGeometry.x || 0
            y: tileGeometry.y || 0
            width: tileGeometry.tileWidth || 0
            height: tileGeometry.tileHeight || 0
            radius: 5
            color: MobileTheme.surface
            clip: true
            MobileAttachmentImage {
                id: preview
                anchors.fill: parent
                service: grid.service
                fileId: tile.file ? tile.file.id : ""
            }
            Text {
                anchors.fill: parent
                anchors.margins: 6
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                visible: !preview.ready
                text: preview.loading ? qsTr("Loading…") : (tile.file ? tile.file.name : "")
                color: MobileTheme.secondaryText
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
            }
            Rectangle {
                visible: !!tile.file && tile.file.video
                anchors.centerIn: parent
                width: 48
                height: 48
                radius: 24
                color: "#99000000"
                Text { anchors.centerIn: parent; text: "▶"; color: "white"; font.pixelSize: 24 }
            }
            Accessible.role: Accessible.Button
            Accessible.name: tile.file ? tile.file.name : ""
            Accessible.onPressAction: grid.mediaActivated(tile.index)
            TapHandler { onTapped: grid.mediaActivated(tile.index) }
        }
    }
}
