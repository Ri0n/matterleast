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
            popup.close()
        }
    }
    required property var controller
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 480)
    height: Math.min(parent.height - 24, heading.implicitHeight + body.implicitHeight
        + footer.implicitHeight + 2 * frame.spacing + topPadding + bottomPadding)
    modal: true
    focus: true
    padding: 16
    closePolicy: operation.length ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
    }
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
    property string permissionRequest: ""
    readonly property bool propertiesMode: !confirmingLeave && !converting
    property var originalProperties: ({})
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
    function showSidebarDetails(snapshot, action) {
        if (!snapshot.teamChannel) return
        sidebarSnapshot = true
        openDetails(action || "", snapshot)
    }
    function beginProperties() {
        originalProperties = {displayName: String(details.displayName || ""),
                              topic: String(details.topic || ""),
                              purpose: String(details.purpose || "")}
        displayName.text = originalProperties.displayName
        topic.text = originalProperties.topic
        purposeField.text = originalProperties.purpose
        feedback = ""
        editing = true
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
        permissionRequest = ""
        if (action === "leave") {
            if (!details.canLeave) return
            confirmingLeave = true
        } else if (action === "convert") {
            if (!details.canConvert) return
            converting = true
        }
        open()
        if (converting) {
            beginConversion()
        } else if (propertiesMode && details.canEdit) {
            permissionRequest = String(++requestSerial)
            controller.requestChannelPropertiesPermission(String(details.account), String(details.team),
                String(details.channel), permissionRequest)
        }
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
        permissionRequest = ""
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
                const next = popup.controller.sidebarConversationState(String(popup.details.account),
                    String(popup.details.team), String(popup.details.channel))
                if (!next.teamChannel) popup.close()
                else if (!next.connected) {
                    popup.operation = ""
                    popup.permissionRequest = ""
                    popup.editing = false
                    popup.feedback = qsTr("Connection lost.")
                } else if (!popup.editing && !popup.operation.length) popup.details = next
                return
            }
            if (popup.visible && !popup.controller.canSend) {
                popup.operation = ""
                popup.permissionRequest = ""
                popup.editing = false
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
        function onChannelPropertiesPermissionReceived(account, channel, request, allowed) {
            if (!popup.visible || !popup.propertiesMode || popup.permissionRequest !== request
                || account !== popup.details.account || channel !== popup.details.channel)
                return
            popup.permissionRequest = ""
            if (allowed) popup.beginProperties()
        }
        function onChannelPropertiesFinished(account, channel, request, success, error) {
            if (!popup.visible || popup.operation !== "properties" || popup.request !== request
                || account !== popup.details.account || channel !== popup.details.channel)
                return
            popup.operation = ""
            if (success) popup.close()
            else popup.feedback = error || qsTr("Could not update the channel.")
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
            if (action === "leave" || action === "convert") popup.close()
        }
    }
    contentItem: ColumnLayout {
        id: frame
        spacing: 12
        Label {
            id: heading
            Layout.fillWidth: true
            text: popup.confirmingLeave ? qsTr("Leave channel")
                : popup.converting ? qsTr("Convert to private channel")
                : qsTr("Channel properties")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font.bold: true
            font.pixelSize: 20
            color: MobileTheme.primaryText
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: body.implicitHeight
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: body
                width: scroll.availableWidth
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    visible: popup.propertiesMode
                    text: qsTr("Display name")
                    color: MobileTheme.secondaryText
                }
                TextField {
                    id: displayName
                    objectName: "channelDisplayNameField"
                    visible: popup.editing
                    Layout.fillWidth: true
                    enabled: !popup.operation.length
                    selectByMouse: true
                }
                Label {
                    Layout.fillWidth: true
                    visible: popup.propertiesMode && !popup.editing
                    text: String(popup.details.displayName || popup.details.title || "")
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: MobileTheme.primaryText
                }
                Label {
                    Layout.fillWidth: true
                    visible: popup.propertiesMode
                    text: qsTr("Topic")
                    color: MobileTheme.secondaryText
                }
                Text {
                    Layout.fillWidth: true
                    visible: popup.propertiesMode && !popup.editing
                    wrapMode: Text.Wrap
                    textFormat: Text.RichText
                    color: MobileTheme.primaryText
                    text: popup.details.topic ? MobileMarkdown.render(String(popup.details.topic), font,
                        MobileTheme.primaryText, MobileTheme.senderText) : qsTr("No topic")
                    onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
                }
                TextArea {
                    id: topic
                    objectName: "channelTopicField"
                    visible: popup.editing
                    Layout.fillWidth: true
                    Layout.minimumHeight: 72
                    wrapMode: TextEdit.Wrap
                    enabled: !popup.operation.length
                    selectByMouse: true
                }
                Label {
                    Layout.fillWidth: true
                    visible: popup.propertiesMode
                    text: qsTr("Purpose")
                    color: MobileTheme.secondaryText
                }
                TextArea {
                    id: purposeField
                    objectName: "channelPurposeField"
                    visible: popup.editing
                    Layout.fillWidth: true
                    Layout.minimumHeight: 56
                    enabled: !popup.operation.length
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                }
                Label {
                    Layout.fillWidth: true
                    visible: popup.propertiesMode && !popup.editing
                    text: String(popup.details.purpose || qsTr("No purpose"))
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: MobileTheme.primaryText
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
                            onClicked: popup.close()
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
                        onClicked: popup.close()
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
                    text: popup.feedback || (popup.operation.length ? qsTr("Working…")
                        : popup.permissionRequest.length ? qsTr("Checking editing permissions…") : "")
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: MobileTheme.secondaryText
                }
            }
        }
        RowLayout {
            id: footer
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            Button {
                visible: popup.editing
                enabled: !popup.operation.length
                text: qsTr("Cancel")
                onClicked: popup.close()
            }
            Button {
                objectName: "saveChannelPropertiesButton"
                visible: popup.editing
                enabled: !popup.operation.length && topic.text.length <= 1024
                    && displayName.text.trim().length > 0
                    && (displayName.text !== popup.originalProperties.displayName
                        || topic.text !== popup.originalProperties.topic
                        || purposeField.text !== popup.originalProperties.purpose)
                text: qsTr("Save")
                highlighted: true
                onClicked: popup.controller.saveChannelProperties(String(popup.details.account),
                    String(popup.details.team), String(popup.details.channel), popup.beginOperation("properties"),
                    popup.originalProperties, {displayName: displayName.text, topic: topic.text, purpose: purposeField.text})
            }
            Button {
                visible: popup.propertiesMode && !popup.editing
                enabled: !popup.operation.length
                text: qsTr("Close")
                onClicked: popup.close()
            }
        }
    }
}
