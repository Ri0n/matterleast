// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "joinTeamPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            // Leaving a read-only list fetch is safe; do not abandon a join.
            if (!popup.busy || !popup.joining.length)
                popup.close()
        }
    }
    required property var controller
    property var accounts: []
    property var teams: []
    property string account: ""
    property string request: ""
    property int serial: 0
    property bool busy: false
    property string error: ""
    property string joining: ""
    function showTeams() {
        accounts = controller.pickerAccounts()
        teams = []
        joining = ""
        request = ""
        error = ""
        busy = false
        // Default to the account of the currently displayed team, while
        // retaining an explicit server selector in merged Views.
        account = accounts.some(row => row.id === controller.accountId)
            ? controller.accountId : accounts.length === 1 ? String(accounts[0].id) : ""
        accountBox.currentIndex = accounts.findIndex(row => row.id === account)
        open()
        if (account.length)
            load()
    }
    function load() {
        if (!account.length)
            return
        request = String(++serial)
        error = ""
        teams = []
        joining = ""
        busy = true
        controller.requestJoinableTeams(account, request)
    }
    function join() {
        if (busy || !joining.length)
            return
        request = String(++serial)
        busy = true
        error = ""
        controller.joinSelectedTeam(account, joining, request)
    }
    onAboutToHide: request = ""
    onClosed: { busy = false; joining = ""; teams = [] }
    Connections {
        target: popup.controller
        function onAccountChanged() { if (popup.visible) popup.close() }
        function onJoinableTeamsReceived(request, rows, error) {
            if (!popup.visible || popup.request !== request)
                return
            popup.busy = false
            popup.teams = rows
            popup.error = error
        }
        function onTeamJoinFinished(request, success, error) {
            if (!popup.visible || popup.request !== request)
                return
            popup.busy = false
            if (success)
                popup.close()
            else
                popup.error = error || qsTr("Could not join team.")
        }
    }
    anchors.centerIn: parent
    width: Math.min(380, parent.width - 24)
    height: Math.min(520, parent.height - 24)
    padding: 12
    modal: true
    focus: true
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ColumnLayout {
        Label {
            Layout.fillWidth: true
            text: qsTr("Add another team")
            font.bold: true
            font.pixelSize: 20
        }
        BackComboBox {
            id: accountBox
            objectName: "joinTeamAccountBox"
            Layout.fillWidth: true
            visible: popup.accounts.length > 1
            enabled: !popup.busy
            model: popup.accounts
            textRole: "label"
            displayText: currentIndex < 0 ? qsTr("Choose server") : currentText
            onActivated: {
                popup.account = String(popup.accounts[currentIndex].id)
                popup.load()
            }
        }
        Label {
            Layout.fillWidth: true
            visible: !popup.busy && !popup.teams.length
            text: popup.error || (!popup.accounts.length ? qsTr("No connected account.")
                : !popup.account.length ? qsTr("Select an account.")
                : qsTr("No additional public teams."))
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        ListView {
            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
            flickDeceleration: MobileTheme.flickDeceleration
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: popup.teams
            delegate: ItemDelegate {
                required property var modelData
                width: ListView.view.width
                enabled: !popup.busy
                highlighted: popup.joining === String(modelData.id)
                contentItem: ColumnLayout {
                    Label {
                        Layout.fillWidth: true
                        text: String(modelData.label || modelData.id)
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !!modelData.description
                        text: String(modelData.description || "")
                        textFormat: Text.PlainText
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                }
                onClicked: popup.joining = String(modelData.id)
            }
            ScrollBar.vertical: ScrollBar {}
        }
        BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: popup.busy; visible: running }
        Label {
            Layout.fillWidth: true
            visible: popup.error.length > 0 && popup.teams.length > 0
            text: popup.error
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: qsTr("Close"); onClicked: popup.close() }
            Item { Layout.fillWidth: true }
            Button { text: qsTr("Retry"); enabled: !popup.busy && popup.account.length > 0; onClicked: popup.load() }
            Button { text: qsTr("Join"); enabled: !popup.busy && popup.joining.length > 0; onClicked: popup.join() }
        }
    }
}
