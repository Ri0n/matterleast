// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

DirectoryPopupBase {
    id: popup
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
    preferredWidth: 560
    preferredHeight: 620
    padding: 10
    property var teams: []
    property var pendingCreation: null
    signal creationRequested(string account, string team)
    signal addMembersRequested()
    signal profileRequested(string userId)
    function backOrClose() {
        if (!directory.mutating) close()
    }
    function beginCreation() {
        pendingCreation = {account: directory.accountId, team: directory.teamId}
        close()
    }
    function selectTeam(index) {
        const item = teams[index]
        if (!item) return
        search.text = ""
        controller.openPublicDirectory(item.account, item.team)
    }
    function chooseTeam() {
        teams = controller.directoryTeams()
        search.text = ""
        if (teams.length === 1) selectTeam(0)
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
    onClosed: {
        const target = pendingCreation
        pendingCreation = null
        directory.clear()
        teams = []
        search.text = ""
        if (target) Qt.callLater(function() { popup.creationRequested(target.account, target.team) })
    }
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
            text: popup.directory.mode ? popup.directory.title : qsTr("Browse public channels")
            font.bold: true
            elide: Text.ElideRight
        }
        BackComboBox {
            id: team
            Layout.fillWidth: true
            objectName: "directoryTeamPicker"
            visible: popup.teams.length > 1
            enabled: !popup.directory.mutating
            model: popup.teams
            textRole: "label"
            onActivated: function(index) { popup.selectTeam(index) }
            onModelChanged: if (popup.teams.length) currentIndex = -1
            displayText: currentIndex < 0 ? qsTr("Choose team") : currentText
        }
        Label {
            Layout.fillWidth: true
            visible: popup.directory.mode === 0 && !popup.teams.length
            text: qsTr("No connected teams available.")
            color: MobileTheme.secondaryText
            wrapMode: Text.WordWrap
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: popup.directory.status
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: MobileTheme.secondaryText
        }
        QuickLongList {
            id: list
            objectName: "directoryViewport"

            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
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
                    DirectoryAvatar {
                        controller: popup.controller
                        accountId: popup.directory.accountId
                        userId: popup.directory.mode === 2 ? String(item.rowData.id || "") : ""
                        label: String(item.rowData.title || "")
                        presence: String(item.rowData.presence || "")
                        onProfileRequested: function(account, user) { popup.profileRequested(user) }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: String(item.rowData.title || "")
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                TapHandler {
                                    enabled: popup.directory.mode === 2 && !!item.rowData.id
                                    onTapped: popup.profileRequested(String(item.rowData.id))
                                }
                            }
                            EmojiGlyph {
                                visible: !!item.rowData.emoji
                                glyphExtent: 18
                                presentation: visible ? popup.controller.accountEmojiPresentation(popup.directory.accountId,
                                    String(item.rowData.emoji), popup.controller.emojiRevision) : ({})
                            }
                            Label {
                                visible: !!item.rowData.statusText
                                Layout.maximumWidth: item.width * 0.30
                                Layout.minimumWidth: 0
                                text: String(item.rowData.statusText || "")
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: MobileTheme.secondaryText
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Label {
                                visible: popup.directory.mode === 1
                                text: item.rowData.count >= 0 ? qsTr("%1 members").arg(item.rowData.count) : ""
                                font.pixelSize: 12
                                color: MobileTheme.secondaryText
                            }
                            Label {
                                visible: popup.directory.mode === 2 && !item.rowData.editable
                                text: String(item.rowData.role || "")
                                font.pixelSize: 13
                                color: MobileTheme.secondaryText
                            }
                            DirectoryInlineAction {
                                visible: popup.directory.mode === 1
                                text: item.rowData.joined ? qsTr("Open") : qsTr("Join")
                                enabled: !popup.directory.mutating
                                onClicked: popup.directory.activate(item.rowKey, String(item.rowData.id))
                            }
                            DirectoryInlineAction {
                                visible: popup.directory.mode === 2 && !!item.rowData.channelRoleAction
                                enabled: !item.rowData.pending
                                text: (item.rowData.editable ? String(item.rowData.role || "") : qsTr("Channel role")) + " ⌄"
                                onClicked: {
                                    roleMenu.targetKey = item.rowKey
                                    roleMenu.targetId = String(item.rowData.id)
                                    roleMenu.wasAdmin = !!item.rowData.admin
                                    roleMenu.open()
                                }
                                Menu {
                                    id: roleMenu
                                    property string targetKey
                                    property string targetId
                                    property bool wasAdmin
                                    MenuItem {
                                        text: qsTr("Member")
                                        checkable: true
                                        checked: !roleMenu.wasAdmin
                                        onTriggered: popup.directory.setAdmin(roleMenu.targetKey, roleMenu.targetId, false)
                                    }
                                    MenuItem {
                                        text: qsTr("Channel admin")
                                        checkable: true
                                        checked: roleMenu.wasAdmin
                                        onTriggered: popup.directory.setAdmin(roleMenu.targetKey, roleMenu.targetId, true)
                                    }
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                visible: popup.directory.mode === 1 && !!item.rowData.detail
                                text: String(item.rowData.detail || "")
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: MobileTheme.secondaryText
                                font.pixelSize: 12
                            }
                            DirectoryInlineAction {
                                visible: popup.directory.mode === 2
                                enabled: !item.rowData.removalPending
                                text: qsTr("Remove")
                                symbol: "trash"
                                onClicked: popup.directory.removeMember(item.rowKey, String(item.rowData.id))
                            }
                            Item { Layout.fillWidth: true; visible: popup.directory.mode === 2 }
                        }
                    }
                }
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 1
                    color: MobileTheme.divider
                }
            }
        }
        TextField {
            id: search
            objectName: "directoryBottomFilter"
            Layout.fillWidth: true

            enabled: popup.directory.mode !== 0 && !popup.directory.mutating
            placeholderText: qsTr("Search")
            onTextEdited: popup.directory.search(text)
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
                text: qsTr("Close")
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
                visible: popup.directory.mode === 1
                enabled: !popup.directory.busy
                text: qsTr("New channel")
                onClicked: popup.beginCreation()
            }
            Button {
                visible: !popup.directory.mutating && !!popup.directory.status
                text: qsTr("Retry")
                enabled: popup.directory.mode !== 0 && !popup.directory.busy
                onClicked: popup.directory.retry()
            }
        }
    }
}
