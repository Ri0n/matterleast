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
        Layout.preferredHeight: 7 * cellHeight
        clip: true
        cellWidth: Math.max(1, width) / Math.max(1, Math.floor(width / cellHeight))
        cellHeight: 38
        model: picker.active
            ? picker.controller.emojiChoices(search.text, category.currentIndex, skin.currentIndex, picker.controller.emojiRevision, gender.currentIndex) : []
        delegate: ToolButton {
            required property var modelData
            width: grid.cellWidth
            height: grid.cellHeight
            padding: 0
            Accessible.name: String(modelData.name)
            contentItem: EmojiGlyph {
                presentation: modelData
                // Unicode rasters include transparent margins. Custom images can be full bleed.
                glyphExtent: String(modelData.image || "") ? 30 : 36
            }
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
