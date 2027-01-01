// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: root
    required property var controller
    property string emoji: ""
    property bool choosingEmoji: false
    property alias field: input
    property alias text: input.text
    property alias placeholderText: input.placeholderText
    property alias maximumLength: input.maximumLength
    signal editingStarted()
    Layout.fillWidth: true

    RowLayout {
        visible: !root.choosingEmoji
        Layout.fillWidth: true
        ToolButton {
            Layout.preferredWidth: 48
            Layout.preferredHeight: 48
            Accessible.name: qsTr("Choose emoji")
            contentItem: EmojiGlyph {
                customStatus: true
                presentation: root.visible ? root.controller.emojiPresentation(
                    root.emoji || "slightly_smiling_face", root.controller.emojiRevision) : ({})
            }
            onClicked: {
                Qt.inputMethod.commit()
                Qt.inputMethod.hide()
                root.choosingEmoji = true
            }
        }
        TextField {
            id: input
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            onActiveFocusChanged: if (activeFocus) root.editingStarted()
        }
        ToolButton {
            visible: root.emoji.length > 0
            icon.source: Qt.resolvedUrl("icons/close.svg")
            icon.color: MobileTheme.secondaryText
            Accessible.name: qsTr("Remove emoji")
            onClicked: root.emoji = ""
        }
    }
    Loader {
        Layout.fillWidth: true
        active: root.choosingEmoji && root.visible
        visible: active
        sourceComponent: MobileEmojiPicker {
            objectName: "fieldEmojiPicker"
            controller: root.controller
            active: visible
            onPicked: function(name) {
                root.emoji = name
                root.choosingEmoji = false
            }
            onCancelled: root.choosingEmoji = false
        }
    }
}
