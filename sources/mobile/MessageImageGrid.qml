// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: grid
    property var media: []
    property var service: null
    property bool imagePreviewsVisible: true
    signal mediaActivated(int index)
    readonly property var visibleIndices: media.map(function(file, index) { return index })
        .filter(function(index) { return grid.imagePreviewsVisible || grid.media[index].video })
    readonly property var hiddenIndices: media.map(function(file, index) { return index })
        .filter(function(index) { return !grid.imagePreviewsVisible && !grid.media[index].video })
    readonly property var gridLayout: MobileImageLayout.calculate(
        visibleIndices.map(function(index) { return grid.media[index] }), Math.floor(width))
    implicitHeight: Math.max(0, gridLayout.height) + hiddenRows.implicitHeight
    height: implicitHeight
    Repeater {
        model: grid.visibleIndices.length
        delegate: Rectangle {
            id: tile
            required property int index
            readonly property int mediaIndex: index < grid.visibleIndices.length ? grid.visibleIndices[index] : -1
            readonly property var file: grid.media[mediaIndex]
            objectName: file && file.video ? "videoPreviewTile" : "imagePreviewTile"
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
            Accessible.onPressAction: grid.mediaActivated(tile.mediaIndex)
            TapHandler { onTapped: grid.mediaActivated(tile.mediaIndex) }
        }
    }
    Column {
        id: hiddenRows
        y: Math.max(0, grid.gridLayout.height)
        width: grid.width
        spacing: 2
        Repeater {
            model: grid.hiddenIndices
            delegate: Button {
                id: hiddenFile
                objectName: "hiddenImageFile"
                required property int modelData
                width: hiddenRows.width
                height: 36
                flat: true
                text: String((grid.media[modelData] || {}).name || qsTr("Image"))
                contentItem: Text {
                    text: hiddenFile.text
                    color: MobileTheme.senderText
                    elide: Text.ElideMiddle
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: grid.mediaActivated(modelData)
            }
        }
    }
}
