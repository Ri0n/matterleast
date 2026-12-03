// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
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
    property bool catalogReady: false
    property bool showLogin: false
    property bool showPreview: false
    readonly property bool loginVisible: showLogin || (catalogReady && !controller.hasAccounts)
    function goBack() {
        if (showPreview)
            showPreview = false
        else if (showLogin)
            showLogin = false
        else
            controller.back()
    }
    function backAvailable() {
        return showPreview || (loginVisible ? controller.hasAccounts : controller.accountId.length > 0)
    }
    header: ToolBar {
        implicitHeight: Math.max(76, implicitContentHeight + topPadding + bottomPadding)
        leftPadding: 20
        rightPadding: 20
        background: Rectangle { color: MobileTheme.headerBackground }
        contentItem: RowLayout {
            ToolButton {
                visible: window.backAvailable()
                text: qsTr("Back")
                enabled: !window.controller.busy
                onClicked: window.goBack()
            }
            Label {
                Layout.fillWidth: true
                Layout.minimumHeight: 36
                font.pixelSize: 20
                font.bold: true
                verticalAlignment: Text.AlignVCenter
                color: MobileTheme.headerText
                horizontalAlignment: window.loginVisible ? Text.AlignHCenter : Text.AlignLeft
                elide: Text.ElideRight
                text: window.showPreview ? qsTr("Message preview")
                    : window.loginVisible ? (window.controller.hasAccounts ? qsTr("Sign in") : qsTr("MatterLeast"))
                    : !window.catalogReady ? qsTr("MatterLeast")
                    : window.controller.channelId.length > 0 ? window.controller.channelTitle
                    : window.controller.accountId.length > 0 ? qsTr("Conversations") : qsTr("Accounts")
            }
            ToolButton {
                visible: window.catalogReady && !window.loginVisible && !window.backAvailable()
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
        if (window.controller.busy) {
            close.accepted = false
        } else if (window.backAvailable()) {
            close.accepted = false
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
        sourceComponent: !window.catalogReady ? null
                       : window.showPreview ? previewPage
                       : window.loginVisible ? loginPage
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
            }
        }
    }
    Component {
        id: loginPage
        // One-way geometry: the viewport fixes the column width, and the
        // children determine its height. No layout negotiation on text edits.
        ScrollView {
            id: loginScroll
            contentWidth: availableWidth
            contentHeight: loginForm.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            Column {
                id: loginForm
                width: loginScroll.availableWidth
                padding: 20
                spacing: 14
                Label {
                    visible: !window.controller.hasAccounts
                    width: serverField.width
                    text: qsTr("Connect to your Mattermost server")
                    font.pixelSize: 26
                    font.bold: true
                    wrapMode: Text.WordWrap
                }
                Label {
                    text: qsTr("Server URL")
                    font.pixelSize: 16
                }
                TextField {
                    id: serverField
                    objectName: "loginServerField"
                    width: loginForm.width - 2 * loginForm.padding
                    height: 52
                    font.pixelSize: 17
                    Component.onCompleted: text = window.controller.server
                    placeholderText: "https://"
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
                                      | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                Label {
                    text: qsTr("Username or email")
                    font.pixelSize: 16
                }
                TextField {
                    id: userField
                    objectName: "loginUserField"
                    width: serverField.width
                    height: 52
                    font.pixelSize: 17
                    Component.onCompleted: text = window.controller.loginName
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                                      | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                Label {
                    text: qsTr("Password")
                    font.pixelSize: 16
                }
                PasswordField {
                    id: passwordField
                    width: serverField.width
                    height: 52
                    font.pixelSize: 17
                    enabled: !window.controller.busy
                }
                Button {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(220, serverField.width)
                    height: 48
                    font.pixelSize: 17
                    text: qsTr("Sign in")
                    enabled: !window.controller.busy && serverField.length > 0
                             && userField.length > 0 && passwordField.length > 0
                    onClicked: {
                        // Keep the form mounted until the login callback completes.
                        window.showLogin = true
                        const password = passwordField.text
                        passwordField.clear()
                        window.controller.login(serverField.text, userField.text, password)
                    }
                }
                BusyIndicator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    running: window.controller.busy
                    visible: running
                }
                Label {
                    width: serverField.width
                    visible: text.length > 0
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
                    required property var channelType
                    readonly property bool section: kind === 1 || kind === 2
                    readonly property bool favorite: kind === 2 && categoryType === "favorites"
                    readonly property string symbol: {
                        if (section)
                            return favorite ? "favorite" : ""
                        if (kind === 5) {
                            switch (destination) {
                            case 1: return "member"
                            case 2: return "saved"
                            case 3: return "drafts"
                            case 4: return "mentions"
                            }
                        }
                        if (kind === 4)
                            return "thread"
                        switch (channelType) {
                        case 1:
                        case 4: return "group"
                        case 2: return "private"
                        case 3: return "member"
                        default: return ""
                        }
                    }
                    implicitWidth: tree.width
                    implicitHeight: section ? (kind === 1 ? 56 : 52) : 48
                    // Model roles belong to an Item, not to the control:
                    // AbstractButton has its own FINAL display property.
                    ItemDelegate {
                        anchors.fill: parent
                        leftPadding: entry.section ? 16 : 20
                        rightPadding: 16
                        enabled: entry.kind !== 5 || entry.destination === 1
                        background: Rectangle {
                            anchors.fill: parent
                            anchors.topMargin: entry.section ? 6 : 0
                            color: parent.down ? MobileTheme.divider
                                 : entry.section ? MobileTheme.surface : "transparent"
                            radius: entry.section ? 6 : 0
                        }
                        contentItem: RowLayout {
                            spacing: 12
                            Item {
                                visible: !entry.section || entry.favorite
                                Layout.preferredWidth: entry.section ? 24 : 32
                                Layout.minimumWidth: Layout.preferredWidth
                                Layout.preferredHeight: Layout.preferredWidth
                                Rectangle {
                                    anchors.fill: parent
                                    visible: !!entry.userId && !entry.section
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
                                        sourceSize: Qt.size(96, 96)
                                        source: entry.userId && entry.visible
                                            ? window.controller.avatarSource(String(entry.userId), "",
                                                                            window.controller.avatarRevision) : ""
                                    }
                                }
                                Image {
                                    anchors.centerIn: parent
                                    width: entry.section ? 20 : 24
                                    height: width
                                    sourceSize: Qt.size(72, 72)
                                    visible: !entry.userId && entry.symbol.length > 0
                                    source: visible ? "image://sidebar-icons/" + entry.symbol + "/"
                                                     + String(entry.favorite ? MobileTheme.senderText
                                                                             : MobileTheme.secondaryText).substring(1)
                                                    : ""
                                }
                                Rectangle {
                                    visible: !!entry.userId && !entry.section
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
                                Layout.minimumWidth: 0
                                font.pixelSize: entry.kind === 2 ? 15 : 16
                                text: String(entry.display || "")
                                elide: Text.ElideRight
                                font.bold: entry.section || !!entry.unread
                                color: !enabled || entry.muted ? MobileTheme.secondaryText : MobileTheme.primaryText
                            }
                            Rectangle {
                                visible: !!entry.mentioned
                                Layout.preferredWidth: 9
                                Layout.preferredHeight: 9
                                radius: 4.5
                                color: MobileTheme.senderText
                            }
                            Image {
                                visible: entry.section && entry.hasChildren
                                Layout.preferredWidth: 20
                                Layout.preferredHeight: 20
                                source: Qt.resolvedUrl("icons/chevron-right.svg")
                                sourceSize: Qt.size(60, 60)
                                rotation: entry.expanded ? 90 : 0
                                Behavior on rotation { NumberAnimation { duration: 120 } }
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
