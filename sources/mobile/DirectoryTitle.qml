// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

// The name consumes only its natural width. Status gets the remaining space,
// without a reserved column or a fixed fraction of the viewport.
Item {
    id: root
    property string name: ""
    property string statusText: ""
    property var statusEmoji: ({})
    property bool hasEmoji: false
    property bool profileClickable: false
    signal profileRequested()
    FontMetrics { id: nameMetrics; font: nameLabel.font }
    readonly property real statusGap: nameMetrics.advanceWidth("00")
    implicitHeight: Math.max(nameLabel.implicitHeight, statusLabel.implicitHeight,
                             hasEmoji ? emoji.glyphExtent : 0)
    implicitWidth: nameLabel.implicitWidth + (hasEmoji || statusText.length ? statusGap : 0)
        + (hasEmoji ? emoji.implicitWidth : 0)
        + (statusText.length ? statusLabel.implicitWidth + (hasEmoji ? 4 : 0) : 0)
    Label {
        id: nameLabel
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(implicitWidth, root.width)
        text: root.name
        textFormat: Text.PlainText
        elide: Text.ElideRight
        TapHandler {
            enabled: root.profileClickable
            onTapped: root.profileRequested()
        }
    }
    EmojiGlyph {
        id: emoji
        anchors.verticalCenter: parent.verticalCenter
        x: nameLabel.width + root.statusGap
        width: Math.min(implicitWidth, Math.max(0, root.width - x))
        visible: root.hasEmoji && width >= glyphExtent
        glyphExtent: 18
        customStatus: true
                            presentation: root.statusEmoji
    }
    Label {
        id: statusLabel
        anchors.verticalCenter: parent.verticalCenter
        x: nameLabel.width + root.statusGap + (emoji.visible ? emoji.width + 4 : 0)
        width: Math.min(implicitWidth, Math.max(0, root.width - x))
        visible: root.statusText.length > 0 && width > 0
        text: root.statusText
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: Qt.rgba(MobileTheme.primaryText.r, MobileTheme.primaryText.g, MobileTheme.primaryText.b, 0.70)
    }
}
