// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "channelDetailsPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.operation.length)
                return
            if (popup.confirmingLeave) {
                popup.confirmingLeave = false
            } else if (popup.converting) {
                popup.converting = false
                popup.feedback = ""
            } else if (popup.editing) {
                popup.editing = false
            } else {
                popup.close()
            }
        }
    }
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
    property bool converting: false
    property var conversionTeams: []
    property bool sidebarSnapshot: false
    function showDetails(action) {
        const next = controller.channelDetails()
        if (!next.context) return
        sidebarSnapshot = false
        openDetails(action, next)
    }
    function showSidebarDetails(snapshot) {
        if (!snapshot.teamChannel) return
        sidebarSnapshot = true
        // The sidebar owns mutations; this uses the same read-only details UI
        // without selecting another channel or borrowing the chat context.
        openDetails("", {title: snapshot.title, topic: snapshot.topic, purpose: snapshot.purpose})
    }
    function openDetails(action, next) {
        details = next
        operation = ""
        request = ""
        feedback = ""
        editing = false
        confirmingLeave = false
        converting = false
        conversionTeams = []
        topic.text = details.topic || ""
        open()
        if (action === "topic" && details.canEdit)
            editing = true
        else if (action === "leave" && details.canLeave)
            confirmingLeave = true
        else if (action === "convert" && details.canConvert)
            beginConversion()
    }
    function beginConversion() {
        converting = true
        conversionTeams = []
        conversionDisplay.text = ""
        conversionName.text = ""
        conversionName.edited = false
        controller.requestConversionTeams(details.context, beginOperation("conversionTeams"))
    }
    onAboutToHide: {
        request = ""
        operation = ""
    }
    Connections {
        target: popup.controller
        function onChannelChanged() {
            if (!popup.opened || popup.sidebarSnapshot) return
            const next = popup.controller.channelDetails()
            if (next.context !== popup.details.context) popup.close()
            else if (!popup.editing && !popup.operation.length) popup.details = next
        }
        function onAccountChanged() {
            if (popup.visible && popup.sidebarSnapshot) {
                popup.close()
                return
            }
            if (popup.opened && popup.operation.length && !popup.controller.canSend) {
                popup.operation = ""
                popup.feedback = qsTr("Connection lost.")
            }
        }
        function onConversionTeamsReceived(context, request, rows, error) {
            if (!popup.visible || context !== popup.details.context || request !== popup.request
                || popup.operation !== "conversionTeams")
                return
            popup.operation = ""
            popup.conversionTeams = rows
            conversionTeam.currentIndex = rows.length ? 0 : -1
            popup.feedback = error || (rows.length ? "" : qsTr("No common teams are available."))
        }
        function onChannelActionFinished(context, request, success, error) {
            if (!popup.visible || context !== popup.details.context || request !== popup.request || !popup.operation.length) return
            const action = popup.operation
            popup.operation = ""
            if (!success) {
                popup.feedback = error || qsTr("Operation failed.")
                return
            }
            popup.feedback = ""
            if (action === "leave") { popup.close(); return }
            if (action === "convert") {
                popup.converting = false
                popup.conversionTeams = []
            }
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
                visible: !!popup.details.canConvert && !popup.converting
                enabled: popup.controller.canSend && !popup.operation.length
                text: qsTr("Convert to private channel")
                onClicked: popup.beginConversion()
            }
            ColumnLayout {
                Layout.fillWidth: true
                visible: popup.converting
                enabled: !popup.operation.length && popup.controller.canSend
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Convert this group message into a private channel. The existing conversation and history are retained.")
                    wrapMode: Text.Wrap
                }
                BackComboBox {
                    id: conversionTeam
                    Layout.fillWidth: true
                    model: popup.conversionTeams
                    textRole: "label"
                }
                TextField {
                    id: conversionDisplay
                    Layout.fillWidth: true
                    placeholderText: qsTr("Display name")
                    onTextEdited: if (!conversionName.edited)
                        conversionName.text = popup.controller.directory.generateName(text)
                }
                TextField {
                    id: conversionName
                    property bool edited: false
                    Layout.fillWidth: true
                    placeholderText: qsTr("URL name")
                    onTextEdited: edited = true
                }
                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        text: qsTr("Cancel")
                        onClicked: { popup.converting = false; popup.feedback = "" }
                    }
                    Item { Layout.fillWidth: true }
                    Button {
                        text: qsTr("Convert")
                        enabled: conversionTeam.currentIndex >= 0 && conversionDisplay.text.trim().length
                            && popup.controller.directory.validName(conversionName.text)
                        onClicked: popup.controller.convertCurrentGroup(popup.details.context,
                            popup.beginOperation("convert"), String(popup.conversionTeams[conversionTeam.currentIndex].id),
                            conversionName.text, conversionDisplay.text.trim())
                    }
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
