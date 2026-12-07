// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    objectName: "messagePriorityPopup"
    popupType: Popup.Item
    property BackLayer backLayer: BackLayer { surface: popup }
    required property var controller
    property string context: ""
    property string priority: ""
    property bool requestedAck: false
    property bool persistentNotifications: false
    property string error: ""
    function showEditor() {
        if (!controller.canSend || controller.rootId.length || controller.voiceBusy || controller.importingFiles)
            return
        context = String(controller.composerDraft.context)
        const state = controller.composerPriority
        priority = String(state.value || "")
        requestedAck = !!state.requestedAck
        persistentNotifications = !!state.persistentNotifications
        error = ""
        open()
    }
    function choose(value) {
        if (value === "urgent" && priority !== "urgent")
            requestedAck = true
        priority = value
        if (!priority.length)
            requestedAck = false
        if (priority !== "urgent")
            persistentNotifications = false
    }
    Connections {
        target: popup.controller
        function onDraftChanged() {
            if (popup.visible && popup.context !== String(popup.controller.composerDraft.context))
                popup.close()
        }
        function onAccountChanged() {
            if (popup.visible && !popup.controller.canSend)
                popup.close()
        }
    }
    anchors.centerIn: parent
    width: Math.min(360, parent.width - 24)
    padding: 16
    modal: true
    focus: true
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ColumnLayout {
        spacing: 8
        Label {
            Layout.fillWidth: true
            text: qsTr("Message priority")
            font.bold: true
            font.pixelSize: 20
        }
        ButtonGroup { id: choices }
        Repeater {
            model: [{value: "", label: qsTr("Standard")},
                    {value: "important", label: qsTr("Important")},
                    {value: "urgent", label: qsTr("Urgent")}]
            RadioButton {
                required property var modelData
                Layout.fillWidth: true
                ButtonGroup.group: choices
                text: modelData.label
                checked: popup.priority === modelData.value
                onClicked: popup.choose(modelData.value)
            }
        }
        CheckBox {
            Layout.fillWidth: true
            text: qsTr("Request acknowledgement")
            enabled: popup.priority.length > 0
            checked: popup.requestedAck
            onClicked: popup.requestedAck = checked
        }
        CheckBox {
            Layout.fillWidth: true
            text: qsTr("Persistent notifications")
            enabled: popup.priority === "urgent"
            checked: popup.persistentNotifications
            onClicked: popup.persistentNotifications = checked
        }
        Label {
            Layout.fillWidth: true
            visible: popup.error.length > 0
            text: popup.error
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: qsTr("Cancel"); onClicked: popup.close() }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Apply")
                onClicked: {
                    if (popup.controller.setComposerPriority(popup.context, popup.priority,
                            popup.requestedAck, popup.persistentNotifications))
                        popup.close()
                    else
                        popup.error = qsTr("Message priority is no longer available.")
                }
            }
        }
    }
}
