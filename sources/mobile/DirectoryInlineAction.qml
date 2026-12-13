// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Button {
    id: action
    flat: true
    padding: 4
    implicitHeight: Math.max(32, caption.implicitHeight + 10)
    implicitWidth: caption.implicitWidth + 8
    contentItem: Item {
        implicitWidth: caption.implicitWidth
        implicitHeight: caption.implicitHeight + 3
        Label {
            id: caption
            anchors.centerIn: parent
            text: action.text
            color: action.enabled ? MobileTheme.senderText : MobileTheme.secondaryText
            textFormat: Text.PlainText
            font.pixelSize: 13
        }
        Canvas {
            id: underlineCanvas
            anchors.left: caption.left
            anchors.right: caption.right
            anchors.top: caption.bottom
            height: 2
            visible: action.enabled
            onWidthChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.clearRect(0, 0, width, height)
                ctx.fillStyle = caption.color
                for (let x = 0; x < width; x += 3)
                    ctx.fillRect(x, 0, 1, 1)
            }
            Connections {
                target: caption
                function onColorChanged() { underlineCanvas.requestPaint() }
            }
        }
    }
    background: Rectangle {
        radius: 4
        color: action.down || action.visualFocus ? MobileTheme.divider : "transparent"
    }
}
