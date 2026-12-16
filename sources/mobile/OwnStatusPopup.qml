// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    objectName: "ownStatusPopup"
    popupType: Popup.Item
    required property var controller
    property real keyboardInset: 0
    onKeyboardInsetChanged: Qt.callLater(revealFocusedField)
    function revealFocusedField() {
        if (!opened || scroll.height <= 0) return
        const field = statusField.activeFocus ? statusField : dateField.activeFocus ? dateField : null
        if (!field) return
        const y = field.mapToItem(scroll.contentItem, 0, 0).y
        if (y + field.height > scroll.contentY + scroll.height)
            scroll.contentY = Math.min(Math.max(0, scroll.contentHeight - scroll.height), y + field.height - scroll.height + 8)
        else if (y < scroll.contentY) scroll.contentY = Math.max(0, y - 8)
    }
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.submitting) return
            if (popup.choosingEmoji) popup.choosingEmoji = false
            else popup.close()
        }
    }
    property string account: ""
    property string user: ""
    property int serial: 0
    property string request: ""
    property string historyRequest: ""
    property string action: ""
    property bool submitting: false
    property bool choosingEmoji: false
    property string error: ""
    property string statusEmoji: ""
    property string statusExpiry: ""
    property string originalExpiry: ""
    property var recentStatuses: []
    readonly property var profileModel: controller.profileModel
    readonly property var profile: profileModel.details
    readonly property bool canEdit: !!profile.own && !!profile.online && !submitting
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

    readonly property var availabilities: [
        {value: "online", label: qsTr("Online"), color: "#57c987"},
        {value: "away", label: qsTr("Away"), color: "#dfb55b"},
        {value: "dnd", label: qsTr("Do not disturb"), color: "#dc6b70"},
        {value: "offline", label: qsTr("Offline"), color: "#8497a3"}
    ]
    function showStatus(owner, id) {
        if (visible || !owner || !id || owner !== controller.accountId || id !== controller.ownProfileId()
            || !controller.openUserProfile(owner, id)) return
        account = owner
        user = id
        request = ""
        error = ""
        submitting = false
        choosingEmoji = false
        recentStatuses = []
        applyStatus({emoji: profile.emoji, text: profile.statusText, duration: profile.duration, expiry: profile.expiry})
        statusField.focus = false
        dateField.focus = false
        scroll.contentY = 0
        open()
    }
    onOpened: if (canEdit) loadRecent()
    onCanEditChanged: if (opened && canEdit && !historyRequest.length) loadRecent()
    onAboutToHide: {
        request = ""
        historyRequest = ""
        submitting = false
        choosingEmoji = false
        profileModel.clear()
    }
    onClosed: { account = ""; user = ""; recentStatuses = [] }
    onProfileChanged: {
        if (!profile.online) historyRequest = ""
        if (submitting && !profile.online) {
            request = ""
            submitting = false
            error = qsTr("Server is disconnected.")
        }
    }
    Connections {
        target: popup.controller
        function onAccountChanged() {
            if (popup.visible && popup.account !== popup.controller.accountId) popup.close()
        }
    }
    Connections {
        target: popup.profileModel
        function onActionFinished(account, user, request, success, error) {
            if (!popup.visible || popup.account !== account || popup.user !== user || popup.request !== request) return
            popup.submitting = false
            popup.request = ""
            popup.error = success ? "" : error
            if (success && popup.action === "removeRecent") popup.loadRecent()
            else if (success && popup.action === "status") popup.close()
        }
        function onRecentStatusesReceived(account, user, request, rows) {
            if (popup.visible && popup.account === account && popup.user === user && popup.historyRequest === request)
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

    function quickStatus(row) {
        if (!canEdit) return
        applyStatus(row)
        // A historical absolute expiry must not be silently extended.
        // The user can choose a new date before submitting that status.
        if (row.duration === "date_and_time" && !originalExpiry.length) {
            error = qsTr("Choose a new expiration date and time.")
            dateField.forceActiveFocus()
            return
        }
        saveStatus(false)
    }
    x: Math.round((parent.width - width) / 2)
    y: Math.max(0, parent.height - keyboardInset - height - 8)
    width: Math.max(0, Math.min(480, parent.width - 16))
    height: Math.max(0, Math.min(620, parent.height - keyboardInset - 16))
    padding: 16
    modal: true
    focus: true
    closePolicy: submitting ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    background: Rectangle { radius: 18; color: MobileTheme.surface; border.color: MobileTheme.divider }
    component StatusChoice: ItemDelegate {
        id: choice
        required property var row
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.minimumHeight: 44
        enabled: popup.canEdit
        padding: 6
        contentItem: RowLayout {
            spacing: 10
            EmojiGlyph {
                presentation: popup.controller.emojiPresentation(String(choice.row.emoji || ""), popup.controller.emojiRevision)
            }
            Label {
                Layout.fillWidth: true
                text: String(choice.row.text || "")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: MobileTheme.primaryText
            }
        }
        background: Rectangle { radius: 8; color: choice.down ? MobileTheme.divider : MobileTheme.windowBackground }
        onClicked: popup.quickStatus(row)
    }
    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Set status")
                    font.bold: true
                    font.pixelSize: 20
                    color: MobileTheme.primaryText
                }
                Label {
                    Layout.fillWidth: true
                    text: String(popup.controller.serverDetails(popup.account).alias || "")
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: MobileTheme.secondaryText
                }
            }
            ToolButton {
                Layout.preferredWidth: 44
                Layout.preferredHeight: 44
                icon.source: Qt.resolvedUrl("icons/close.svg")
                icon.color: MobileTheme.primaryText
                Accessible.name: qsTr("Close")
                enabled: !popup.submitting
                onClicked: popup.close()
            }
        }
        Flickable {
            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
            flickDeceleration: MobileTheme.flickDeceleration
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: width
            contentHeight: body.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: body
                width: scroll.width
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    visible: !popup.choosingEmoji
                    text: qsTr("Availability")
                    font.bold: true
                    color: MobileTheme.secondaryText
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    visible: !popup.choosingEmoji
                    Repeater {
                        model: popup.availabilities
                        ItemDelegate {
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.minimumHeight: 44
                            enabled: popup.canEdit
                            padding: 6
                            contentItem: RowLayout {
                                spacing: 6
                                Rectangle { Layout.preferredWidth: 10; Layout.preferredHeight: 10; radius: 5; color: modelData.color }
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    wrapMode: Text.Wrap
                                    color: MobileTheme.primaryText
                                }
                                Label {
                                    visible: popup.profile.presence === modelData.value
                                    text: "✓"
                                    color: MobileTheme.accent
                                    font.bold: true
                                }
                            }
                            background: Rectangle {
                                radius: 8
                                color: parent.down || popup.profile.presence === modelData.value ? MobileTheme.divider : MobileTheme.windowBackground
                            }
                            onClicked: popup.setAvailability(modelData.value)
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    visible: !popup.choosingEmoji && popup.filteredSuggestions.length > 0
                    text: qsTr("Suggestions")
                    color: MobileTheme.secondaryText
                    font.bold: true
                }
                Repeater {
                    model: popup.choosingEmoji ? [] : popup.filteredSuggestions
                    StatusChoice {
                        required property var modelData
                        objectName: "ownStatusPreset"
                        row: modelData
                    }
                }
                Label {
                    Layout.fillWidth: true
                    visible: !popup.choosingEmoji && popup.recentStatuses.length > 0
                    text: qsTr("Recent")
                    color: MobileTheme.secondaryText
                    font.bold: true
                }
                Repeater {
                    model: popup.choosingEmoji ? [] : popup.recentStatuses
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        StatusChoice { row: modelData }
                        ToolButton {
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            enabled: popup.canEdit
                            icon.source: "qrc:/sidebar-icons/trash.svg"
                            icon.color: MobileTheme.secondaryText
                            Accessible.name: qsTr("Remove recent status")
                            onClicked: popup.removeRecent(modelData)
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    visible: !popup.choosingEmoji
                    text: qsTr("Custom status")
                    color: MobileTheme.secondaryText
                    font.bold: true
                }
                ColumnLayout {
                    visible: !popup.choosingEmoji
                    enabled: popup.canEdit
                    Layout.fillWidth: true
                    RowLayout {
                        Layout.fillWidth: true
                        ToolButton {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            Accessible.name: qsTr("Choose emoji")
                            contentItem: EmojiGlyph {
                                customStatus: true
                            presentation: popup.controller.emojiPresentation(popup.statusEmoji || "slightly_smiling_face", popup.controller.emojiRevision)
                            }
                            onClicked: popup.choosingEmoji = true
                        }
                        TextField {
                            id: statusField
                            onActiveFocusChanged: if (activeFocus) Qt.callLater(popup.revealFocusedField)
                            objectName: "ownStatusText"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            maximumLength: 100
                            placeholderText: qsTr("Set a status")
                        }
                        ToolButton {
                            visible: popup.statusEmoji.length > 0
                            icon.source: Qt.resolvedUrl("icons/close.svg")
                            icon.color: MobileTheme.secondaryText
                            Accessible.name: qsTr("Remove emoji")
                            onClicked: popup.statusEmoji = ""
                        }
                    }
                    BackComboBox {
                        id: durationBox
                        Layout.fillWidth: true
                        model: popup.durations
                        textRole: "label"
                    }
                    TextField {
                        id: dateField
                        onActiveFocusChanged: if (activeFocus) Qt.callLater(popup.revealFocusedField)
                        Layout.fillWidth: true
                        visible: durationBox.currentIndex === popup.durations.length - 1
                        placeholderText: qsTr("YYYY-MM-DD HH:mm (local)")
                        inputMethodHints: Qt.ImhNoPredictiveText
                    }
                }
                MobileEmojiPicker {
                    Layout.fillWidth: true
                    controller: popup.controller
                    visible: popup.choosingEmoji
                    active: popup.visible && visible
                    onPicked: function(name) { popup.statusEmoji = name; popup.choosingEmoji = false }
                    onCancelled: popup.choosingEmoji = false
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: popup.error || (popup.submitting ? qsTr("Saving…") : !popup.profile.online ? qsTr("Server is disconnected.") : "")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: MobileTheme.secondaryText
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !popup.choosingEmoji
            Button {
                objectName: "ownStatusClear"
                Layout.minimumHeight: 44
                text: qsTr("Clear status")
                enabled: popup.canEdit && (!!popup.profile.emoji || !!popup.profile.statusText)
                onClicked: popup.saveStatus(true)
            }
            Item { Layout.fillWidth: true }
            Button {
                objectName: "ownStatusSave"
                Layout.minimumHeight: 44
                text: qsTr("Save")
                enabled: popup.canEdit
                palette.buttonText: enabled ? MobileTheme.accentText : MobileTheme.secondaryText
                background: Rectangle { radius: 8; color: parent.enabled ? MobileTheme.accent : MobileTheme.divider }
                onClicked: popup.saveStatus(false)
            }
        }
    }
}
