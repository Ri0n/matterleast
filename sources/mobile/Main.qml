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
    color: MobileTheme.windowBackground
    palette.window: MobileTheme.windowBackground
    palette.windowText: MobileTheme.primaryText
    palette.base: MobileTheme.surface
    palette.alternateBase: MobileTheme.incomingBubble
    palette.text: MobileTheme.primaryText
    palette.button: MobileTheme.surface
    palette.buttonText: MobileTheme.primaryText
    palette.highlight: MobileTheme.accent
    palette.highlightedText: MobileTheme.primaryText
    palette.placeholderText: MobileTheme.secondaryText
    palette.mid: MobileTheme.divider
    palette.dark: MobileTheme.divider
    palette.link: MobileTheme.senderText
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
        implicitHeight: 56
        background: Rectangle { color: MobileTheme.headerBackground }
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
                color: MobileTheme.headerText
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
        objectName: "mobilePageLoader"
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
            id: loginScroll
            contentWidth: availableWidth
            contentHeight: loginForm.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: loginForm
                width: loginScroll.availableWidth
                spacing: 12
                Label { text: qsTr("Server URL"); Layout.leftMargin: 16; Layout.topMargin: 16 }
                TextField {
                    id: serverField
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 0
                    Layout.preferredHeight: 48
                    Layout.margins: 16
                    Component.onCompleted: text = window.controller.server
                    placeholderText: "https://"
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
                    enabled: !window.controller.busy
                }
                Label { text: qsTr("Username or email"); Layout.leftMargin: 16 }
                TextField {
                    id: userField
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 0
                    Layout.preferredHeight: 48
                    Layout.margins: 16
                    Component.onCompleted: text = window.controller.loginName
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                    enabled: !window.controller.busy
                }
                Label { text: qsTr("Password"); Layout.leftMargin: 16 }
                PasswordField {
                    id: passwordField
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 0
                    Layout.preferredHeight: 48
                    Layout.margins: 16
                    enabled: !window.controller.busy
                }
                Button {
                    Layout.alignment: Qt.AlignRight
                    Layout.margins: 16
                    text: qsTr("Sign in")
                    enabled: !window.controller.busy && serverField.length > 0
                             && userField.length > 0 && passwordField.length > 0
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
                visible: window.controller.sidebarEmpty
                text: qsTr("Waiting for conversations. If needed, sign in again.")
                wrapMode: Text.WordWrap
            }
            Button {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Sign in again")
                visible: window.controller.sidebarEmpty
                onClicked: window.showLogin = true
            }
            Label {
                Layout.fillWidth: true
                Layout.margins: 8
                visible: text.length > 0
                text: window.controller.status
                wrapMode: Text.WordWrap
            }
            TextField {
                id: conversationSearch
                Layout.fillWidth: true
                Layout.margins: 6
                placeholderText: qsTr("Search conversations")
                inputMethodHints: Qt.ImhNoPredictiveText
                onTextEdited: window.controller.setConversationSearch(text)
                Component.onDestruction: window.controller.setConversationSearch("")
            }
            TreeView {
                id: tree
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: window.controller.sidebar
                columnWidthProvider: function(column) { return width }
                property var initializedTeams: ({})
                delegate: Item {
                    id: entry
                    required property int row
                    required property int depth
                    required property bool expanded
                    required property bool hasChildren
                    required property var display
                    required property int kind
                    required property var destination
                    required property var categoryCollapsed
                    required property var teamId
                    required property var unread
                    required property var mentioned
                    required property var muted
                    required property var userId
                    required property var presence
                    required property var categoryType
                    implicitWidth: tree.width
                    implicitHeight: kind === 1 || kind === 2 ? 42 : 46
                    // Model roles belong to an Item, not to the control:
                    // AbstractButton has its own FINAL display property.
                    ItemDelegate {
                        anchors.fill: parent
                        leftPadding: 8 + entry.depth * 14
                        rightPadding: 8
                        enabled: entry.kind !== 5 || entry.destination === 1
                        contentItem: RowLayout {
                            spacing: 8
                            Label {
                                visible: entry.kind === 1 || entry.kind === 2
                                text: entry.expanded ? "▾" : "▸"
                                color: MobileTheme.secondaryText
                            }
                            Label {
                                visible: entry.kind === 2 && entry.categoryType === "favorites"
                                text: "♥"
                                color: MobileTheme.senderText
                            }
                            Item {
                                visible: !!entry.userId
                                Layout.preferredWidth: 30
                                Layout.preferredHeight: 30
                                Rectangle {
                                    anchors.fill: parent
                                    radius: width / 2
                                    color: MobileTheme.avatarPlaceholder
                                    Text {
                                        anchors.centerIn: parent
                                        text: String(entry.display || "?").charAt(0).toUpperCase()
                                        color: MobileTheme.primaryText
                                        visible: sidebarAvatar.status !== Image.Ready
                                    }
                                    Image {
                                        id: sidebarAvatar
                                        anchors.fill: parent
                                        asynchronous: false
                                        sourceSize: Qt.size(64, 64)
                                        source: entry.userId && entry.visible
                                            ? window.controller.avatarSource(String(entry.userId), "",
                                                                            window.controller.avatarRevision) : ""
                                    }
                                }
                                Rectangle {
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    width: 10
                                    height: 10
                                    radius: 5
                                    border.width: 1.5
                                    border.color: MobileTheme.windowBackground
                                    color: entry.presence === "online" ? "#57c987"
                                         : entry.presence === "away" ? "#dfb55b"
                                         : entry.presence === "dnd" ? "#dc6b70" : "#8497a3"
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: String(entry.display || "")
                                elide: Text.ElideRight
                                font.bold: entry.kind === 1 || entry.kind === 2 || !!entry.unread
                                color: entry.muted ? MobileTheme.secondaryText : MobileTheme.primaryText
                            }
                            Rectangle {
                                visible: !!entry.mentioned
                                width: 9
                                height: 9
                                radius: 4.5
                                color: MobileTheme.senderText
                            }
                        }
                        onClicked: {
                            if (entry.kind === 1 || entry.kind === 2) {
                                const next = !entry.expanded
                                if (entry.kind === 2 && !conversationSearch.text.trim().length)
                                    window.controller.setCategoryCollapsed(tree.index(entry.row, 0), !next)
                                if (next)
                                    tree.expand(entry.row)
                                else
                                    tree.collapse(entry.row)
                            } else {
                                window.controller.activateSidebar(tree.index(entry.row, 0))
                            }
                        }
                    }
                    function synchronizeBranch() {
                        if (!hasChildren)
                            return
                        if (kind === 1) {
                            if (!tree.initializedTeams[teamId]) {
                                tree.initializedTeams[teamId] = true
                                tree.expand(row)
                            }
                        } else if (kind === 2) {
                            const shouldExpand = conversationSearch.text.trim().length > 0
                                                 || !categoryCollapsed
                            if (shouldExpand !== expanded) {
                                if (shouldExpand)
                                    tree.expand(row)
                                else
                                    tree.collapse(row)
                            }
                        }
                    }
                    onHasChildrenChanged: Qt.callLater(synchronizeBranch)
                    onCategoryCollapsedChanged: Qt.callLater(synchronizeBranch)
                    Component.onCompleted: Qt.callLater(synchronizeBranch)
                    TableView.onReused: Qt.callLater(synchronizeBranch)
                    Connections {
                        target: conversationSearch
                        function onTextChanged() { Qt.callLater(entry.synchronizeBranch) }
                    }
                }
                ScrollBar.vertical: ScrollBar {}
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
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                ChatBackground { anchors.fill: parent }
                QuickLongList {
                    id: history
                    anchors.fill: parent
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
                        avatarSource: window.controller.avatarSource(rowData.authorId, rowData.avatarDigest,
                                                                     window.controller.avatarRevision)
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
                    palette.button: MobileTheme.outgoingBubble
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
