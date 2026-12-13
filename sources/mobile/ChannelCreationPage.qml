// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Page {
    id: page
    objectName: "channelCreationPage"
    required property var controller
    readonly property var directory: controller.directory
    property real keyboardInset: 0
    property var teams: []
    property string targetError: ""
    readonly property bool pageActive: StackView.status === StackView.Active
    readonly property bool targetReady: directory.mode === 3
    signal closeRequested()
    function prepare(account, team) {
        directory.clear()
        targetError = ""
        teams = controller.directoryTeams()
        nameField.text = ""
        slug.text = ""
        slug.edited = false
        topic.text = ""
        purpose.text = ""
        privateChannel.checked = false
        nameField.focus = false
        slug.focus = false
        topic.focus = false
        purpose.focus = false
        scroll.contentY = 0
        const index = teams.findIndex(item => item.account === account && item.team === team)
        teamPicker.currentIndex = index >= 0 ? index : teams.length === 1 ? 0 : -1
        if (teamPicker.currentIndex >= 0) selectTeam(teamPicker.currentIndex)
    }
    function selectTeam(index) {
        const target = teams[index]
        targetError = ""
        if (target && !controller.openChannelCreation(String(target.account), String(target.team))) {
            directory.clear()
            targetError = qsTr("The selected team is no longer available.")
        }
    }
    function requestBack() {
        if (!directory.mutating) closeRequested()
        return true
    }
    StackView.onDeactivating: if (directory.mode === 3) directory.clear()
    Connections {
        target: page.directory
        function onChannelSelected(account, channel) { if (page.pageActive) page.closeRequested() }
        function onChanged() {
            if (page.pageActive && !page.targetReady && teamPicker.currentIndex >= 0) {
                // A team switch temporarily clears the model. Check after the
                // synchronous selection or successful creation has settled.
                Qt.callLater(function() {
                    if (page.pageActive && !page.targetReady) {
                        page.teams = page.controller.directoryTeams()
                        teamPicker.currentIndex = -1
                        page.targetError = qsTr("The selected team is no longer available. Choose a team.")
                    }
                })
            }
        }
    }
    function revealFocusedField() {
        if (!pageActive || scroll.height <= 0) return
        const field = [nameField, slug, topic, purpose].find(item => item.activeFocus)
        if (!field) return
        const cursor = field.cursorRectangle
        const y = field.mapToItem(scroll.contentItem, 0, cursor.y).y
        const bottom = y + cursor.height + 12
        if (bottom > scroll.contentY + scroll.height)
            scroll.contentY = Math.min(Math.max(0, scroll.contentHeight - scroll.height), bottom - scroll.height)
        else if (y - 12 < scroll.contentY)
            scroll.contentY = Math.max(0, y - 12)
    }
    onKeyboardInsetChanged: Qt.callLater(revealFocusedField)
    focus: true
    padding: 0
    background: Rectangle { color: MobileTheme.windowBackground }
    component FieldLabel: Label {
        Layout.fillWidth: true
        font.pixelSize: 14
        font.weight: Font.Medium
        color: MobileTheme.secondaryText
    }
    component Field: TextField {
        id: field
        Layout.fillWidth: true
        Layout.preferredHeight: 44
        padding: 10
        font.pixelSize: 16
        color: MobileTheme.primaryText
        placeholderTextColor: MobileTheme.placeholderText
        onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        onCursorRectangleChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        background: Rectangle {
            radius: 8
            color: MobileTheme.surface
            border.width: field.activeFocus ? 2 : 1
            border.color: field.activeFocus ? MobileTheme.accent : MobileTheme.divider
        }
    }
    component Area: TextArea {
        id: field
        Layout.fillWidth: true
        Layout.minimumHeight: 84
        Layout.preferredHeight: Math.max(84, contentHeight + topPadding + bottomPadding)
        padding: 10
        wrapMode: TextEdit.Wrap
        textFormat: TextEdit.PlainText
        font.pixelSize: 16
        color: MobileTheme.primaryText
        placeholderTextColor: MobileTheme.placeholderText
        onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        onCursorRectangleChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        background: Rectangle {
            radius: 8
            color: MobileTheme.surface
            border.width: field.activeFocus ? 2 : 1
            border.color: field.activeFocus ? MobileTheme.accent : MobileTheme.divider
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
                        Layout.preferredWidth: 48
                        Layout.preferredHeight: 48
                        icon.source: Qt.resolvedUrl("icons/back.svg")
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: qsTr("Back")
                        enabled: !page.directory.mutating
                        onClicked: page.requestBack()
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("New channel")
                        font.pixelSize: 20
                        font.bold: true
                        color: MobileTheme.headerText
                        elide: Text.ElideRight
                    }
                    Item { Layout.preferredWidth: 48 }
                }
            }
            Flickable {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                clip: true
                contentWidth: width
                contentHeight: form.implicitHeight + 32
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: form
                    width: Math.max(0, Math.min(scroll.width - 32, 640))
                    x: Math.round((scroll.width - width) / 2)
                    y: 16
                    spacing: 10
                    enabled: !page.directory.mutating
                    FieldLabel { text: qsTr("Team") }
                    BackComboBox {
                        id: teamPicker
                        objectName: "channelCreationTeam"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 44
                        model: page.teams
                        textRole: "label"
                        displayText: currentIndex < 0 ? qsTr("Choose team") : currentText
                        onActivated: function(index) { page.selectTeam(index) }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !page.teams.length
                        text: qsTr("No connected teams available.")
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                    FieldLabel { text: qsTr("Display name") }
                    Field {
                        id: nameField
                        objectName: "newChannelDisplayName"
                        placeholderText: qsTr("Channel name")
                        Accessible.name: qsTr("Display name")
                        onTextEdited: if (!slug.edited) slug.text = page.directory.generateName(text)
                    }
                    FieldLabel { text: qsTr("URL name") }
                    Field {
                        id: slug
                        objectName: "newChannelUrlName"
                        property bool edited: false
                        placeholderText: qsTr("channel-name")
                        Accessible.name: qsTr("URL name")
                        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                        onTextEdited: edited = true
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: slug.text.length > 0 && !page.directory.validName(slug.text)
                        text: qsTr("Use lowercase letters, digits, hyphens or underscores (up to 64 characters).")
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                    FieldLabel { text: qsTr("Topic") }
                    Area {
                        id: topic
                        objectName: "newChannelTopic"
                        placeholderText: qsTr("Add a topic")
                        Accessible.name: qsTr("Topic")
                    }
                    FieldLabel { text: qsTr("Purpose") }
                    Area {
                        id: purpose
                        objectName: "newChannelPurpose"
                        placeholderText: qsTr("Describe what this channel is for")
                        Accessible.name: qsTr("Purpose")
                    }
                    CheckBox {
                        id: privateChannel
                        objectName: "newChannelPrivate"
                        Layout.fillWidth: true
                        text: qsTr("Private channel")
                    }
                    Label {
                        Layout.fillWidth: true
                        text: privateChannel.checked ? qsTr("Only invited members can join.")
                            : qsTr("Team members can discover and join this channel.")
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        text: topic.text.length > 1024 ? qsTr("Topic must not exceed 1024 characters.")
                            : page.targetError || page.directory.creationError
                        textFormat: Text.PlainText
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 60
                color: MobileTheme.surface
                Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: MobileTheme.divider }
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    Item { Layout.fillWidth: true }
                    Button {
                        Layout.minimumHeight: 44
                        text: qsTr("Cancel")
                        enabled: !page.directory.mutating
                        onClicked: page.requestBack()
                    }
                    Button {
                        objectName: "createChannelButton"
                        Layout.minimumHeight: 44
                        text: page.directory.mutating ? qsTr("Creating…") : qsTr("Create")
                        enabled: page.targetReady && !page.directory.mutating && nameField.text.trim().length > 0
                            && page.directory.validName(slug.text) && topic.text.length <= 1024
                        palette.buttonText: enabled ? MobileTheme.accentText : MobileTheme.secondaryText
                        background: Rectangle { radius: 8; color: parent.enabled ? MobileTheme.accent : MobileTheme.divider }
                        onClicked: page.directory.createChannel(nameField.text, slug.text, purpose.text, topic.text, privateChannel.checked)
                    }
                }
            }
        }
    }
}
