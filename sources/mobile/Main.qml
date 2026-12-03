// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window
    required property var controller
    width: 400
    height: 800
    visible: true
    title: qsTr("MatterLeast")
    property bool showLogin: false
    property bool showPreview: false
    function goBack() {
        if (showPreview)
            showPreview = false
        else if (showLogin)
            showLogin = false
        else
            controller.back()
    }
    function backAvailable() {
        return showPreview || showLogin || controller.accountId.length > 0
    }
    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            ToolButton {
                visible: window.backAvailable()
                text: qsTr("Back")
                enabled: !window.controller.busy
                onClicked: window.goBack()
            }
            Label {
                Layout.fillWidth: true
                font.bold: true
                horizontalAlignment: window.showLogin ? Text.AlignHCenter : Text.AlignLeft
                elide: Text.ElideRight
                text: window.showPreview ? qsTr("Message preview")
                    : window.showLogin ? qsTr("Sign in")
                    : window.controller.channelId.length > 0 ? window.controller.channelTitle
                    : window.controller.accountId.length > 0 ? qsTr("Conversations") : qsTr("Accounts")
            }
            ToolButton {
                visible: !window.backAvailable()
                text: qsTr("Add server")
                onClicked: window.showLogin = true
            }
        }
    }
    Shortcut {
        sequence: "Escape"
        enabled: window.backAvailable() && !window.controller.busy
        onActivated: window.goBack()
    }
    onClosing: function(close) {
        if (window.backAvailable()) {
            close.accepted = false
            if (!window.controller.busy)
                window.goBack()
        }
    }
    Connections {
        target: window.controller
        function onLoginSucceeded() { window.showLogin = false }
    }
    Loader {
        anchors.fill: parent
        sourceComponent: window.showPreview ? previewPage
                       : window.showLogin ? loginPage
                       : window.controller.channelId.length > 0 ? conversationPage
                       : window.controller.accountId.length > 0 ? channelPage
                       : accountsPage
    }

    Component {
        id: accountsPage
        ColumnLayout {
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                model: window.controller.accounts
                clip: true
                delegate: ItemDelegate {
                    required property string accountId
                    required property string displayName
                    required property string server
                    required property string status
                    width: ListView.view.width
                    text: displayName + "\n" + server + " — " + status
                    onClicked: window.controller.selectAccount(accountId)
                }
                Label {
                    anchors.centerIn: parent
                    visible: parent.count === 0
                    text: qsTr("Add a Mattermost server to get started.")
                    wrapMode: Text.WordWrap
                    width: parent.width - 32
                    horizontalAlignment: Text.AlignHCenter
                }
            }
            Button {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Message bubble preview")
                onClicked: window.showPreview = true
            }
        }
    }
    Component {
        id: loginPage
        ScrollView {
            contentWidth: availableWidth
            ColumnLayout {
                width: parent.width
                spacing: 12
                Label { text: qsTr("Server URL"); Layout.leftMargin: 16; Layout.topMargin: 16 }
                TextField {
                    id: serverField
                    Layout.fillWidth: true
                    Layout.margins: 16
                    text: window.controller.server
                    placeholderText: "https://"
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
                                      | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                Label { text: qsTr("Username or email"); Layout.leftMargin: 16 }
                TextField {
                    id: userField
                    Layout.fillWidth: true
                    Layout.margins: 16
                    text: window.controller.loginName
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                                      | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                Label { text: qsTr("Password"); Layout.leftMargin: 16 }
                TextField {
                    id: passwordField
                    Layout.fillWidth: true
                    Layout.margins: 16
                    echoMode: TextInput.Password
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                Button {
                    Layout.alignment: Qt.AlignRight
                    Layout.margins: 16
                    text: qsTr("Sign in")
                    enabled: !window.controller.busy && serverField.text.length > 0
                             && userField.text.length > 0 && passwordField.text.length > 0
                    onClicked: {
                        window.controller.login(serverField.text, userField.text, passwordField.text)
                        passwordField.clear()
                    }
                }
                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: window.controller.busy
                    visible: running
                }
                Label {
                    Layout.fillWidth: true
                    Layout.margins: 16
                    wrapMode: Text.WordWrap
                    text: window.controller.status
                }
            }
        }
    }
    Component {
        id: channelPage
        ColumnLayout {
            Label {
                Layout.fillWidth: true
                Layout.margins: 12
                visible: window.controller.channels.length === 0
                text: qsTr("Waiting for conversations. If needed, sign in again.")
                wrapMode: Text.WordWrap
            }
            Button {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Sign in again")
                visible: window.controller.channels.length === 0
                onClicked: window.showLogin = true
            }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: window.controller.channels
                delegate: ItemDelegate {
                    required property var modelData
                    width: ListView.view.width
                    text: modelData.name + "\n" + modelData.team
                    font.bold: modelData.unread
                    onClicked: window.controller.openChannel(modelData.id)
                }
            }
        }
    }
    Component {
        id: conversationPage
        ColumnLayout {
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Button {
                    visible: window.controller.timeline.canLoadEarlier
                    text: qsTr("Load earlier")
                    onClicked: window.controller.timeline.loadEarlier()
                }
                Item { Layout.fillWidth: true }
                ToolButton {
                    text: qsTr("Refresh")
                    onClicked: window.controller.timeline.retryDemand()
                }
                ToolButton {
                    text: qsTr("Latest")
                    onClicked: window.controller.timeline.jumpToEnd()
                }
            }
            QuickLongList {
                id: history
                Layout.fillWidth: true
                Layout.fillHeight: true
                timeline: window.controller.timeline
                rowDelegate: MessageBubble {
                    id: messageBubble
                    required property string rowKey
                    required property real rowTop
                    required property var rowData
                    width: history.width
                    y: rowTop
                    outgoing: rowData.outgoing
                    message: rowData.message
                    author: rowData.author
                    timestamp: rowData.timestamp + (rowData.edited ? " · " + qsTr("edited") : "")
                    delivery: rowData.delivery
                    failed: rowData.failed
                    onRetryRequested: window.controller.retryPost(rowKey)
                    function reportHeight() {
                        Qt.callLater(function() {
                            if (messageBubble)
                                history.timeline.measure(rowKey, implicitHeight, width)
                        })
                    }
                    onImplicitHeightChanged: reportHeight()
                    onWidthChanged: reportHeight()
                    onRowKeyChanged: reportHeight()
                    Component.onCompleted: reportHeight()
                }
            }
            Label {
                Layout.fillWidth: true
                Layout.margins: 8
                visible: !window.controller.draftSupported || window.controller.status.length > 0
                wrapMode: Text.WordWrap
                text: !window.controller.draftSupported
                    ? qsTr("This draft has attachments or a quote. Edit it on desktop for now.")
                    : window.controller.status
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 8
                ScrollView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.max(48, Math.min(140, editor.implicitHeight))
                    TextArea {
                        id: editor
                        property bool initialized: false
                        property bool editedLocally: false
                        Connections {
                            target: window.controller
                            function onDraftChanged() {
                                if (!editor.initialized || editor.editedLocally)
                                    return
                                editor.initialized = false
                                editor.text = window.controller.draft()
                                editor.initialized = true
                            }
                        }
                        placeholderText: qsTr("Message")
                        wrapMode: TextEdit.Wrap
                        enabled: window.controller.draftSupported
                        Component.onCompleted: {
                            text = window.controller.draft()
                            initialized = true
                        }
                        onTextChanged: {
                            if (initialized) {
                                editedLocally = true
                                window.controller.saveDraft(text)
                            }
                        }
                    }
                }
                Button {
                    text: qsTr("Send")
                    enabled: window.controller.canSend && window.controller.draftSupported
                             && editor.text.trim().length > 0
                    onClicked: {
                        if (window.controller.send(editor.text)) {
                            editor.initialized = false
                            editor.clear()
                            editor.editedLocally = false
                            editor.initialized = true
                        }
                    }
                }
            }
        }
    }
    Component { id: previewPage; BubblePreview {} }
}
