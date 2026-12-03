// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window
    required property var accounts
    width: 400
    height: 800
    visible: true
    title: qsTr("MatterLeast")
    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            ToolButton {
                visible: pages.depth > 1
                text: qsTr("Back")
                onClicked: pages.pop()
            }
            Label {
                text: pages.depth > 1 ? qsTr("Message preview") : qsTr("Accounts")
                font.bold: true
                Layout.fillWidth: true
            }
            ToolButton {
                visible: pages.depth === 1
                text: qsTr("Preview")
                onClicked: pages.push(preview)
            }
        }
    }
    StackView {
        id: pages
        anchors.fill: parent
        initialItem: accountsPage
    }
    Shortcut {
        sequence: "Escape"
        enabled: pages.depth > 1
        onActivated: pages.pop()
    }
    onClosing: function(close) {
        if (pages.depth > 1) {
            close.accepted = false
            pages.pop()
        }
    }
    Component {
        id: accountsPage
        ListView {
            model: window.accounts
            clip: true
            delegate: ItemDelegate {
                required property string displayName
                required property string server
                required property string status
                width: ListView.view.width
                enabled: false
                text: displayName + "\n" + server + " — " + status
            }
            Label {
                anchors.centerIn: parent
                width: Math.max(0, parent.width - 48)
                visible: parent.count === 0
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("Account setup will be added in the next milestone. Use Preview to inspect message bubbles.")
            }
        }
    }
    Component {
        id: preview
        BubblePreview {}
    }
}
