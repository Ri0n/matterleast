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
    readonly property var profile: controller.userProfile(account, user, controller.profileRevision + controller.avatarRevision)
    function showProfile(owner, id) {
        if (!owner || !id || owner !== controller.accountId)
            return
        account = owner
        user = id
        request = ""
        submitting = false
        error = ""
        open()
        controller.requestUserProfile(account, user)
    }
    onClosed: {
        account = ""
        user = ""
        request = ""
        submitting = false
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
