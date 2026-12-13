// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

DirectoryPopupBase {
    id: popup
    objectName: "userGroupsPopup"
    required property var controller
    readonly property var groupsModel: controller.userGroups
    property var accounts: []
    signal profileRequested(string account, string user)
    property bool mentionEdited: false
    property bool mentionOnly: false
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() { popup.back() }
    }
    function back() {
        if (groupsModel.saving)
            return
        if (mentionOnly)
            close()
        else if (groupsModel.editing)
            groupsModel.back()
        else
            close()
    }
    function showMention() {
        mentionOnly = true
        loadFields()
        open()
    }
    function showGroups() {
        mentionOnly = false
        accounts = controller.pickerAccounts()
        groupSearch.text = ""
        accountBox.currentIndex = accounts.findIndex(item => item.id === controller.accountId)
        if (accountBox.currentIndex < 0 && accounts.length === 1)
            accountBox.currentIndex = 0
        if (accountBox.currentIndex >= 0)
            controller.openUserGroups(String(accounts[accountBox.currentIndex].id))
        open()
    }
    function loadFields() {
        mentionEdited = !groupsModel.newGroup
        groupName.text = groupsModel.newGroup ? "" : String(groupsModel.group.label || "")
        mention.text = groupsModel.newGroup ? "" : "@" + String(groupsModel.group.name || "")
        memberSearch.text = ""
    }
    onClosed: {
        groupsModel.clear()
        accounts = []
        mentionOnly = false
    }
    preferredWidth: 540
    preferredHeight: 650
    closePolicy: groupsModel.saving ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    padding: 12
    contentItem: ColumnLayout {
        Label {
            Layout.fillWidth: true
            text: !popup.groupsModel.editing ? qsTr("User groups")
                : popup.groupsModel.newGroup ? qsTr("Create group") : qsTr("User group")
            font.bold: true
            font.pixelSize: 20
        }
        ColumnLayout {
            visible: !popup.groupsModel.editing
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            BackComboBox {
                id: accountBox
                Layout.fillWidth: true
                visible: popup.accounts.length > 1
                model: popup.accounts
                textRole: "label"
                displayText: currentIndex < 0 ? qsTr("Choose server") : currentText
                onActivated: {
                    groupSearch.text = ""
                    popup.controller.openUserGroups(String(popup.accounts[currentIndex].id))
                }
            }
            ListView {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: groupList
                objectName: "groupsViewport"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                clip: true
                reuseItems: true
                model: popup.groupsModel.groups
                delegate: ItemDelegate {
                    required property var modelData
                    width: groupList.width
                    enabled: !popup.groupsModel.busy
                    contentItem: RowLayout {
                        DirectoryAvatar {
                            controller: popup.controller
                            symbol: "members"
                        }
                        ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Label {
                            Layout.fillWidth: true
                            text: String(modelData.label) + (modelData.archived ? qsTr(" (archived)") : "")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                        }
                        Label {
                            Layout.fillWidth: true
                            text: "@" + modelData.name + " · " + qsTr("%1 members").arg(modelData.count)
                            color: MobileTheme.secondaryText
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                        }
                        }
                    }
                    onClicked: if (popup.groupsModel.openGroup(String(modelData.id))) popup.loadFields()
                }
                ScrollBar.vertical: ScrollBar {}
            }
            Label {
                Layout.fillWidth: true
                visible: !popup.groupsModel.busy && !popup.groupsModel.groups.length && !popup.groupsModel.error.length
                text: popup.groupsModel.active ? qsTr("No matching groups.") : qsTr("Choose a connected server.")
                wrapMode: Text.Wrap
            }
            TextField {
                id: groupSearch
                objectName: "groupsBottomFilter"
                Layout.fillWidth: true
                enabled: popup.groupsModel.active
                placeholderText: qsTr("Search groups")
                onTextEdited: popup.groupsModel.searchGroups(text)
            }
            RowLayout {
                Layout.fillWidth: true
                Button {
                    text: qsTr("Retry")
                    enabled: popup.groupsModel.active && !popup.groupsModel.busy
                    onClicked: popup.groupsModel.searchGroups(groupSearch.text)
                }
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Create group")
                    enabled: popup.groupsModel.active && !popup.groupsModel.saving
                    onClicked: if (popup.groupsModel.createGroup()) popup.loadFields()
                }
            }
        }
        ColumnLayout {
            visible: popup.groupsModel.editing
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            TextField {
                id: groupName
                Layout.fillWidth: true
                readOnly: !popup.groupsModel.canEdit || popup.groupsModel.saving
                placeholderText: qsTr("Group name")
                onTextEdited: if (!popup.mentionEdited)
                    mention.text = "@" + popup.groupsModel.suggestMention(text)
            }
            TextField {
                id: mention
                Layout.fillWidth: true
                readOnly: !popup.groupsModel.canEdit || popup.groupsModel.saving
                placeholderText: qsTr("@mention")
                inputMethodHints: Qt.ImhNoPredictiveText
                onTextEdited: popup.mentionEdited = true
            }
            Label {
                Layout.fillWidth: true
                visible: popup.groupsModel.membersReady && !popup.groupsModel.canEdit
                text: popup.mentionOnly ? qsTr("Group members") : qsTr("Directory-backed or archived groups are read-only.")
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Members (%1)").arg(popup.groupsModel.members.length)
                font.bold: true
            }
            ListView {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: memberList
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                clip: true
                model: popup.groupsModel.members
                delegate: RowLayout {
                    required property var modelData
                    width: memberList.width
                    DirectoryAvatar {
                        controller: popup.controller
                        accountId: popup.groupsModel.accountId
                        userId: String(modelData.id)
                        label: String(modelData.label)
                        onProfileRequested: function(account, user) { popup.profileRequested(account, user) }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Label {
                            Layout.fillWidth: true
                            text: String(modelData.label)
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                        }
                        RowLayout {
                            Label {
                                Layout.fillWidth: true
                                text: "@" + String(modelData.username)
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: MobileTheme.secondaryText
                            }
                            DirectoryInlineAction {
                                visible: popup.groupsModel.canEdit
                                enabled: !popup.groupsModel.busy
                                text: qsTr("Remove")
                                symbol: "trash"
                                onClicked: popup.groupsModel.toggleMember(String(modelData.id))
                            }
                        }
                    }
                }
                ScrollBar.vertical: ScrollBar {}
            }
            ListView {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: candidateList
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(180, contentHeight)
                Layout.minimumHeight: 0
                visible: popup.groupsModel.canEdit && count > 0
                clip: true
                model: popup.groupsModel.candidates
                delegate: RowLayout {
                    required property var modelData
                    width: candidateList.width
                    DirectoryAvatar {
                        controller: popup.controller
                        accountId: popup.groupsModel.accountId
                        userId: String(modelData.id)
                        label: String(modelData.label)
                        onProfileRequested: function(account, user) { popup.profileRequested(account, user) }
                    }
                    ItemDelegate {
                        Layout.fillWidth: true
                        enabled: !popup.groupsModel.saving
                        contentItem: ColumnLayout {
                            Label {
                                Layout.fillWidth: true
                                text: String(modelData.label)
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: "@" + String(modelData.username)
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: MobileTheme.secondaryText
                            }
                        }
                        onClicked: popup.groupsModel.toggleMember(String(modelData.id))
                    }
                }
                ScrollBar.vertical: ScrollBar {}
            }
            TextField {
                id: memberSearch
                objectName: "groupMemberBottomFilter"
                Layout.fillWidth: true
                visible: popup.groupsModel.canEdit
                enabled: !popup.groupsModel.saving
                placeholderText: qsTr("Search people to add")
                onTextEdited: popup.groupsModel.searchUsers(text)
            }
            RowLayout {
                Layout.fillWidth: true
                Button {
                    text: qsTr("Retry members")
                    visible: !popup.groupsModel.membersReady && !popup.groupsModel.newGroup
                    enabled: popup.groupsModel.active && !popup.groupsModel.busy
                    onClicked: popup.groupsModel.loadMembers()
                }
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Save")
                    visible: popup.groupsModel.canEdit
                    enabled: !popup.groupsModel.busy
                    onClicked: popup.groupsModel.save(groupName.text, mention.text)
                }
            }
        }
        BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: popup.groupsModel.busy; visible: running }
        Label {
            Layout.fillWidth: true
            visible: popup.groupsModel.error.length > 0
            text: popup.groupsModel.error
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        Button {
            Layout.alignment: Qt.AlignRight
            text: popup.groupsModel.editing ? qsTr("Back") : qsTr("Close")
            enabled: !popup.groupsModel.saving
            onClicked: popup.back()
        }
    }
}
