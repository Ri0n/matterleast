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
        dismiss: function() { if (!popup.submitting) popup.close() }
    }
    required property var controller
    property string account: ""
    property string user: ""
    property string request: ""
    property int serial: 0
    property bool submitting: false
    property string error: ""
    readonly property var profileModel: controller.profileModel
    readonly property var profile: profileModel.details
    readonly property bool hasCustomStatus: !!profile.emoji || !!profile.statusText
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
        error = ""
        open()
    }
    onAboutToHide: {
        profileModel.clear()
        request = ""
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
            if (success) popup.close()
        }
    }
    function openConversation() {
        if (submitting || !profile.canOpenConversation)
            return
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
        MobileScrollView {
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
                            Label {
                                objectName: "profilePresenceLabel"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: popup.presenceLabel
                                color: popup.presenceColor
                                elide: Text.ElideRight
                                font.weight: Font.Medium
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
                    visible: popup.hasCustomStatus
                    implicitHeight: statusRow.implicitHeight + 16
                    radius: 12
                    color: Qt.tint(MobileTheme.surface, Qt.rgba(MobileTheme.accent.r,
                        MobileTheme.accent.g, MobileTheme.accent.b, 0.10))
                    RowLayout {
                        id: statusRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: 8
                        spacing: 8
                        EmojiGlyph {
                            customStatus: true
                            visible: !!popup.profile.emoji
                            presentation: visible ? popup.controller.emojiPresentation(String(popup.profile.emoji),
                                popup.controller.emojiRevision) : ({})
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: String(popup.profile.statusText || "")
                            textFormat: Text.PlainText
                            color: MobileTheme.primaryText
                            wrapMode: Text.Wrap
                        }
                    }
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
            visible: !!popup.profile.id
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
