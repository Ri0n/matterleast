// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

// Custom status is presentation metadata, not part of the user's name.
// Resolve it in the row's own server registry; no animated object for rows
// without a resolved status or enough room to display it.
Loader {
    id: root
    property var controller: null
    property string accountId: ""
    property string emojiName: ""
    property string statusText: ""
    property int glyphExtent: 18
    property bool fits: true
    property int emojiRevision: 0
    readonly property var presentation: controller && accountId.length && emojiName.length
        ? controller.accountEmojiPresentation(accountId, emojiName, emojiRevision) : ({})
    readonly property bool available: String(presentation.image || "").length > 0
        || String(presentation.raster || "").length > 0
    active: available && fits
    visible: active
    width: glyphExtent
    height: glyphExtent

    Connections {
        target: root.emojiName.length ? root.controller : null
        function onAccountEmojiChanged(account, name) {
            if (account === root.accountId && name === root.emojiName)
                ++root.emojiRevision
        }
    }
    sourceComponent: EmojiGlyph {
        presentation: root.presentation
        glyphExtent: root.glyphExtent
        customStatus: true
        rasterizeUnicode: true
        Accessible.role: Accessible.StaticText
        Accessible.name: root.statusText || root.emojiName
        HoverHandler { id: hover }
        ToolTip.text: root.statusText
        ToolTip.visible: hover.hovered && root.statusText.length > 0
    }
}
