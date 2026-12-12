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
                popup.feedback = ""
            } else {
                popup.close()
            }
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
    property var originalProperties: ({})
    property bool confirmingLeave: false
    property bool converting: false
    property var conversionTeams: []
    property bool sidebarSnapshot: false
    readonly property bool showingActions: !editing && !converting && !confirmingLeave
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
        implicitHeight: Math.max(44, implicitContentHeight + 20)
        padding: 10
        font.pixelSize: 16
        color: MobileTheme.primaryText
        placeholderTextColor: MobileTheme.placeholderText
        selectByMouse: true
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
        selectByMouse: true
        background: Rectangle {
            radius: 8
            color: popup.fieldBackground
            border.width: input.activeFocus ? 2 : 1
            border.color: input.activeFocus ? MobileTheme.accent : MobileTheme.secondaryText
        }
    }
    component ActionRow: ItemDelegate {
        id: action
        Layout.fillWidth: true
        Layout.minimumHeight: 44
        Layout.preferredHeight: Math.max(48, implicitHeight)
        leftPadding: 10
        rightPadding: 10
        topPadding: 10
        bottomPadding: 10
        font.pixelSize: 16
        icon.width: 22
        icon.height: 22
        icon.color: enabled ? MobileTheme.secondaryText : MobileTheme.placeholderText
        spacing: 12
        palette.text: MobileTheme.primaryText
        palette.buttonText: MobileTheme.primaryText
        background: Rectangle {
            radius: 8
            color: action.down || action.highlighted ? MobileTheme.headerBackground : "transparent"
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
    function beginProperties() {
        if (operation.length || !details.canEdit)
            return
        originalProperties = {displayName: String(details.displayName || ""),
                              topic: String(details.topic || ""),
                              purpose: String(details.purpose || "")}
        displayName.text = originalProperties.displayName
        topic.text = originalProperties.topic
        purposeField.text = originalProperties.purpose
        feedback = ""
        editing = true
        scroll.contentY = 0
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
        // Set the requested page before opening: otherwise the popup changes
        // size and hit geometry while the launching menu is being dismissed.
        if (action === "properties" && details.canEdit)
            beginProperties()
        else if (action === "leave" && details.canLeave)
            confirmingLeave = true
        open()
        if (action === "convert" && details.canConvert)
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
                const next = popup.controller.sidebarConversationState(String(popup.details.account),
                    String(popup.details.team), String(popup.details.channel))
                if (!next.teamChannel) popup.close()
                else if (!next.connected) {
                    popup.operation = ""
                    popup.feedback = qsTr("Connection lost.")
                } else if (!popup.editing && !popup.operation.length) popup.details = next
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
            if (action === "leave") { popup.close(); return }
            if (action === "convert") {
                popup.converting = false
                popup.conversionTeams = []
            }
            popup.details = popup.controller.channelDetails()
            popup.editing = false
        }
    }
    contentItem: ColumnLayout {
        id: frame
        spacing: 12
        Label {
            id: heading
            Layout.fillWidth: true
            text: popup.editing ? qsTr("Edit channel properties")
                : popup.confirmingLeave ? qsTr("Leave channel")
                : popup.converting ? qsTr("Convert to private channel") : String(popup.details.title || "")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font.bold: true
            font.pixelSize: 20
            color: MobileTheme.primaryText
        }
        Flickable {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: body.implicitHeight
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
                    visible: popup.editing
                    Layout.fillWidth: true
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        FieldLabel { text: qsTr("Display name") }
                        FieldInput {
                            id: displayName
                            objectName: "channelDisplayNameField"
                            enabled: !popup.operation.length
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
                            Layout.preferredHeight: Math.max(80, implicitHeight)
                            enabled: !popup.operation.length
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
                            Layout.preferredHeight: Math.max(72, implicitHeight)
                            enabled: !popup.operation.length
                            Accessible.name: qsTr("Purpose")
                            placeholderText: qsTr("Describe what this channel is for")
                        }
                    }
                }
                ColumnLayout {
                    visible: popup.showingActions
                    Layout.fillWidth: true
                    spacing: 5
                    FieldLabel { text: qsTr("Topic") }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        textFormat: Text.RichText
                        color: popup.details.topic ? MobileTheme.primaryText : MobileTheme.placeholderText
                        text: popup.details.topic ? MobileMarkdown.render(String(popup.details.topic), font,
                            MobileTheme.primaryText, MobileTheme.senderText) : qsTr("No topic")
                        onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
                    }
                    FieldLabel { text: qsTr("Purpose"); Layout.topMargin: 6 }
                    Label {
                        Layout.fillWidth: true
                        text: popup.details.purpose || qsTr("No purpose")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: popup.details.purpose ? MobileTheme.primaryText : MobileTheme.placeholderText
                    }
                }
                Rectangle {
                    visible: popup.showingActions && (!!popup.details.canEdit || !!popup.details.canFavorite
                        || !!popup.details.canConvert || !!popup.details.canLeave)
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    Layout.bottomMargin: 2
                    implicitHeight: 1
                    color: MobileTheme.divider
                }
                ActionRow {
                    objectName: "editChannelPropertiesAction"
                    visible: popup.showingActions && !!popup.details.canEdit
                    enabled: !popup.operation.length
                    text: qsTr("Edit properties")
                    icon.source: "qrc:/sidebar-icons/edit.svg"
                    onClicked: {
                        const account = String(popup.details.account)
                        const channel = String(popup.details.channel)
                        Qt.callLater(function() {
                            if (popup.opened && popup.showingActions
                                && String(popup.details.account) === account
                                && String(popup.details.channel) === channel)
                                popup.beginProperties()
                        })
                    }
                }
                ActionRow {
                    visible: popup.showingActions && !popup.sidebarSnapshot && !!popup.details.canFavorite
                    enabled: popup.controller.canSend && !popup.operation.length
                    text: popup.details.favorite ? qsTr("Remove from Favorites") : qsTr("Add to Favorites")
                    icon.source: "qrc:/sidebar-icons/heart-filled.svg"
                    onClicked: {
                        popup.controller.setChannelFavorite(popup.details.context, popup.beginOperation("favorite"), !popup.details.favorite)
                    }
                }
                ActionRow {
                    visible: popup.showingActions && !!popup.details.canConvert
                    enabled: popup.controller.canSend && !popup.operation.length
                    text: qsTr("Convert to private channel")
                    icon.source: "qrc:/sidebar-icons/menu-folder.svg"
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
                ActionRow {
                    visible: popup.showingActions && !popup.sidebarSnapshot && !!popup.details.canLeave
                    enabled: popup.controller.canSend && !popup.operation.length
                    text: qsTr("Leave channel…")
                    icon.source: "qrc:/sidebar-icons/menu-logout.svg"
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
            }
        }
        RowLayout {
            id: footer
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            FooterButton {
                visible: popup.editing
                enabled: !popup.operation.length
                text: qsTr("Cancel")
                onClicked: { popup.editing = false; popup.feedback = "" }
            }
            FooterButton {
                objectName: "saveChannelPropertiesButton"
                visible: popup.editing
                enabled: !popup.operation.length && topic.text.length <= 1024
                    && displayName.text.trim().length > 0
                text: qsTr("Save")
                primary: true
                onClicked: popup.controller.saveChannelProperties(String(popup.details.account),
                    String(popup.details.team), String(popup.details.channel), popup.beginOperation("properties"),
                    popup.originalProperties, {displayName: displayName.text, topic: topic.text, purpose: purposeField.text})
            }
            FooterButton {
                visible: !popup.editing
                enabled: !popup.operation.length
                text: qsTr("Close")
                onClicked: popup.close()
            }
        }
    }
}
