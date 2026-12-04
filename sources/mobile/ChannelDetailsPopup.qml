// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    required property var controller
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 480)
    height: Math.min(parent.height - 32, content.implicitHeight + 24)
    modal: true
    focus: true
    padding: 12
    property var details: ({})
    property string operation: ""
    property int requestSerial: 0
    property string request: ""
    function beginOperation(action) {
        operation = action
        request = String(++requestSerial)
        return request
    }
    property string feedback: ""
    property bool editing: false
    property bool confirmingLeave: false
    function showDetails() {
        details = controller.channelDetails()
        if (!details.context) return
        operation = ""
        request = ""
        feedback = ""
        editing = false
        confirmingLeave = false
        topic.text = details.topic || ""
        open()
    }
    Connections {
        target: popup.controller
        function onChannelChanged() {
            if (!popup.opened) return
            const next = popup.controller.channelDetails()
            if (next.context !== popup.details.context) popup.close()
            else if (!popup.editing && !popup.operation.length) popup.details = next
        }
        function onAccountChanged() {
            if (popup.opened && popup.operation.length && !popup.controller.canSend) {
                popup.operation = ""
                popup.feedback = qsTr("Connection lost.")
            }
        }
        function onChannelActionFinished(context, request, success, error) {
            if (!popup.opened || context !== popup.details.context || request !== popup.request || !popup.operation.length) return
            const action = popup.operation
            popup.operation = ""
            if (!success) {
                popup.feedback = error || qsTr("Operation failed.")
                return
            }
            popup.feedback = ""
            if (action === "leave") { popup.close(); return }
            popup.details = popup.controller.channelDetails()
            popup.editing = false
        }
    }
    contentItem: ScrollView {
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            id: content
            width: parent ? parent.width : popup.availableWidth
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: String(popup.details.title || "")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.bold: true
                font.pixelSize: 20
            }
            Label {
                Layout.fillWidth: true
                visible: !!popup.details.purpose
                text: String(popup.details.purpose || "")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: MobileTheme.secondaryText
            }
            Label { text: qsTr("Topic"); font.bold: true }
            Text {
                Layout.fillWidth: true
                visible: !popup.editing
                wrapMode: Text.Wrap
                textFormat: Text.RichText
                color: MobileTheme.primaryText
                text: popup.details.topic ? MobileMarkdown.render(String(popup.details.topic), font,
                    MobileTheme.primaryText, MobileTheme.senderText) : qsTr("No topic")
                onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
            }
            TextArea {
                id: topic
                visible: popup.editing
                Layout.fillWidth: true
                wrapMode: TextEdit.Wrap
                enabled: !popup.operation.length
                placeholderText: qsTr("Markdown topic")
            }
            RowLayout {
                Layout.fillWidth: true
                Button {
                    visible: !popup.editing && !!popup.details.canEdit
                    enabled: popup.controller.canSend && !popup.operation.length
                    text: qsTr("Edit topic")
                    onClicked: {
                        topic.text = String(popup.details.topic || "")
                        popup.editing = true
                    }
                }
                Button {
                    visible: popup.editing
                    enabled: !popup.operation.length
                    text: qsTr("Cancel")
                    onClicked: popup.editing = false
                }
                Button {
                    visible: popup.editing
                    enabled: popup.controller.canSend && !popup.operation.length
                    text: qsTr("Save")
                    onClicked: {
                        popup.controller.saveChannelTopic(popup.details.context, popup.beginOperation("topic"), topic.text)
                    }
                }
                Item { Layout.fillWidth: true }
            }
            Button {
                Layout.fillWidth: true
                visible: !!popup.details.canFavorite
                enabled: popup.controller.canSend && !popup.operation.length
                text: popup.details.favorite ? qsTr("Remove from Favorites") : qsTr("Add to Favorites")
                onClicked: {
                    popup.controller.setChannelFavorite(popup.details.context, popup.beginOperation("favorite"), !popup.details.favorite)
                }
            }
            Button {
                Layout.fillWidth: true
                visible: !!popup.details.canLeave && !popup.confirmingLeave
                enabled: popup.controller.canSend && !popup.operation.length
                text: qsTr("Leave channel…")
                onClicked: popup.confirmingLeave = true
            }
            Label {
                Layout.fillWidth: true
                visible: popup.confirmingLeave
                text: qsTr("Leave this channel? You will no longer receive its messages.")
                wrapMode: Text.Wrap
            }
            RowLayout {
                visible: popup.confirmingLeave
                Button {
                    text: qsTr("Cancel")
                    enabled: !popup.operation.length
                    onClicked: popup.confirmingLeave = false
                }
                Button {
                    text: qsTr("Leave")
                    enabled: popup.controller.canSend && !popup.operation.length
                    onClicked: {
                        popup.controller.leaveCurrentChannel(popup.details.context, popup.beginOperation("leave"))
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: popup.feedback || (popup.operation.length ? qsTr("Working…") : "")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: MobileTheme.secondaryText
            }
            Button {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Close")
                onClicked: popup.close()
            }
        }
    }
}
