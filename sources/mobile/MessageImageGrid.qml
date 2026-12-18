// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: grid
    property var media: []
    property var uploadLabels: ({})
    property var uploadProgress: ({})
    property var service: null
    property bool imagePreviewsVisible: true
    property bool previewLoadingEnabled: visible && Qt.application.state === Qt.ApplicationActive
    signal mediaActivated(int index)
    signal fileRequested(var file)
    readonly property var visibleIndices: media.map(function(file, index) { return index })
        .filter(function(index) { return grid.imagePreviewsVisible })
    readonly property var hiddenIndices: media.map(function(file, index) { return index })
        .filter(function(index) { return !grid.imagePreviewsVisible })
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
                previewLoadingEnabled: grid.previewLoadingEnabled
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
                visible: !!tile.file && !!tile.file.video
                anchors.centerIn: parent
                width: 48
                height: 48
                radius: 24
                color: "#99000000"
                Text { anchors.centerIn: parent; text: "▶"; color: "white"; font.pixelSize: 24 }
            }
            Rectangle {
                readonly property string uploadLabel: tile.file ? String(grid.uploadLabels[tile.file.id] || "") : ""
                readonly property int percent: tile.file ? Number(grid.uploadProgress[tile.file.id] ?? -1) : -1
                visible: uploadLabel.length > 0
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: 4
                height: uploadText.implicitHeight + 10 + (percent >= 0 ? 4 : 0)
                radius: 5
                color: MobileTheme.surface
                border.color: MobileTheme.secondaryText
                Text {
                    id: uploadText
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 4
                    text: parent.uploadLabel
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                    color: MobileTheme.primaryText
                    font.pixelSize: 12
                }
                ProgressBar {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 4
                    height: 3
                    visible: parent.percent >= 0
                    from: 0
                    to: 100
                    value: Math.max(0, parent.percent)
                }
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
            delegate: RowLayout {
                id: hiddenFile
                objectName: "hiddenImageFile"
                required property int modelData
                readonly property var file: grid.media[modelData] || ({})
                width: hiddenRows.width
                height: 40
                spacing: 4
                ToolButton {
                    icon.source: Qt.resolvedUrl("icons/media-download.svg")
                    icon.color: MobileTheme.primaryText
                    Accessible.name: qsTr("Download file")
                    onClicked: grid.fileRequested(hiddenFile.file)
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: String(hiddenFile.file.name || qsTr("Attachment"))
                    textFormat: Text.PlainText
                    color: MobileTheme.primaryText
                    elide: Text.ElideMiddle
                }
                Label {
                    text: String(grid.uploadLabels[hiddenFile.file.id] || "")
                    visible: text.length > 0
                    Layout.maximumWidth: hiddenRows.width / 3
                    elide: Text.ElideRight
                    font.pixelSize: 12
                    color: MobileTheme.secondaryText
                }
                ToolButton {
                    text: qsTr("Open")
                    onClicked: grid.mediaActivated(hiddenFile.modelData)
                }
            }
        }
    }
}
