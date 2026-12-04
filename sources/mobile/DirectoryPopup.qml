// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    required property var controller
    readonly property var directory: controller.directory
    anchors.centerIn: parent
    width: Math.min(parent.width - 16, 560)
    height: Math.min(parent.height - 32, 620)
    modal: true
    focus: true
    padding: 10
    property var teams: []
    function chooseTeam() {
        teams = controller.directoryTeams()
        search.text = ""
        open()
    }
    function showMembers() {
        teams = []
        search.text = ""
        controller.openMemberDirectory()
        if (directory.mode === 2) open()
    }
    onClosed: { directory.clear(); teams = []; search.text = "" }
    Connections {
        target: popup.directory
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
        ComboBox {
            id: team
            Layout.fillWidth: true
            visible: popup.teams.length > 0
            model: popup.teams
            textRole: "label"
            onActivated: function(index) {
                search.text = ""
                const item = popup.teams[index]
                popup.controller.openPublicDirectory(item.account, item.team)
            }
            onModelChanged: if (popup.teams.length) currentIndex = -1
            displayText: currentIndex < 0 ? qsTr("Choose team") : currentText
        }
        TextField {
            id: search
            Layout.fillWidth: true
            enabled: popup.directory.mode !== 0
            placeholderText: qsTr("Search")
            onTextEdited: popup.directory.search(text)
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: popup.directory.status
            wrapMode: Text.Wrap
            color: MobileTheme.secondaryText
        }
        QuickLongList {
            id: list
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
                        enabled: !popup.directory.busy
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
        RowLayout {
            Layout.fillWidth: true
            Button { text: qsTr("Close"); onClicked: popup.close() }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Retry")
                enabled: popup.directory.mode !== 0 && !popup.directory.busy
                onClicked: popup.directory.retry()
            }
        }
    }
}
