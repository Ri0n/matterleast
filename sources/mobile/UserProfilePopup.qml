// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "userProfilePopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.submitting)
                return
            if (popup.choosingEmoji) {
                popup.choosingEmoji = false
            } else if (popup.editingStatus) {
                popup.editingStatus = false
                popup.historyRequest = ""
                popup.error = ""
            } else {
                popup.close()
            }
        }
    }
    required property var controller
    property string account: ""
    property string user: ""
    property string request: ""
    property int serial: 0
    property bool submitting: false
    property string error: ""
    property bool editingStatus: false
    property bool choosingEmoji: false
    property string statusEmoji: ""
    property string statusExpiry: ""
    property string originalExpiry: ""
    property string action: ""
    property string historyRequest: ""
    property var recentStatuses: []
    readonly property var profileModel: controller.profileModel
    readonly property var filteredSuggestions: profileModel.customStatusSuggestions(recentStatuses)
    readonly property var durations: [
        {value: "", label: qsTr("Don't clear")},
        {value: "thirty_minutes", label: qsTr("30 minutes")},
        {value: "one_hour", label: qsTr("1 hour")},
        {value: "four_hours", label: qsTr("4 hours")},
        {value: "today", label: qsTr("Today")},
        {value: "this_week", label: qsTr("This week")},
        {value: "date_and_time", label: qsTr("Date and time")}
    ]
    readonly property var profile: profileModel.details
    readonly property bool hasCustomStatus: !!profile.emoji || !!profile.statusText
    readonly property bool canEditStatus: !!profile.own && !!profile.online && !submitting
    onCanEditStatusChanged: if (!canEditStatus) presenceMenu.close()
    onProfileChanged: {
        if (submitting && !profile.online) {
            submitting = false
            error = qsTr("Server is disconnected.")
        }
    }
    function showProfile(owner, id) {
        if (!owner || !id || !controller.openUserProfile(owner, id))
            return
        account = owner
        user = id
        usernameCopied = false
        copyFeedback.stop()
        profileScroll.contentItem.contentY = 0
        request = ""
        submitting = false
        editingStatus = false
        choosingEmoji = false
        error = ""
        open()
    }
    onAboutToHide: {
        presenceMenu.close()
        profileModel.clear()
        request = ""
        historyRequest = ""
    }
    onClosed: {
        historyRequest = ""
        recentStatuses = []
        account = ""
        user = ""
        request = ""
        submitting = false
        editingStatus = false
        choosingEmoji = false
    }
    Connections {
        target: popup.controller
        function onAccountChanged() {
            if (popup.visible)
                popup.close()
        }
    }
    Connections {
        target: popup.profileModel
        function onActionFinished(account, user, request, success, error) {
            if (!popup.visible || popup.account !== account || popup.user !== user || popup.request !== request)
                return
            popup.submitting = false
            popup.error = success ? "" : error
            if (success && popup.action === "conversation") {
                popup.close()
            } else if (success && popup.action === "removeRecent") {
                popup.loadRecent()
            } else if (success && popup.action === "status") {
                popup.editingStatus = false
                popup.choosingEmoji = false
                popup.historyRequest = ""
            }
        }
        function onRecentStatusesReceived(account, user, request, rows) {
            if (popup.visible && popup.editingStatus && popup.account === account
                && popup.user === user && popup.historyRequest === request)
                popup.recentStatuses = rows
        }
    }
    function setAvailability(value) {
        if (!profile.own || !profile.online || submitting)
            return
        error = ""
        submitting = true
        action = "presence"
        request = String(++serial)
        profileModel.setAvailability(request, value)
    }
    function loadRecent() {
        historyRequest = String(++serial)
        profileModel.requestRecentStatuses(historyRequest)
    }
    function applyStatus(row) {
        statusEmoji = String(row.emoji || "")
        statusField.text = String(row.text || "")
        const expiry = new Date(String(row.expiry || ""))
        const validExpiry = !isNaN(expiry.getTime()) && expiry.getTime() > Date.now()
        originalExpiry = validExpiry ? String(row.expiry) : ""
        statusExpiry = validExpiry ? Qt.formatDateTime(expiry, "yyyy-MM-dd HH:mm") : ""
        dateField.text = statusExpiry
        const selected = durations.findIndex(item => item.value === row.duration)
        durationBox.currentIndex = selected >= 0 ? selected : 0
    }
    function editStatus() {
        if (!canEditStatus || editingStatus)
            return
        applyStatus({emoji: profile.emoji, text: profile.statusText, duration: profile.duration, expiry: profile.expiry})
        error = ""
        recentStatuses = []
        editingStatus = true
        loadRecent()
    }
    function saveStatus(clear) {
        if (!profile.own || !profile.online || submitting)
            return
        error = ""
        const empty = clear || (!statusEmoji.trim().length && !statusField.text.trim().length)
        const duration = clear || empty ? "" : durations[Math.max(0, durationBox.currentIndex)].value
        const expiry = duration !== "date_and_time" ? ""
            : originalExpiry.length && dateField.text.trim() === statusExpiry ? originalExpiry
            : profileModel.profileExpiry(dateField.text.trim())
        if (duration === "date_and_time" && !expiry.length) {
            error = qsTr("Enter a future local date and time (YYYY-MM-DD HH:mm).")
            return
        }
        action = "status"
        submitting = true
        request = String(++serial)
        profileModel.setCustomStatus(request, clear ? "" : statusEmoji,
            clear ? "" : statusField.text, duration, expiry)
    }
    function removeRecent(row) {
        if (submitting || !profile.online)
            return
        action = "removeRecent"
        error = ""
        submitting = true
        request = String(++serial)
        profileModel.removeRecentStatus(request, row)
    }
    function openConversation() {
        if (submitting || !profile.canOpenConversation)
            return
        action = "conversation"
        error = ""
        submitting = true
        request = String(++serial)
        profileModel.requestConversation(request)
    }
    readonly property bool narrow: parent && parent.width < 600
    readonly property color presenceColor: profile.presence === "online" ? "#57c987"
        : profile.presence === "away" ? "#dfb55b"
        : profile.presence === "dnd" ? "#dc6b70" : "#8497a3"
    readonly property string presenceLabel: profile.presence === "online" ? qsTr("Online")
        : profile.presence === "away" ? qsTr("Away")
        : profile.presence === "dnd" ? qsTr("Do not disturb")
        : profile.presence === "offline" ? qsTr("Offline") : qsTr("Unknown availability")
    property int clockRevision: 0
    property bool usernameCopied: false
    readonly property string localTime: {
        const revision = profileModel.revision
        const minute = clockRevision
        return profileModel.localTime()
    }
    Timer {
        interval: 15000
        repeat: true
        running: popup.visible
        onTriggered: ++popup.clockRevision
    }
    Timer {
        id: copyFeedback
        interval: 1600
        onTriggered: popup.usernameCopied = false
    }
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? (narrow ? parent.height - height - 8 : Math.round((parent.height - height) / 2)) : 0
    width: parent ? Math.min(480, parent.width - 16) : 0
    height: parent ? Math.min(parent.height - 16, shell.implicitHeight + 2 * padding) : 0
    padding: 16
    modal: true
    focus: true
    closePolicy: submitting ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    background: Rectangle {
        radius: 20
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ColumnLayout {
        id: shell
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: String(popup.controller.serverDetails(popup.account).alias || "")
                color: MobileTheme.secondaryText
                font.pixelSize: 12
                textFormat: Text.PlainText
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignRight
            }
            ToolButton {
                Layout.preferredWidth: 44
                Layout.preferredHeight: 44
                text: "×"
                font.pixelSize: 26
                Accessible.name: qsTr("Close profile")
                enabled: !popup.submitting
                onClicked: popup.close()
                background: Rectangle {
                    radius: 22
                    color: parent.down ? MobileTheme.divider : MobileTheme.surface
                    border.color: MobileTheme.divider
                }
            }
        }
        ScrollView {
            id: profileScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: profileContent.implicitHeight
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth
            contentHeight: profileContent.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: profileContent
                width: profileScroll.availableWidth
                spacing: 14
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 14
                    Rectangle {
                        Layout.preferredWidth: 88
                        Layout.preferredHeight: 88
                        Layout.alignment: Qt.AlignTop
                        radius: 44
                        color: MobileTheme.avatarPlaceholder
                        Text {
                            anchors.centerIn: parent
                            visible: picture.status !== Image.Ready
                            text: String(popup.profile.name || "?").charAt(0).toUpperCase()
                            font.pixelSize: 32
                            color: MobileTheme.primaryText
                        }
                        Image {
                            id: picture
                            anchors.fill: parent
                            source: popup.visible ? popup.controller.accountAvatarSource(popup.account, popup.user,
                                popup.controller.avatarRevision) : ""
                            sourceSize: Qt.size(176, 176)
                            fillMode: Image.PreserveAspectFit
                        }
                        Rectangle {
                            visible: !!popup.profile.presence
                            width: 21
                            height: 21
                            radius: width / 2
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            border.width: 3
                            border.color: MobileTheme.surface
                            color: popup.presenceColor
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 4
                        Label {
                            Layout.fillWidth: true
                            text: String(popup.profile.name || popup.user)
                            textFormat: Text.PlainText
                            color: MobileTheme.primaryText
                            font.pixelSize: 22
                            font.bold: true
                            wrapMode: Text.Wrap
                        }
                        RowLayout {
                            id: usernameRow
                            objectName: "profileUsernameRow"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            visible: !!popup.profile.username
                            spacing: 4
                            Label {
                                objectName: "profileUsernameLabel"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: implicitWidth
                                Layout.maximumWidth: implicitWidth
                                text: "@" + String(popup.profile.username || "")
                                textFormat: Text.PlainText
                                color: MobileTheme.secondaryText
                                font.pixelSize: 15
                                elide: Text.ElideRight
                            }
                            ToolButton {
                                id: copyUsername
                                objectName: "profileCopyUsername"
                                Layout.minimumWidth: 44
                                Layout.preferredWidth: 44
                                Layout.maximumWidth: 44
                                Layout.preferredHeight: 44
                                icon.source: popup.usernameCopied
                                    ? "qrc:/sidebar-icons/text-check.svg" : "qrc:/sidebar-icons/copy.svg"
                                icon.color: MobileTheme.secondaryText
                                Accessible.name: popup.usernameCopied ? qsTr("Copied") : qsTr("Copy username")
                                onClicked: {
                                    popup.usernameCopied = popup.controller.copyProfileUsername(popup.account, popup.user)
                                    if (popup.usernameCopied) copyFeedback.restart()
                                }
                            }
                            Item {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: 0
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            visible: !!popup.profile.id
                            Button {
                                id: presenceButton
                                objectName: "profilePresenceButton"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: implicitWidth
                                Layout.maximumWidth: implicitWidth
                                Layout.preferredHeight: popup.profile.own ? 44 : implicitHeight
                                enabled: popup.canEditStatus && !popup.editingStatus
                                text: popup.presenceLabel
                                Accessible.name: popup.profile.own ? qsTr("Change availability") + ": " + text : text
                                leftPadding: 10
                                rightPadding: 10
                                topPadding: 5
                                bottomPadding: 5
                                contentItem: RowLayout {
                                    spacing: 6
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: presenceButton.text
                                        color: MobileTheme.primaryText
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    Image {
                                        visible: !!popup.profile.own
                                        Layout.preferredWidth: 14
                                        Layout.preferredHeight: 14
                                        source: Qt.resolvedUrl("icons/down.svg")
                                    }
                                }
                                background: Rectangle {
                                    radius: height / 2
                                    color: presenceButton.down ? MobileTheme.divider
                                        : Qt.tint(MobileTheme.surface, Qt.rgba(popup.presenceColor.r,
                                            popup.presenceColor.g, popup.presenceColor.b, 0.13))
                                }
                                onClicked: if (popup.canEditStatus && !popup.editingStatus) presenceMenu.open()
                                Menu {
                                    id: presenceMenu
                                    objectName: "profilePresenceMenu"
                                    property BackLayer backLayer: BackLayer { surface: presenceMenu }
                                    popupType: Popup.Item
                                    width: Math.min(240, popup.width - 2 * popup.padding)
                                    y: presenceButton.height + 4
                                    margins: 8
                                    padding: 6
                                    background: Rectangle {
                                        radius: 12
                                        color: MobileTheme.surface
                                        border.color: MobileTheme.divider
                                    }
                                    MenuItem {
                                        text: qsTr("Online")
                                        icon.source: popup.profile.presence === "online" ? Qt.resolvedUrl("icons/check.svg") : ""
                                        icon.color: MobileTheme.accent
                                        onTriggered: popup.setAvailability("online")
                                    }
                                    MenuItem {
                                        text: qsTr("Away")
                                        icon.source: popup.profile.presence === "away" ? Qt.resolvedUrl("icons/check.svg") : ""
                                        icon.color: MobileTheme.accent
                                        onTriggered: popup.setAvailability("away")
                                    }
                                    MenuItem {
                                        text: qsTr("Do not disturb")
                                        icon.source: popup.profile.presence === "dnd" ? Qt.resolvedUrl("icons/check.svg") : ""
                                        icon.color: MobileTheme.accent
                                        onTriggered: popup.setAvailability("dnd")
                                    }
                                    MenuItem {
                                        text: qsTr("Offline")
                                        icon.source: popup.profile.presence === "offline" ? Qt.resolvedUrl("icons/check.svg") : ""
                                        icon.color: MobileTheme.accent
                                        onTriggered: popup.setAvailability("offline")
                                    }
                                }
                            }
                            Item {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: 0
                            }
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    visible: !popup.profile.id
                    text: qsTr("Profile is not available yet.")
                    wrapMode: Text.Wrap
                }
                Rectangle {
                    objectName: "profileCustomStatusRow"
                    Layout.fillWidth: true
                    visible: !popup.editingStatus && (popup.hasCustomStatus || !!popup.profile.own)
                    implicitHeight: statusRow.implicitHeight + 8
                    radius: 12
                    color: Qt.tint(MobileTheme.surface, Qt.rgba(MobileTheme.accent.r,
                        MobileTheme.accent.g, MobileTheme.accent.b, 0.10))
                    RowLayout {
                        id: statusRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 8
                        anchors.rightMargin: 4
                        spacing: 4
                        ItemDelegate {
                            objectName: "profileEditCustomStatus"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.minimumHeight: 44
                            enabled: popup.canEditStatus
                            Accessible.name: popup.hasCustomStatus ? qsTr("Edit custom status") : qsTr("Set a status")
                            padding: 4
                            background: Rectangle {
                                radius: 8
                                color: parent.down ? MobileTheme.divider : "transparent"
                            }
                            contentItem: RowLayout {
                                spacing: 8
                                EmojiGlyph {
                                    visible: !!popup.profile.emoji
                                    presentation: visible ? popup.controller.emojiPresentation(String(popup.profile.emoji),
                                        popup.controller.emojiRevision) : ({})
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    visible: !!popup.profile.statusText || !popup.hasCustomStatus
                                    text: popup.hasCustomStatus ? String(popup.profile.statusText || "") : qsTr("Set a status")
                                    textFormat: Text.PlainText
                                    color: popup.hasCustomStatus ? MobileTheme.primaryText : MobileTheme.secondaryText
                                    wrapMode: Text.Wrap
                                }
                            }
                            onClicked: popup.editStatus()
                        }
                        ToolButton {
                            objectName: "profileClearCustomStatus"
                            visible: !!popup.profile.own && popup.hasCustomStatus
                            enabled: popup.canEditStatus
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            text: "×"
                            font.pixelSize: 22
                            Accessible.name: qsTr("Clear custom status")
                            onClicked: {
                                if (popup.canEditStatus && popup.hasCustomStatus)
                                    popup.saveStatus(true)
                            }
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: popup.editingStatus && !popup.choosingEmoji
                    enabled: !!popup.profile.online && !popup.submitting
                    RowLayout {
                        Layout.fillWidth: true
                        ToolButton {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            Accessible.name: qsTr("Choose emoji")
                            contentItem: EmojiGlyph {
                                presentation: popup.controller.emojiPresentation(popup.statusEmoji || "slightly_smiling_face",
                                    popup.controller.emojiRevision)
                            }
                            onClicked: popup.choosingEmoji = true
                        }
                        TextField {
                            id: statusField
                            objectName: "profileStatusField"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            maximumLength: 100
                            placeholderText: qsTr("Set a status")
                        }
                        ToolButton {
                            visible: popup.statusEmoji.length > 0
                            text: "×"
                            Accessible.name: qsTr("Remove emoji")
                            onClicked: popup.statusEmoji = ""
                        }
                    }
                    BackComboBox {
                        id: durationBox
                        Layout.fillWidth: true
                        textRole: "label"
                        model: popup.durations
                    }
                    TextField {
                        id: dateField
                        Layout.fillWidth: true
                        visible: durationBox.currentIndex === popup.durations.length - 1
                        placeholderText: qsTr("YYYY-MM-DD HH:mm (local)")
                        inputMethodHints: Qt.ImhNoPredictiveText
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: popup.recentStatuses.length > 0
                        text: qsTr("Recent")
                        font.bold: true
                    }
                    Repeater {
                        model: popup.recentStatuses
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            ItemDelegate {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                contentItem: RowLayout {
                                    EmojiGlyph {
                                        presentation: popup.controller.emojiPresentation(String(modelData.emoji || ""),
                                            popup.controller.emojiRevision)
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: String(modelData.text || "")
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                    }
                                }
                                onClicked: popup.applyStatus(modelData)
                            }
                            ToolButton {
                                icon.source: "qrc:/sidebar-icons/trash.svg"
                                icon.color: MobileTheme.secondaryText
                                Accessible.name: qsTr("Remove recent status")
                                onClicked: popup.removeRecent(modelData)
                            }
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: popup.filteredSuggestions.length > 0
                        text: qsTr("Suggestions")
                        font.bold: true
                    }
                    Repeater {
                        model: popup.filteredSuggestions
                        ItemDelegate {
                            required property var modelData
                            Layout.fillWidth: true
                            contentItem: RowLayout {
                                EmojiGlyph {
                                    presentation: popup.controller.emojiPresentation(String(modelData.emoji || ""),
                                        popup.controller.emojiRevision)
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: String(modelData.text || "")
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                }
                            }
                            onClicked: popup.applyStatus(modelData)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Button {
                            Layout.fillWidth: true
                            text: qsTr("Cancel")
                            onClicked: {
                                popup.editingStatus = false
                                popup.historyRequest = ""
                            }
                        }
                        Button {
                            Layout.fillWidth: true
                            text: qsTr("Save")
                            onClicked: popup.saveStatus(false)
                        }
                    }
                }
                MobileEmojiPicker {
                    Layout.fillWidth: true
                    controller: popup.controller
                    visible: popup.editingStatus && popup.choosingEmoji
                    active: popup.visible && visible
                    onPicked: function(name) {
                        popup.statusEmoji = name
                        popup.choosingEmoji = false
                    }
                    onCancelled: popup.choosingEmoji = false
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: MobileTheme.divider
                    visible: !!popup.profile.id
                }
                Repeater {
                    model: [
                        {label: qsTr("Nickname"), value: popup.profile.nickname || ""},
                        {label: qsTr("Position"), value: popup.profile.position || ""},
                        {label: qsTr("Email"), value: popup.profile.email || ""}
                    ].filter(row => row.value).concat(popup.profile.attributes || []).concat(
                        popup.localTime ? [{label: qsTr("Local time"), value: popup.localTime}] : [])
                    ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 3
                        Label {
                            Layout.fillWidth: true
                            text: String(modelData.label || "")
                            textFormat: Text.PlainText
                            color: MobileTheme.secondaryText
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                        Label {
                            Layout.fillWidth: true
                            text: String(modelData.value || "—")
                            textFormat: Text.PlainText
                            color: MobileTheme.primaryText
                            font.pixelSize: 15
                            wrapMode: Text.Wrap
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 1
                            Layout.topMargin: 7
                            color: MobileTheme.divider
                        }
                    }
                }
            }
        }
        BusyIndicator {
            Layout.alignment: Qt.AlignHCenter
            running: popup.submitting
            visible: running
        }
        Label {
            Layout.fillWidth: true
            visible: popup.error.length > 0
            text: popup.error
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        Button {
            objectName: "profileMessageButton"
            Layout.fillWidth: true
            Layout.preferredHeight: 48
            visible: !!popup.profile.id && !popup.editingStatus
            enabled: !!popup.profile.canOpenConversation && !popup.submitting
            text: popup.profile.own ? qsTr("Personal") : qsTr("Message")
            font.bold: true
            icon.source: "qrc:/sidebar-icons/message-balloon.svg"
            icon.color: MobileTheme.accentText
            palette.buttonText: MobileTheme.accentText
            background: Rectangle {
                radius: 12
                color: parent.enabled ? (parent.down ? Qt.darker(MobileTheme.accent, 1.2) : MobileTheme.accent)
                    : MobileTheme.divider
            }
            onClicked: popup.openConversation()
        }
    }
}
