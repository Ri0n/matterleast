// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Button {
    id: action
    flat: true
    property string symbol: ""
    readonly property int symbolWidth: symbol.length ? 20 : 0
    padding: 4
    implicitHeight: Math.max(32, caption.implicitHeight + 10)
    implicitWidth: caption.implicitWidth + symbolWidth + 8
    contentItem: Item {
        implicitWidth: caption.implicitWidth + action.symbolWidth
        implicitHeight: caption.implicitHeight + 3
        Image {
            visible: action.symbol.length > 0
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            sourceSize: Qt.size(48, 48)
            source: visible ? "image://sidebar-icons/" + action.symbol + "/" + String(caption.color).substring(1) : ""
        }
        Label {
            id: caption
            anchors.centerIn: parent
            anchors.horizontalCenterOffset: action.symbolWidth / 2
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
