// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

DirectoryPopupBase {
    id: popup
    objectName: "userPickerPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
    }
    required property var controller
    readonly property var picker: controller.userPicker
    property var accounts: []
    signal profileRequested(string account, string user)
    preferredWidth: 560
    preferredHeight: 650
    padding: 10
    function showConversations() {
        accounts = controller.pickerAccounts()
        search.text = ""
        if (accounts.length === 1) controller.openConversationPicker(accounts[0].id)
        open()
    }
    function showInvitations() {
        accounts = []
        search.text = ""
        if (picker.active) open()
    }
    onClosed: { picker.clear(); accounts = []; search.text = "" }
    Connections {
        target: popup.picker
        function onChannelSelected(account, channel) { popup.close() }
        function onChanged() {
            if (popup.opened && !popup.accounts.length && !popup.picker.active) popup.close()
        }
    }
    contentItem: ColumnLayout {
        Label {
            Layout.fillWidth: true
            text: popup.picker.inviting ? qsTr("Add members") : qsTr("New conversation")
            font.bold: true
        }
        BackComboBox {
            id: account
            Layout.fillWidth: true
            visible: popup.accounts.length > 1
            enabled: !popup.picker.busy
            model: popup.accounts
            textRole: "label"
            displayText: currentIndex < 0 ? qsTr("Choose account") : currentText
            onModelChanged: currentIndex = -1
            onActivated: function(index) {
                search.text = ""
                popup.controller.openConversationPicker(popup.accounts[index].id)
            }
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: 42
            visible: popup.picker.selected.length > 0
            contentWidth: selectedRow.implicitWidth
            contentHeight: selectedRow.implicitHeight
            Row {
                id: selectedRow
                spacing: 4
                Repeater {
                    model: popup.picker.selected
                    delegate: Button {
                        required property var modelData
                        text: String(modelData.label) + " ×"
                        enabled: !popup.picker.busy
                        onClicked: popup.picker.toggle(String(modelData.id))
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: popup.picker.status || (popup.picker.busy ? qsTr("Working…") : "")
            color: MobileTheme.secondaryText
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        ListView {
            id: results
            objectName: "userPickerViewport"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            reuseItems: true
            model: popup.picker.rows
            delegate: Item {
                id: row
                required property var modelData
                width: results.width
                height: 62
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 4
                    spacing: 8
                    DirectoryAvatar {
                        controller: popup.controller
                        accountId: popup.picker.accountId
                        userId: row.modelData.group ? "" : String(row.modelData.id || "")
                        label: String(row.modelData.label || "")
                        presence: String(row.modelData.presence || "")
                        symbol: row.modelData.group ? "members" : ""
                        onProfileRequested: function(account, user) { popup.profileRequested(account, user) }
                    }
                    ItemDelegate {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.fillHeight: true
                        padding: 0
                        enabled: !popup.picker.busy && !row.modelData.disabled
                        highlighted: !!row.modelData.selected
                        contentItem: ColumnLayout {
                            spacing: 0
                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: String(row.modelData.label || "")
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                }
                                EmojiGlyph {
                                    visible: !!row.modelData.emoji
                                    glyphExtent: 18
                                    presentation: visible ? popup.controller.accountEmojiPresentation(popup.picker.accountId,
                                        String(row.modelData.emoji), popup.controller.emojiRevision) : ({})
                                }
                                Label {
                                    visible: !!row.modelData.statusText
                                    Layout.maximumWidth: row.width * 0.30
                                    Layout.minimumWidth: 0
                                    text: String(row.modelData.statusText || "")
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: MobileTheme.secondaryText
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: row.modelData.disabled ? qsTr("Already in channel") : String(row.modelData.detail || "")
                                    textFormat: Text.PlainText
                                    color: MobileTheme.secondaryText
                                    elide: Text.ElideRight
                                }
                                DirectoryInlineAction {
                                    visible: !!row.modelData.open
                                    enabled: !popup.picker.busy
                                    text: qsTr("Open")
                                    onClicked: popup.picker.openExisting(String(row.modelData.conversation))
                                }
                            }
                        }
                        onClicked: {
                            if (row.modelData.group) popup.picker.useGroup(String(row.modelData.id))
                            else popup.picker.toggle(String(row.modelData.id))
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
            ScrollBar.vertical: ScrollBar {}
        }
        TextField {
            id: search
            objectName: "userPickerBottomFilter"
            Layout.fillWidth: true
            enabled: popup.picker.active && !popup.picker.busy
            placeholderText: qsTr("Search people or conversations")
            onTextEdited: popup.picker.search(text)
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: qsTr("Close"); onClicked: popup.close() }
            Item { Layout.fillWidth: true }
            Button {
                text: popup.picker.inviting ? qsTr("Add selected") : qsTr("Open or create")
                enabled: popup.picker.active && !popup.picker.busy && popup.picker.selected.length > 0
                onClicked: popup.picker.submit()
            }
        }
    }
}
