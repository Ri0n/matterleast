// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ItemDelegate {
    id: preview
    required property var reference
    signal activated()
    enabled: !!reference.id
    implicitHeight: 54
    padding: 6
    background: Rectangle {
        radius: 6
        color: MobileTheme.surface
        Rectangle {
            width: 3
            height: parent.height
            radius: 1
            color: MobileTheme.senderText
        }
    }
    contentItem: ColumnLayout {
        spacing: 2
        Label {
            Layout.fillWidth: true
            text: String(preview.reference.title || "")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: MobileTheme.senderText
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            text: String(preview.reference.text || "")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: MobileTheme.primaryText
        }
    }
    onClicked: activated()
}
