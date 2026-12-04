// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    required property var controller
    property string token: ""
    property var definition: ({})
    property bool busy: false
    property string error: ""
    function defaultText(field) {
        const value = field.default
        return value === undefined || value === null ? "" : String(value)
    }
    function supported(field) {
        return ["text", "textarea", "bool", "radio", "date", "datetime"].includes(field.type)
            || (field.type === "select" && !field.data_source)
    }
    readonly property bool allSupported: (definition.elements || []).every(field => supported(field))
    function showDialog(id, value) {
        token = id
        definition = value
        busy = false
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
        busy = true
        error = ""
        controller.submitServerDialog(token, values)
    }
    onAboutToHide: {
        const id = token
        token = ""
        if (id.length)
            controller.cancelServerDialog(id)
    }
    onClosed: { definition = ({}); busy = false; error = "" }
    Connections {
        target: popup.controller
        function onServerDialogInvalidated(token) {
            if (popup.token === token) {
                popup.token = ""
                popup.close()
            }
        }
        function onServerDialogFinished(token, success, error) {
            if (popup.token !== token)
                return
            popup.busy = false
            popup.error = error
        }
    }
    anchors.centerIn: parent
    width: Math.min(420, parent.width - 24)
    height: Math.min(parent.height - 24, content.implicitHeight + 24)
    padding: 12
    modal: true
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
                        sourceComponent: !popup.supported(field.modelData) ? unsupportedField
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
                            text: {
                                const value = popup.defaultText(field.modelData)
                                if (field.modelData.type === "datetime" && value.length) {
                                    const date = new Date(value)
                                    return isNaN(date.getTime()) ? "" : Qt.formatDateTime(date, "yyyy-MM-dd HH:mm")
                                }
                                return value
                            }
                            placeholderText: field.modelData.type === "date" ? "YYYY-MM-DD"
                                : field.modelData.type === "datetime" ? "YYYY-MM-DD HH:mm"
                                : String(field.modelData.placeholder || "")
                            maximumLength: Number(field.modelData.max_length || 32767)
                            echoMode: field.modelData.subtype === "password" ? TextInput.Password : TextInput.Normal
                            inputMethodHints: field.modelData.subtype === "number" ? Qt.ImhFormattedNumbersOnly : Qt.ImhNone
                        }
                    }
                    Component {
                        id: textareaField
                        TextArea {
                            readonly property var fieldValue: text
                            text: popup.defaultText(field.modelData)
                            placeholderText: String(field.modelData.placeholder || "")
                            wrapMode: TextEdit.Wrap
                            implicitHeight: Math.max(80, contentHeight + 12)
                        }
                    }
                    Component {
                        id: boolField
                        CheckBox {
                            readonly property var fieldValue: checked
                            checked: field.modelData.default === true
                                || ["true", "1", "yes"].includes(popup.defaultText(field.modelData).toLowerCase())
                            text: String(field.modelData.placeholder || "")
                        }
                    }
                    Component {
                        id: selectField
                        ComboBox {
                            readonly property bool radio: field.modelData.type === "radio"
                            readonly property var choices: (radio || field.modelData.optional
                                ? [{text: String(field.modelData.placeholder || qsTr("Choose an option")), value: ""}] : [])
                                .concat(field.modelData.options || [])
                            readonly property var fieldValue: currentIndex < 0 ? "" : String(choices[currentIndex].value)
                            model: choices
                            textRole: "text"
                            Component.onCompleted: {
                                const index = choices.findIndex(item => String(item.value) === popup.defaultText(field.modelData))
                                currentIndex = index >= 0 ? index : choices.length ? 0 : -1
                            }
                        }
                    }
                    Component {
                        id: multiField
                        Column {
                            id: multi
                            property var selected: popup.defaultText(field.modelData).split(",").filter(v =>
                                v.length && (field.modelData.options || []).some(option => String(option.value) === v))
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
                Button { text: qsTr("Cancel"); onClicked: popup.close() }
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
