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
    // The popup geometry must not feed back from a wrapping editor's
    // implicit height (or change when permissions arrive).
    width: Math.max(0, Math.min(parent.width - 24, 480))
    height: Math.max(0, Math.min(parent.height - 24, confirmingLeave ? 210 : converting ? 380 : 440))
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
    readonly property bool editing: propertiesMode && permissionGranted
    readonly property bool dirty: propertiesMode && (displayName.text !== originalProperties.displayName
        || topic.text !== originalProperties.topic || purposeField.text !== originalProperties.purpose)
    property var originalProperties: ({})
    property bool confirmingLeave: false
    property bool converting: false
    property var conversionTeams: []
    property bool sidebarSnapshot: false
    readonly property bool propertiesMode: !converting && !confirmingLeave
    property string permissionRequest: ""
    property bool permissionGranted: false
    readonly property color fieldBackground: MobileTheme.windowBackground

    component FieldLabel: Label {
        Layout.fillWidth: true
        font.pixelSize: 14
        font.weight: Font.Medium
        color: MobileTheme.secondaryText
    }
    component FieldInput: TextField {
        id: input
        Layout.fillWidth: true
        Layout.preferredHeight: 44
        Layout.minimumHeight: 44
        padding: 10
        font.pixelSize: 16
        color: MobileTheme.primaryText
        placeholderTextColor: MobileTheme.placeholderText
        selectByMouse: true
        focus: false
        activeFocusOnPress: !readOnly
        activeFocusOnTab: !readOnly
        background: Rectangle {
            radius: 8
            color: popup.fieldBackground
            border.width: input.activeFocus ? 2 : 1
            border.color: input.activeFocus ? MobileTheme.accent : MobileTheme.secondaryText
        }
    }
    component FieldArea: TextArea {
        id: input
        Layout.fillWidth: true
        padding: 10
        font.pixelSize: 16
        color: MobileTheme.primaryText
        placeholderTextColor: MobileTheme.placeholderText
        wrapMode: TextEdit.Wrap
        textFormat: TextEdit.PlainText
        selectByMouse: true
        focus: false
        activeFocusOnPress: !readOnly
        activeFocusOnTab: !readOnly
        background: Rectangle {
            radius: 8
            color: popup.fieldBackground
            border.width: input.activeFocus ? 2 : 1
            border.color: input.activeFocus ? MobileTheme.accent : MobileTheme.secondaryText
        }
    }
    component FooterButton: Button {
        id: control
        property bool primary: false
        Layout.minimumHeight: 44
        Layout.minimumWidth: 88
        leftPadding: 16
        rightPadding: 16
        font.pixelSize: 15
        font.weight: primary ? Font.DemiBold : Font.Normal
        contentItem: Label {
            text: control.text
            font: control.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: !control.enabled ? MobileTheme.placeholderText
                : control.primary ? MobileTheme.accentText : MobileTheme.primaryText
        }
        background: Rectangle {
            radius: 8
            color: control.primary && control.enabled ? MobileTheme.accent
                : control.down ? MobileTheme.headerBackground : popup.fieldBackground
            border.width: control.primary && control.enabled ? 0 : 1
            border.color: MobileTheme.divider
        }
    }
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
    function loadProperties() {
        originalProperties = {displayName: String(details.displayName || ""),
                              topic: String(details.topic || ""),
                              purpose: String(details.purpose || "")}
        displayName.text = originalProperties.displayName
        topic.text = originalProperties.topic
        purposeField.text = originalProperties.purpose
    }
    function openDetails(action, next) {
        console.log("Channel details: preparing")
        details = next
        operation = ""
        request = ""
        feedback = ""
        confirmingLeave = false
        converting = false
        conversionTeams = []
        permissionRequest = ""
        permissionGranted = false
        displayName.focus = false
        topic.focus = false
        purposeField.focus = false
        scroll.contentY = 0
        if (action === "leave") {
            if (!details.canLeave) return
            confirmingLeave = true
        } else if (action === "convert") {
            if (!details.canConvert) return
            converting = true
        }
        if (propertiesMode) loadProperties()
        console.log("Channel details: open requested")
        open()
    }
    onOpened: {
        console.log("Channel details: opened")
        // Leave the popup/focus transition before entering C++ or changing
        // permission-dependent editor state.
        const serial = requestSerial
        Qt.callLater(function() {
            if (!popup.opened || popup.requestSerial !== serial) return
            if (popup.converting) popup.beginConversion()
            else if (popup.propertiesMode && popup.details.canEdit) popup.checkPermission()
        })
    }
    function checkPermission() {
        if (!opened || permissionRequest.length) return
        permissionRequest = String(++requestSerial)
        console.log("Channel details: checking permissions")
        controller.requestChannelPropertiesPermission(String(details.account), String(details.team),
            String(details.channel), permissionRequest)
        console.log("Channel details: permission request dispatched")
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
        console.log("Channel details: closing")
        ++requestSerial
        permissionRequest = ""
        request = ""
        operation = ""
    }
    Connections {
        target: popup.controller
        function onChannelChanged() {
            if (!popup.visible || popup.sidebarSnapshot) return
            const next = popup.controller.channelDetails()
            if (next.context !== popup.details.context) popup.close()
            else if (!popup.dirty && !popup.operation.length) {
                popup.details = next
                if (popup.propertiesMode) popup.loadProperties()
            }
        }
        function onAccountChanged() {
            if (!popup.visible) return
            const next = popup.sidebarSnapshot
                ? popup.controller.sidebarConversationState(String(popup.details.account),
                    String(popup.details.team), String(popup.details.channel))
                : popup.controller.channelDetails()
            if (popup.sidebarSnapshot ? !next.teamChannel : next.context !== popup.details.context) {
                popup.close()
                return
            }
            if (!next.canEdit && popup.propertiesMode) {
                if (popup.permissionGranted || popup.permissionRequest.length || popup.operation.length)
                    popup.feedback = qsTr("Connection lost.")
                popup.permissionRequest = ""
                popup.permissionGranted = false
                popup.operation = ""
            } else if (popup.propertiesMode && !popup.permissionGranted && !popup.permissionRequest.length
                       && !popup.details.canEdit) {
                popup.details = next
                popup.checkPermission()
            }
            if (!popup.operation.length) popup.details = next
            if (!popup.propertiesMode && !popup.controller.canSend && popup.operation.length) {
                popup.operation = ""
                popup.feedback = qsTr("Connection lost.")
            }
        }
        function onChannelPropertiesPermissionReceived(account, channel, request, allowed) {
            if (!popup.visible || !popup.propertiesMode || popup.permissionRequest !== request
                || account !== popup.details.account || channel !== popup.details.channel)
                return
            popup.permissionRequest = ""
            console.log("Channel details: permissions resolved", allowed)
            // Never replace the fields, resize the popup or move focus
            // during permission completion.
            popup.permissionGranted = allowed
            if (allowed) popup.feedback = ""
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
                : popup.converting ? qsTr("Convert to private channel") : qsTr("Channel properties")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font.bold: true
            font.pixelSize: 20
            color: MobileTheme.primaryText
        }
        Flickable {
            id: scroll
            objectName: "channelPropertiesScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: width
            contentHeight: body.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: body
                width: scroll.width
                spacing: 8
                ColumnLayout {
                    visible: popup.propertiesMode
                    Layout.fillWidth: true
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        FieldLabel { text: qsTr("Display name") }
                        FieldInput {
                            id: displayName
                            objectName: "channelDisplayNameField"
                            readOnly: !popup.permissionGranted || !!popup.operation.length
                            Accessible.name: qsTr("Display name")
                            placeholderText: qsTr("Channel name")
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        FieldLabel { text: qsTr("Topic") }
                        FieldArea {
                            id: topic
                            objectName: "channelTopicField"
                            Layout.minimumHeight: 80
                            Layout.preferredHeight: Math.max(80, contentHeight + topPadding + bottomPadding)
                            readOnly: !popup.permissionGranted || !!popup.operation.length
                            Accessible.name: qsTr("Topic")
                            placeholderText: qsTr("Add a topic")
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        FieldLabel { text: qsTr("Purpose") }
                        FieldArea {
                            id: purposeField
                            objectName: "channelPurposeField"
                            Layout.minimumHeight: 72
                            Layout.preferredHeight: Math.max(72, contentHeight + topPadding + bottomPadding)
                            readOnly: !popup.permissionGranted || !!popup.operation.length
                            Accessible.name: qsTr("Purpose")
                            placeholderText: qsTr("Describe what this channel is for")
                        }
                    }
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
            FooterButton {
                visible: popup.propertiesMode
                enabled: !popup.operation.length
                text: popup.dirty ? qsTr("Cancel") : qsTr("Close")
                onClicked: popup.close()
            }
            FooterButton {
                objectName: "saveChannelPropertiesButton"
                visible: popup.propertiesMode && (popup.permissionGranted || popup.dirty)
                enabled: popup.permissionGranted && !popup.operation.length && topic.text.length <= 1024
                    && displayName.text.trim().length > 0
                    && popup.dirty
                text: qsTr("Save")
                primary: true
                onClicked: popup.controller.saveChannelProperties(String(popup.details.account),
                    String(popup.details.team), String(popup.details.channel), popup.beginOperation("properties"),
                    popup.originalProperties, {displayName: displayName.text, topic: topic.text, purpose: purposeField.text})
            }
        }
    }
}
