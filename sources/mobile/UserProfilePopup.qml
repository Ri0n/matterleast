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
        request = ""
        submitting = false
        editingStatus = false
        choosingEmoji = false
        error = ""
        open()
    }
    onAboutToHide: {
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
        const empty = !statusEmoji.trim().length && !statusField.text.trim().length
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
    anchors.centerIn: parent
    width: Math.min(360, parent.width - 24)
    height: Math.min(parent.height - 24, profileContent.implicitHeight + 24)
    padding: 12
    modal: true
    focus: true
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ScrollView {
        contentWidth: availableWidth
        ColumnLayout {
            id: profileContent
            width: parent.width
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: qsTr("Profile")
                font.pixelSize: 20
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                text: String(popup.controller.serverDetails(popup.account).alias || "")
                color: MobileTheme.secondaryText
                textFormat: Text.PlainText
                elide: Text.ElideRight
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Rectangle {
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 64
                    radius: 32
                    color: MobileTheme.avatarPlaceholder
                    Text {
                        anchors.centerIn: parent
                        visible: picture.status !== Image.Ready
                        text: String(popup.profile.name || "?").charAt(0).toUpperCase()
                        font.pixelSize: 24
                        color: MobileTheme.primaryText
                    }
                    Image {
                        id: picture
                        anchors.fill: parent
                        source: popup.visible ? popup.controller.accountAvatarSource(popup.account, popup.user,
                            popup.controller.avatarRevision) : ""
                        sourceSize: Qt.size(144, 144)
                        fillMode: Image.PreserveAspectFit
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: String(popup.profile.name || popup.user)
                        textFormat: Text.PlainText
                        font.pixelSize: 18
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !!popup.profile.username
                        text: "@" + String(popup.profile.username || "")
                        textFormat: Text.PlainText
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !popup.profile.id
                text: qsTr("Profile is not available yet.")
                wrapMode: Text.Wrap
            }
            Repeater {
                model: [popup.profile.nickname || "", popup.profile.position || "", popup.profile.email || ""]
                Label {
                    required property string modelData
                    Layout.fillWidth: true
                    visible: modelData.length > 0
                    text: modelData
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: !!popup.profile.emoji || !!popup.profile.statusText
                EmojiGlyph {
                    visible: !!popup.profile.emoji
                    presentation: visible ? popup.controller.emojiPresentation(String(popup.profile.emoji),
                        popup.controller.emojiRevision) : ({})
                }
                Label {
                    Layout.fillWidth: true
                    text: String(popup.profile.statusText || "")
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !!popup.profile.id
                text: popup.profile.presence === "online" ? qsTr("Online")
                    : popup.profile.presence === "away" ? qsTr("Away")
                    : popup.profile.presence === "dnd" ? qsTr("Do not disturb")
                    : popup.profile.presence === "offline" ? qsTr("Offline") : qsTr("Unknown availability")
                color: MobileTheme.secondaryText
            }
            Repeater {
                model: [{value: "online", label: qsTr("Online")}, {value: "away", label: qsTr("Away")},
                    {value: "dnd", label: qsTr("Do not disturb")}, {value: "offline", label: qsTr("Offline")}]
                RadioButton {
                    id: presenceOption
                    required property var modelData
                    Layout.fillWidth: true
                    visible: !!popup.profile.own && !popup.editingStatus
                    enabled: !!popup.profile.online && !popup.submitting
                    text: modelData.label
                    // The backend-confirmed profile remains authoritative.
                    autoExclusive: false
                    checkable: false
                    checked: popup.profile.presence === modelData.value
                    onClicked: popup.setAvailability(modelData.value)
                }
            }
            Button {
                Layout.fillWidth: true
                visible: !!popup.profile.own && !popup.editingStatus
                enabled: !!popup.profile.online && !popup.submitting
                text: qsTr("Set custom status")
                onClicked: popup.editStatus()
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
            Button {
                Layout.fillWidth: true
                visible: !!popup.profile.own && (!!popup.profile.emoji || !!popup.profile.statusText) && !popup.editingStatus
                enabled: !!popup.profile.online && !popup.submitting
                text: qsTr("Clear custom status")
                onClicked: popup.saveStatus(true)
            }
            Button {
                Layout.fillWidth: true
                visible: !!popup.profile.id && !popup.editingStatus
                enabled: !!popup.profile.canOpenConversation && !popup.submitting
                text: popup.profile.own ? qsTr("Personal") : qsTr("Message")
                onClicked: popup.openConversation()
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
                Layout.alignment: Qt.AlignRight
                text: qsTr("Close")
                onClicked: popup.close()
            }
        }
    }
}
