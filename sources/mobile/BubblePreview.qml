// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

ScrollView {
    id: page
    contentWidth: availableWidth
    background: ChatBackground {}
    Column {
        width: page.availableWidth
        spacing: 4
        Label {
            width: parent.width
            padding: 12
            wrapMode: Text.WordWrap
            text: qsTr("Design preview — not connected to a conversation")
        }
        MessageBubble {
            width: parent.width
            outgoing: false
            author: "Alice"
            message: qsTr("**Hello!** How is the Android client coming along?\n[Documentation](https://example.com) and `code`.")
            timestamp: "15:42"
        }
        MessageBubble {
            width: parent.width
            outgoing: true
            message: qsTr("The first message bubbles are ready for review.")
            timestamp: "15:43"
        }
        MessageBubble {
            width: parent.width
            outgoing: false
            author: "Bob"
            message: qsTr("A longer message should wrap naturally without filling the entire screen. Long words should wrap too: abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz.")
            timestamp: "15:44"
        }
        MessageBubble {
            width: parent.width
            outgoing: true
            message: qsTr("Pending message")
            timestamp: "15:45"
            pending: true
        }
    }
}
