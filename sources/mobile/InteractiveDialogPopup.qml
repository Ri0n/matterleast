// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "interactiveDialogPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (!popup.busy)
                popup.close()
        }
    }
    required property var dialogModel
    property string token: ""
    property var definition: ({})
    readonly property bool busy: dialogModel.busy
    property string error: ""
    readonly property bool allSupported: dialogModel.supported
    function showDialog(id, value) {
        token = id
        definition = value
        error = ""
        open()
    }
    function submit() {
        const values = []
        for (let i = 0; i < fields.count; ++i) {
            const field = fields.itemAt(i)
            if (!field || !field.editorItem)
                return
            values.push(field.editorItem.fieldValue)
        }
        error = ""
        dialogModel.submit(token, values)
    }
    onAboutToHide: {
        const id = token
        token = ""
        if (id.length)
            dialogModel.cancel(id)
    }
    onClosed: { definition = ({}); error = "" }
    Connections {
        target: popup.dialogModel
        function onClosed(token, accepted) {
            if (popup.token === token) {
                popup.token = ""
                popup.close()
            }
        }
        function onFailed(token, error) {
            if (popup.token !== token)
                return
            popup.error = error
        }
    }
    anchors.centerIn: parent
    width: Math.min(420, parent.width - 24)
    height: Math.min(parent.height - 24, content.implicitHeight + 24)
    padding: 12
    modal: true
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    focus: true
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ScrollView {
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            id: content
            width: popup.availableWidth
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: String(popup.definition.title || qsTr("Interactive dialog"))
                textFormat: Text.PlainText
                font.bold: true
                font.pixelSize: 20
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                visible: !!popup.definition.introduction
                text: String(popup.definition.introduction || "")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
            Repeater {
                id: fields
                model: popup.definition.elements || []
                ColumnLayout {
                    id: field
                    required property var modelData
                    readonly property var editorItem: editor.item
                    Layout.fillWidth: true
                    enabled: !popup.busy
                    Label {
                        Layout.fillWidth: true
                        text: String(field.modelData.display_name || field.modelData.name || "")
                        textFormat: Text.PlainText
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                    Loader {
                        id: editor
                        Layout.fillWidth: true
                        sourceComponent: !field.modelData.supported ? unsupportedField
                            : field.modelData.type === "textarea" ? textareaField
                            : field.modelData.type === "bool" ? boolField
                            : field.modelData.type === "select" && field.modelData.multiselect ? multiField
                            : field.modelData.type === "select" || field.modelData.type === "radio" ? selectField
                            : textField
                    }
                    Component {
                        id: textField
                        TextField {
                            readonly property var fieldValue: text
                            text: String(field.modelData.initialText || "")
                            placeholderText: field.modelData.type === "date" ? "YYYY-MM-DD"
                                : field.modelData.type === "datetime" ? "YYYY-MM-DD HH:mm[:ss]"
                                : String(field.modelData.placeholder || "")
                            maximumLength: Number(field.modelData.max_length || 32767)
                            echoMode: field.modelData.subtype === "password" ? TextInput.Password : TextInput.Normal
                            inputMethodHints: field.modelData.subtype === "number" ? Qt.ImhFormattedNumbersOnly : Qt.ImhNone
                        }
                    }
                    Component {
                        id: textareaField
                        TextArea {
                            id: multiline
                            objectName: "interactiveDialogTextArea"
                            readonly property var fieldValue: text
                            text: String(field.modelData.initialText || "")
                            placeholderText: String(field.modelData.placeholder || "")
                            wrapMode: TextEdit.Wrap
                            padding: 10
                            color: MobileTheme.primaryText
                            placeholderTextColor: MobileTheme.placeholderText
                            implicitHeight: Math.max(80, contentHeight + topPadding + bottomPadding)
                            background: Rectangle {
                                radius: 8
                                color: MobileTheme.windowBackground
                                border.width: multiline.activeFocus ? 2 : 1
                                border.color: multiline.activeFocus ? MobileTheme.accent : MobileTheme.divider
                            }
                        }
                    }
                    Component {
                        id: boolField
                        CheckBox {
                            readonly property var fieldValue: checked
                            checked: !!field.modelData.initialBool
                            text: String(field.modelData.placeholder || "")
                        }
                    }
                    Component {
                        id: selectField
                        BackComboBox {
                            readonly property bool radio: field.modelData.type === "radio"
                            readonly property var choices: (radio || field.modelData.optional
                                ? [{text: String(field.modelData.placeholder || qsTr("Choose an option")), value: ""}] : [])
                                .concat(field.modelData.options || [])
                            readonly property var fieldValue: currentIndex < 0 ? "" : String(choices[currentIndex].value)
                            model: choices
                            textRole: "text"
                            Component.onCompleted: {
                                const index = Number(field.modelData.initialChoice)
                                const hasPlaceholder = radio || field.modelData.optional
                                currentIndex = index < 0 ? (hasPlaceholder ? 0 : -1) : index + (hasPlaceholder ? 1 : 0)
                            }
                        }
                    }
                    Component {
                        id: multiField
                        Column {
                            id: multi
                            property var selected: (field.modelData.initialMultiple || []).slice()
                            readonly property var fieldValue: selected
                            Repeater {
                                model: field.modelData.options || []
                                CheckBox {
                                    required property var modelData
                                    width: multi.width
                                    checked: multi.selected.includes(String(modelData.value))
                                    text: String(modelData.text || "")
                                    onToggled: {
                                        const value = String(modelData.value)
                                        multi.selected = checked ? (multi.selected.includes(value) ? multi.selected : multi.selected.concat([value]))
                                            : multi.selected.filter(item => item !== value)
                                    }
                                }
                            }
                        }
                    }
                    Component {
                        id: unsupportedField
                        Label {
                            readonly property var fieldValue: ""
                            text: qsTr("Unsupported interactive dialog field type: %1").arg(String(field.modelData.type || ""))
                            wrapMode: Text.Wrap
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !!field.modelData.help_text
                        text: String(field.modelData.help_text || "")
                        textFormat: Text.PlainText
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                }
            }
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: popup.busy; visible: running }
            Label {
                Layout.fillWidth: true
                visible: popup.error.length > 0
                text: popup.error
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Button { text: qsTr("Cancel"); enabled: !popup.busy; onClicked: popup.close() }
                Item { Layout.fillWidth: true }
                Button {
                    text: String(popup.definition.submit || qsTr("Submit"))
                    enabled: !popup.busy && popup.allSupported
                    onClicked: popup.submit()
                }
            }
        }
    }
}
