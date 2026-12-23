// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: picker
    required property var controller
    property bool active: false
    signal picked(string name)
    signal cancelled()
    spacing: 6
    onActiveChanged: {
        if (active) {
            search.text = ""
            skin.currentIndex = controller.defaultEmojiSkinTone()
            gender.currentIndex = controller.defaultEmojiGender()
            debounce.restart()
        } else
            debounce.stop()
    }
    TextField {
        id: search
        Layout.fillWidth: true
        placeholderText: qsTr("Search emoji")
        onTextChanged: if (picker.active) debounce.restart()
    }
    RowLayout {
        Layout.fillWidth: true
        BackComboBox {
            id: category
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            model: [qsTr("Smileys"), qsTr("People"), qsTr("Components"), qsTr("Nature"), qsTr("Food"),
                    qsTr("Travel"), qsTr("Activities"), qsTr("Objects"), qsTr("Symbols"), qsTr("Flags"), qsTr("Custom")]
            onActivated: if (picker.active) debounce.restart()
        }
        BackComboBox {
            id: gender
            visible: category.currentIndex === 1 || search.text.length > 0
            Layout.preferredWidth: 76
            model: [qsTr("All"), "♂", "♀"]
            Accessible.name: qsTr("Gender preference")
        }
        BackComboBox {
            id: skin
            visible: category.currentIndex === 1 || search.text.length > 0
            Layout.preferredWidth: 76
            model: ["✋", "✋🏻", "✋🏼", "✋🏽", "✋🏾", "✋🏿"]
            Accessible.name: qsTr("Skin tone")
        }
    }
    Timer {
        id: debounce
        interval: 250
        onTriggered: if (picker.active) picker.controller.requestEmojiCatalog(search.text, category.currentIndex)
    }
    GridView {
        maximumFlickVelocity: MobileTheme.maximumFlickVelocity
        flickDeceleration: MobileTheme.flickDeceleration
        id: grid
        objectName: "emojiPickerGrid"
        Layout.fillWidth: true
        Layout.preferredHeight: 240
        clip: true
        cellWidth: Math.max(42, width / Math.max(1, Math.floor(width / 42)))
        cellHeight: 46
        model: picker.active
            ? picker.controller.emojiChoices(search.text, category.currentIndex, skin.currentIndex, picker.controller.emojiRevision, gender.currentIndex) : []
        delegate: ToolButton {
            required property var modelData
            width: grid.cellWidth
            height: grid.cellHeight
            Accessible.name: String(modelData.name)
            contentItem: EmojiGlyph { presentation: modelData }
            onClicked: picker.picked(String(modelData.name))
        }
        ScrollBar.vertical: ScrollBar {}
    }
    Button {
        Layout.alignment: Qt.AlignRight
        text: qsTr("Back")
        onClicked: picker.cancelled()
    }
}
