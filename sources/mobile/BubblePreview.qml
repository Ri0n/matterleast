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
            outgoing: false
            author: "Alice"
            message: ""
            timestamp: "15:45"
            media: [
                {id: "a", name: "Landscape", width: 800, height: 500, video: false, allowOriginal: true},
                {id: "b", name: "Portrait", width: 300, height: 400, video: false, allowOriginal: true},
                {id: "c", name: "Video", width: 1280, height: 720, video: true, allowOriginal: false},
                {id: "d", name: "Panorama", width: 1200, height: 200, video: false, allowOriginal: true}
            ]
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
