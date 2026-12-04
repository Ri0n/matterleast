// SPDX-License-Identifier: MIT
import QtQuick

Item {
    id: root
    property var presentation: ({})
    readonly property string glyph: String(presentation.glyph || "")
    property int glyphExtent: 24
    property bool rasterizeUnicode: false
    readonly property string imageSource: String(presentation.image || "")
        || (rasterizeUnicode ? String(presentation.raster || "") : "")
    readonly property bool hasImage: imageSource.length > 0
    implicitHeight: glyphExtent
    implicitWidth: hasImage ? glyphExtent : Math.max(glyphExtent, Math.min(88, label.implicitWidth))
    Text {
        id: label
        anchors.fill: parent
        visible: !root.hasImage || image.status !== Image.Ready
        text: root.glyph || ":" + String(root.presentation.name || "") + ":"
        textFormat: Text.PlainText
        font.pixelSize: root.glyph.startsWith(":") ? 12 : Math.max(12, root.glyphExtent - 4)
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: MobileTheme.primaryText
    }
    Image {
        id: image
        anchors.centerIn: parent
        width: Math.min(root.width, root.glyphExtent)
        height: Math.min(root.height, root.glyphExtent)
        sourceSize: Qt.size(72, 72)
        source: root.imageSource
        fillMode: Image.PreserveAspectFit
        visible: root.hasImage && status === Image.Ready
    }
}
