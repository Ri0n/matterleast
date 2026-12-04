// SPDX-License-Identifier: MIT
import QtQuick

Item {
    id: root
    property var presentation: ({})
    readonly property string glyph: String(presentation.glyph || "")
    readonly property bool hasImage: String(presentation.image || "").length > 0
    implicitHeight: 24
    implicitWidth: hasImage ? 24 : Math.max(24, Math.min(88, label.implicitWidth))
    Text {
        id: label
        anchors.fill: parent
        visible: !root.hasImage || image.status !== Image.Ready
        text: root.glyph || ":" + String(root.presentation.name || "") + ":"
        textFormat: Text.PlainText
        font.pixelSize: root.glyph.startsWith(":") ? 12 : 20
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: MobileTheme.primaryText
    }
    Image {
        id: image
        anchors.centerIn: parent
        width: Math.min(root.width, 24)
        height: Math.min(root.height, 24)
        sourceSize: Qt.size(72, 72)
        source: root.hasImage ? root.presentation.image : ""
        fillMode: Image.PreserveAspectFit
        visible: root.hasImage && status === Image.Ready
    }
}
