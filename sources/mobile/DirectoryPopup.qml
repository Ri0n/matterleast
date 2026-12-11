// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "directoryPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.directory.mutating)
                return
            popup.backOrClose()
        }
    }
    required property var controller
    readonly property var directory: controller.directory
    anchors.centerIn: parent
    width: Math.min(parent.width - 16, 560)
    height: Math.min(parent.height - 32, 620)
    modal: true
    focus: true
    padding: 10
    property var teams: []
    property bool creating: false
    property bool createDirectly: false
    signal addMembersRequested()
    signal profileRequested(string userId)
    function backOrClose() {
        if (directory.mutating) return
        if (creating && !createDirectly) creating = false
        else close()
    }
    function beginCreation() {
        displayName.clear()
        urlName.clear()
        urlName.edited = false
        purpose.clear()
        privateChannel.checked = false
        creating = true
    }
    function selectTeam(index) {
        const item = teams[index]
        if (!item) return
        search.text = ""
        controller.openPublicDirectory(item.account, item.team)
        if (createDirectly && directory.mode === 1)
            beginCreation()
    }
    function chooseTeam(createChannel) {
        createDirectly = createChannel === true
        creating = false
        teams = controller.directoryTeams()
        search.text = ""
        if (teams.length === 1)
            selectTeam(0)
        open()
    }
    function showMembers() {
        teams = []
        search.text = ""
        controller.openMemberDirectory()
        if (directory.mode === 2) open()
    }
    function showSidebarMembers(account, team, channel) {
        teams = []
        search.text = ""
        if (controller.openSidebarMembers(account, team, channel))
            open()
    }
    closePolicy: directory.mutating ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    onClosed: { directory.clear(); teams = []; search.text = ""; creating = false; createDirectly = false }
    Connections {
        target: popup.directory
        function onChannelSelected(account, channel) { popup.close() }
        function onChanged() {
            if (popup.opened && popup.directory.mode === 0 && !popup.teams.length)
                popup.close()
        }
    }
    contentItem: ColumnLayout {
        Label {
            Layout.fillWidth: true
            text: popup.creating || popup.createDirectly ? qsTr("New channel")
                : popup.directory.mode ? popup.directory.title : qsTr("Browse public channels")
            font.bold: true
            elide: Text.ElideRight
        }
        BackComboBox {
            id: team
            Layout.fillWidth: true
            objectName: "directoryTeamPicker"
            visible: popup.teams.length > 1 && !popup.creating
            enabled: !popup.directory.mutating
            model: popup.teams
            textRole: "label"
            onActivated: function(index) { popup.selectTeam(index) }
            onModelChanged: if (popup.teams.length) currentIndex = -1
            displayText: currentIndex < 0 ? qsTr("Choose team") : currentText
        }
        Label {
            Layout.fillWidth: true
            visible: popup.creating && popup.directory.mode === 1
            text: popup.directory.title
            color: MobileTheme.secondaryText
            elide: Text.ElideRight
        }
        Label {
            Layout.fillWidth: true
            visible: popup.directory.mode === 0 && !popup.teams.length
            text: qsTr("No connected teams available.")
            color: MobileTheme.secondaryText
            wrapMode: Text.WordWrap
        }
        TextField {
            id: search
            Layout.fillWidth: true
            visible: !popup.creating && !popup.createDirectly
            enabled: popup.directory.mode !== 0 && !popup.directory.mutating
            placeholderText: qsTr("Search")
            onTextEdited: popup.directory.search(text)
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: popup.directory.status
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: MobileTheme.secondaryText
        }
        ColumnLayout {
            visible: popup.creating
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextField {
                id: displayName
                Layout.fillWidth: true
                placeholderText: qsTr("Display name")
                onTextEdited: if (!urlName.edited) urlName.text = popup.directory.generateName(text)
            }
            TextField {
                id: urlName
                property bool edited: false
                Layout.fillWidth: true
                placeholderText: qsTr("URL name")
                onTextEdited: edited = true
            }
            TextArea {
                id: purpose
                Layout.fillWidth: true
                placeholderText: qsTr("Purpose")
                wrapMode: Text.Wrap
            }
            CheckBox { id: privateChannel; text: qsTr("Private channel") }
            Button {
                text: qsTr("Create")
                enabled: !popup.directory.busy && displayName.text.trim().length > 0 && popup.directory.validName(urlName.text)
                onClicked: popup.directory.createChannel(displayName.text, urlName.text, purpose.text, privateChannel.checked)
            }
            Item { Layout.fillHeight: true }
        }
        QuickLongList {
            id: list
            visible: !popup.creating && !popup.createDirectly
            Layout.fillWidth: true
            Layout.fillHeight: true
            listModel: popup.directory
            rowDelegate: Item {
                id: item
                required property string rowKey
                required property real rowTop
                required property var rowData
                width: list.width
                y: rowTop
                height: 82
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 8
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        TapHandler {
                            enabled: popup.directory.mode === 2 && !!item.rowData.id
                            gesturePolicy: TapHandler.DragThreshold
                            onTapped: popup.profileRequested(String(item.rowData.id))
                        }
                        Label {
                            Layout.fillWidth: true
                            text: String(item.rowData.title || "")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.bold: true
                        }
                        Label {
                            Layout.fillWidth: true
                            text: String(item.rowData.detail || "")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: MobileTheme.secondaryText
                        }
                        Label {
                            Layout.fillWidth: true
                            text: popup.directory.mode === 1
                                  ? (item.rowData.count >= 0 ? qsTr("%1 members").arg(item.rowData.count) : "")
                                  : String(item.rowData.role || "")
                            color: MobileTheme.secondaryText
                            font.pixelSize: 12
                        }
                    }
                    Button {
                        visible: popup.directory.mode === 1
                        text: item.rowData.joined ? qsTr("Open") : qsTr("Join")
                        enabled: !popup.directory.mutating
                        onClicked: popup.directory.activate(item.rowKey, String(item.rowData.id))
                    }
                    Button {
                        visible: popup.directory.mode === 2 && !!item.rowData.editable
                        enabled: !item.rowData.pending
                        text: item.rowData.admin ? qsTr("Make member") : qsTr("Make admin")
                        onClicked: popup.directory.setAdmin(item.rowKey, String(item.rowData.id), !item.rowData.admin)
                    }
                }
            }
        }
        Item { Layout.fillHeight: true; visible: popup.createDirectly && !popup.creating }
        RowLayout {
            Layout.fillWidth: true
            Button {
                text: popup.creating && !popup.createDirectly ? qsTr("Back") : qsTr("Close")
                enabled: !popup.directory.mutating
                onClicked: popup.backOrClose()
            }
            Item { Layout.fillWidth: true }
            Button {
                visible: popup.directory.mode === 2 && popup.directory.canAddMembers
                text: qsTr("Add members")
                onClicked: popup.addMembersRequested()
            }
            Button {
                visible: popup.directory.mode === 1 && !popup.creating && !popup.createDirectly
                enabled: !popup.directory.busy
                text: qsTr("New channel")
                onClicked: popup.beginCreation()
            }
            Button {
                visible: !popup.creating && !popup.createDirectly
                text: qsTr("Retry")
                enabled: popup.directory.mode !== 0 && !popup.directory.busy
                onClicked: popup.directory.retry()
            }
        }
    }
}
