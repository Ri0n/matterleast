// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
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
    readonly property var durations: [
        {value: "", label: qsTr("Don't clear")},
        {value: "thirty_minutes", label: qsTr("30 minutes")},
        {value: "one_hour", label: qsTr("1 hour")},
        {value: "four_hours", label: qsTr("4 hours")},
        {value: "today", label: qsTr("Today")},
        {value: "this_week", label: qsTr("This week")}
    ]
    readonly property var profile: controller.userProfile(account, user, controller.profileRevision + controller.avatarRevision)
    function showProfile(owner, id) {
        if (!owner || !id || owner !== controller.accountId)
            return
        account = owner
        user = id
        request = ""
        submitting = false
        editingStatus = false
        choosingEmoji = false
        error = ""
        open()
        controller.requestUserProfile(account, user)
    }
    onClosed: {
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
            if (popup.opened)
                popup.close()
        }
        function onProfileActionFinished(account, user, request, success, error) {
            if (!popup.opened || popup.account !== account || popup.user !== user || popup.request !== request)
                return
            popup.submitting = false
            popup.error = success ? "" : error
            if (success) {
                popup.editingStatus = false
                popup.choosingEmoji = false
            }
        }
    }
    function setAvailability(value) {
        if (!profile.own || !profile.online || submitting)
            return
        error = ""
        submitting = true
        request = String(++serial)
        controller.setProfileAvailability(account, user, request, value)
    }
    function editStatus() {
        statusEmoji = String(profile.emoji || "")
        statusField.text = String(profile.statusText || "")
        statusExpiry = String(profile.expiry || "")
        const selected = durations.findIndex(item => item.value === profile.duration)
        durationBox.currentIndex = selected >= 0 ? selected : (statusExpiry.length ? durations.length : 0)
        error = ""
        editingStatus = true
    }
    function saveStatus(clear) {
        if (!profile.own || !profile.online || submitting)
            return
        error = ""
        submitting = true
        request = String(++serial)
        const keep = durationBox.currentIndex === durations.length && statusExpiry.length > 0
        const duration = clear ? "" : keep ? "date_and_time" : durations[Math.max(0, Math.min(durations.length - 1, durationBox.currentIndex))].value
        controller.setProfileCustomStatus(account, user, request, clear ? "" : statusEmoji,
            clear ? "" : statusField.text, duration, keep && !clear ? statusExpiry : "")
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
                        source: popup.opened ? popup.controller.accountAvatarSource(popup.account, popup.user,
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
                    required property var modelData
                    Layout.fillWidth: true
                    visible: !!popup.profile.own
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
                ComboBox {
                    id: durationBox
                    Layout.fillWidth: true
                    textRole: "label"
                    model: popup.statusExpiry.length
                        ? popup.durations.concat([{value: "date_and_time", label: qsTr("Keep existing expiry")}])
                        : popup.durations
                }
                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        Layout.fillWidth: true
                        text: qsTr("Cancel")
                        onClicked: popup.editingStatus = false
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
                active: popup.opened && visible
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
