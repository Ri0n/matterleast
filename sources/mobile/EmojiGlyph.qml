// SPDX-License-Identifier: MIT
import QtQuick

Item {
    id: root
    property var presentation: ({})
    readonly property string glyph: String(presentation.glyph || "")
    property int glyphExtent: 24
    property bool customStatus: false
    // Use the same bounded image in picker cells and reaction chips. Some
    // Android emoji fonts place Quick text well outside the delegate.
    readonly property string imageSource: String(presentation.image || "")
        || String(presentation.raster || "")
    readonly property bool hasImage: imageSource.length > 0
    readonly property bool animated: !!presentation.animated
    readonly property string animationSource: String(presentation.animationSource || imageSource)
    // Effective visibility includes clipping by a scrolled list/grid, not
    // just the Item's visible flag. Bind only for actual animated assets.
    readonly property bool animationVisible: {
        if (MobileAppearance.emojiAnimationMode < (customStatus ? 2 : 1) || !animated || !visible || Qt.application.state === Qt.ApplicationSuspended
                || Qt.application.state === Qt.ApplicationHidden)
            return false
        var l = 0, t = 0, r = width, b = height
        for (var item = root; item && item.parent; item = item.parent) {
            l += item.x; r += item.x; t += item.y; b += item.y
            if (item.parent.clip) {
                l = Math.max(l, 0); t = Math.max(t, 0)
                r = Math.min(r, item.parent.width); b = Math.min(b, item.parent.height)
                if (r <= l || b <= t)
                    return false
            }
        }
        return true
    }
    implicitHeight: glyphExtent
    implicitWidth: hasImage ? glyphExtent : Math.max(glyphExtent, Math.min(88, label.implicitWidth))
    Text {
        id: label
        anchors.fill: parent
        visible: !root.hasImage || (image.status !== Image.Ready
            && (!animationLoader.item || !animationLoader.item.ready))
        text: root.hasImage && image.status === Image.Ready
            ? "" : root.glyph || ":" + String(root.presentation.name || "") + ":"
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
            && (!animationLoader.item || !animationLoader.item.ready)
    }
    Loader {
        id: animationLoader
        anchors.fill: image
        active: root.animated && MobileAppearance.emojiAnimationMode >= (root.customStatus ? 2 : 1)
        sourceComponent: MobileAnimatedEmoji {
            objectName: "animatedEmojiFrame"
            source: root.animationSource
            active: root.animationVisible
        }
    }
}
