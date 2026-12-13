// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Page {
    id: page
    objectName: "channelDetailsPage"
    required property var controller
    property real keyboardInset: 0
    onKeyboardInsetChanged: Qt.callLater(revealFocusedField)
    function revealFocusedField() {
        if (!pageActive || scroll.height <= 0) return
        const field = [displayName, topic, purposeField, conversionDisplay, conversionName].find(item => item.activeFocus)
        if (!field) return
        const cursor = field.cursorRectangle
        const y = field.mapToItem(scroll.contentItem, 0, cursor.y).y
        const bottom = y + cursor.height + 12
        const maxY = Math.max(0, scroll.contentHeight - scroll.height)
        if (bottom > scroll.contentY + scroll.height)
            scroll.contentY = Math.min(maxY, bottom - scroll.height)
        else if (y - 12 < scroll.contentY)
            scroll.contentY = Math.max(0, y - 12)
    }
    readonly property bool pageActive: StackView.status === StackView.Active
    signal closeRequested()
    function requestBack() {
        if (!operation.length) closeRequested()
        return true
    }
    focus: true
    padding: 0
    background: Rectangle { color: MobileTheme.windowBackground }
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
    property bool converting: false
    property var conversionTeams: []
    property bool sidebarSnapshot: false
    readonly property bool propertiesMode: !converting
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
        onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        onCursorRectangleChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        background: Rectangle {
            radius: 8
            color: page.fieldBackground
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
        onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        onCursorRectangleChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        background: Rectangle {
            radius: 8
            color: page.fieldBackground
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
                : control.down ? MobileTheme.headerBackground : page.fieldBackground
            border.width: control.primary && control.enabled ? 0 : 1
            border.color: MobileTheme.divider
        }
    }
    function loadProperties() {
        originalProperties = {displayName: String(details.displayName || ""),
                              topic: String(details.topic || ""),
                              purpose: String(details.purpose || "")}
        displayName.text = originalProperties.displayName
        topic.text = originalProperties.topic
        purposeField.text = originalProperties.purpose
    }
    function prepare(action, next, sidebar) {
        ++requestSerial
        sidebarSnapshot = sidebar
        details = next
        operation = ""
        request = ""
        feedback = ""
        converting = action === "convert"
        conversionTeams = []
        permissionRequest = ""
        permissionGranted = false
        displayName.focus = false
        topic.focus = false
        purposeField.focus = false
        conversionDisplay.focus = false
        conversionName.focus = false
        scroll.contentY = 0
        if (propertiesMode) loadProperties()
    }
    StackView.onActivated: {
        console.log("Channel details page: activated")
        const serial = requestSerial
        Qt.callLater(function() {
            if (!page.pageActive || page.requestSerial !== serial) return
            if (page.converting) page.beginConversion()
            else if (page.details.canEdit) page.checkPermission()
        })
    }
    StackView.onDeactivating: {
        console.log("Channel details page: deactivating")
        ++requestSerial
        permissionRequest = ""
        request = ""
        operation = ""
    }
    function checkPermission() {
        if (!pageActive || permissionRequest.length) return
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
    Connections {
        target: page.controller
        function onChannelChanged() {
            if (!page.pageActive || page.sidebarSnapshot) return
            const next = page.controller.channelDetails()
            if (next.context !== page.details.context) page.closeRequested()
            else if (!page.dirty && !page.operation.length) {
                page.details = next
                if (page.propertiesMode) page.loadProperties()
            }
        }
        function onAccountChanged() {
            if (!page.pageActive) return
            const next = page.sidebarSnapshot
                ? page.controller.sidebarConversationState(String(page.details.account),
                    String(page.details.team), String(page.details.channel))
                : page.controller.channelDetails()
            if (page.sidebarSnapshot ? !next.teamChannel : next.context !== page.details.context) {
                page.closeRequested()
                return
            }
            if (!next.canEdit && page.propertiesMode) {
                if (page.permissionGranted || page.permissionRequest.length || page.operation.length)
                    page.feedback = qsTr("Connection lost.")
                page.permissionRequest = ""
                page.permissionGranted = false
                page.operation = ""
            } else if (page.propertiesMode && !page.permissionGranted && !page.permissionRequest.length
                       && !page.details.canEdit) {
                page.details = next
                page.checkPermission()
            }
            if (!page.operation.length) page.details = next
            if (!page.propertiesMode && !page.controller.canSend && page.operation.length) {
                page.operation = ""
                page.feedback = qsTr("Connection lost.")
            }
        }
        function onChannelPropertiesPermissionReceived(account, channel, request, allowed) {
            if (!page.pageActive || !page.propertiesMode || page.permissionRequest !== request
                || account !== page.details.account || channel !== page.details.channel)
                return
            page.permissionRequest = ""
            console.log("Channel details: permissions resolved", allowed)
            // Never replace the fields, resize the page or move focus
            // during permission completion.
            page.permissionGranted = allowed
            if (allowed) page.feedback = ""
        }
        function onConversionTeamsReceived(context, request, rows, error) {
            if (!page.pageActive || context !== page.details.context || request !== page.request
                || page.operation !== "conversionTeams")
                return
            page.operation = ""
            page.conversionTeams = rows
            conversionTeam.currentIndex = rows.length ? 0 : -1
            page.feedback = error || (rows.length ? "" : qsTr("No common teams are available."))
        }
        function onChannelPropertiesFinished(account, channel, request, success, error) {
            if (!page.pageActive || page.operation !== "properties" || page.request !== request
                || account !== page.details.account || channel !== page.details.channel)
                return
            page.operation = ""
            if (success) page.closeRequested()
            else page.feedback = error || qsTr("Could not update the channel.")
        }
        function onChannelActionFinished(context, request, success, error) {
            if (!page.pageActive || context !== page.details.context || request !== page.request || !page.operation.length) return
            const action = page.operation
            page.operation = ""
            if (!success) {
                page.feedback = error || qsTr("Operation failed.")
                return
            }
            page.feedback = ""
            if (action === "convert") page.closeRequested()
        }
    }
    contentItem: Item {
        ColumnLayout {
            anchors.fill: parent
            anchors.bottomMargin: Math.min(parent.height, page.keyboardInset)
            spacing: 0
            ToolBar {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                padding: 4
                background: Rectangle { color: MobileTheme.headerBackground }
                contentItem: RowLayout {
                    ToolButton {
                        objectName: "channelDetailsBackButton"
                        Layout.preferredWidth: 48
                        Layout.preferredHeight: 48
                        icon.source: Qt.resolvedUrl("icons/back.svg")
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: qsTr("Back")
                        enabled: !page.operation.length
                        onClicked: page.requestBack()
                    }
                    Label {
                        Layout.fillWidth: true
                        text: page.converting ? qsTr("Convert to private channel") : qsTr("Channel properties")
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        font.bold: true
                        font.pixelSize: 20
                        color: MobileTheme.headerText
                    }
                    Item { Layout.preferredWidth: 48 }
                }
            }
            Flickable {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: scroll
                objectName: "channelPropertiesScroll"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                clip: true
                contentWidth: width
                contentHeight: body.implicitHeight + 32
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: body
                    width: Math.max(0, Math.min(scroll.width - 32, 640))
                    x: Math.round((scroll.width - width) / 2)
                    y: 16
                    spacing: 12
                    ColumnLayout {
                        visible: page.propertiesMode
                        Layout.fillWidth: true
                        spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 5
                            FieldLabel { text: qsTr("Display name") }
                            FieldInput {
                                id: displayName
                                objectName: "channelDisplayNameField"
                                readOnly: !page.permissionGranted || !!page.operation.length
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
                                readOnly: !page.permissionGranted || !!page.operation.length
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
                                readOnly: !page.permissionGranted || !!page.operation.length
                                Accessible.name: qsTr("Purpose")
                                placeholderText: qsTr("Describe what this channel is for")
                            }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: page.converting
                        enabled: !page.operation.length && page.controller.canSend
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Convert this group message into a private channel. The existing conversation and history are retained.")
                            wrapMode: Text.Wrap
                        }
                        BackComboBox {
                            id: conversionTeam
                            Layout.fillWidth: true
                            model: page.conversionTeams
                            textRole: "label"
                        }
                        TextField {
                            id: conversionDisplay
                            Layout.fillWidth: true
                            onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
                            onCursorRectangleChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
                            placeholderText: qsTr("Display name")
                            onTextEdited: if (!conversionName.edited)
                                conversionName.text = page.controller.directory.generateName(text)
                        }
                        TextField {
                            id: conversionName
                            onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
                            onCursorRectangleChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
                            property bool edited: false
                            Layout.fillWidth: true
                            placeholderText: qsTr("URL name")
                            onTextEdited: edited = true
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        text: page.feedback || (page.operation.length ? qsTr("Working…")
                            : page.permissionRequest.length ? qsTr("Checking editing permissions…") : "")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: MobileTheme.secondaryText
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: footer.implicitHeight + 16
                color: MobileTheme.surface
                Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: MobileTheme.divider }
                RowLayout {
                    id: footer
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    FooterButton {
                        enabled: !page.operation.length
                        text: page.dirty || page.converting ? qsTr("Cancel") : qsTr("Close")
                        onClicked: page.requestBack()
                    }
                    FooterButton {
                        objectName: "saveChannelPropertiesButton"
                        visible: page.propertiesMode && (page.permissionGranted || page.dirty)
                        enabled: page.permissionGranted && !page.operation.length && topic.text.length <= 1024
                            && displayName.text.trim().length > 0 && page.dirty
                        text: qsTr("Save")
                        primary: true
                        onClicked: page.controller.saveChannelProperties(String(page.details.account),
                            String(page.details.team), String(page.details.channel), page.beginOperation("properties"),
                            page.originalProperties, {displayName: displayName.text, topic: topic.text, purpose: purposeField.text})
                    }
                    FooterButton {
                        visible: page.converting
                        enabled: page.controller.canSend && !page.operation.length && conversionTeam.currentIndex >= 0
                            && conversionDisplay.text.trim().length && page.controller.directory.validName(conversionName.text)
                        text: qsTr("Convert")
                        primary: true
                        onClicked: page.controller.convertCurrentGroup(page.details.context,
                            page.beginOperation("convert"), String(page.conversionTeams[conversionTeam.currentIndex].id),
                            conversionName.text, conversionDisplay.text.trim())
                    }
                }
            }
        }
    }
}
