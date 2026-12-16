// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: page
    required property var controller
    readonly property bool verticalScrollActive: queueView.draggingVertically
    spacing: 2
    ScrollableToolbar {
        id: activityToolbar
        objectName: "activityToolbar"
        visible: page.controller.queueMode === 1
        Layout.fillWidth: true
        Layout.leftMargin: 8
        Layout.rightMargin: 8
        Layout.preferredHeight: 48
        spacing: 4
        ToolButton {
            objectName: "markActivityReadButton"
            background: null
            width: 44
            height: activityToolbar.height
            enabled: page.controller.unreadQueueCount > 0 && !page.controller.activityMarkReadBusy
            icon.source: "qrc:/sidebar-icons/mark-all-read.svg"
            icon.width: 24
            icon.height: 24
            icon.color: enabled ? MobileTheme.primaryText
                : Qt.rgba(MobileTheme.primaryText.r, MobileTheme.primaryText.g,
                          MobileTheme.primaryText.b, 0.35)
            Accessible.name: qsTr("Mark all as read")
            onClicked: confirmRead.open()
        }
        CheckBox {
            text: qsTr("Following")
            height: activityToolbar.height
            checked: page.controller.unreadFollowing
            onToggled: page.controller.setUnreadFilters(checked, page.controller.unreadChannels, page.controller.unreadMuted)
        }
        CheckBox {
            text: qsTr("Channels")
            height: activityToolbar.height
            checked: page.controller.unreadChannels
            onToggled: page.controller.setUnreadFilters(page.controller.unreadFollowing, checked, page.controller.unreadMuted)
        }
        CheckBox {
            text: qsTr("Muted")
            height: activityToolbar.height
            checked: page.controller.unreadMuted
            onToggled: page.controller.setUnreadFilters(page.controller.unreadFollowing, page.controller.unreadChannels, checked)
        }
    }
    Dialog {
        id: confirmRead
        objectName: "confirmActivityRead"
        property BackLayer backLayer: BackLayer { surface: confirmRead }
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(320, Overlay.overlay.width - 32)
        title: qsTr("Mark all as read")
        standardButtons: Dialog.Ok | Dialog.Cancel
        contentItem: Label {
            text: qsTr("Mark all unread entries in Activity for this View as read?")
            wrapMode: Text.WordWrap
            color: MobileTheme.primaryText
        }
        onAccepted: page.controller.markActivityRead()
    }
    ListView {
        id: queueView
        objectName: "mobileQueueList"
        // Match the conversation tree's touch scrolling.
        maximumFlickVelocity: MobileTheme.maximumFlickVelocity
        flickDeceleration: MobileTheme.flickDeceleration
        flickableDirection: Flickable.VerticalFlick
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        reuseItems: true
        model: page.controller.queue
        delegate: Item {
            id: queueRow
            required property var display
            required property var accountId
            required property var channelId
            required property var threadId
            required property var userId
            required property var channelType
            required property var unread
            required property var mentioned
            required property var muted
            required property var urgent
            required property var queueDivider
            width: queueView.width
            height: queueDivider ? 17 : 56
            Rectangle {
                visible: !!queueRow.queueDivider
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                height: 1
                color: MobileTheme.divider
            }
            ItemDelegate {
                anchors.fill: parent
                visible: !queueRow.queueDivider
                enabled: visible
                leftPadding: 16
                rightPadding: 16
                // Suppress the default pressed/hover fill while flicking.
                background: null
                contentItem: RowLayout {
                    spacing: 12
                    Item {
                        Layout.preferredWidth: 32
                        Layout.preferredHeight: 32
                        Rectangle {
                            anchors.fill: parent
                            radius: width / 2
                            visible: !!queueRow.userId
                            color: MobileTheme.avatarPlaceholder
                            Text {
                                anchors.centerIn: parent
                                text: String(queueRow.display || "?").charAt(0).toUpperCase()
                                color: MobileTheme.primaryText
                                visible: queueAvatar.status !== Image.Ready
                            }
                            Image {
                                id: queueAvatar
                                anchors.fill: parent
                                sourceSize: Qt.size(96, 96)
                                source: queueRow.userId && queueRow.visible ? page.controller.accountAvatarSource(
                                    String(queueRow.accountId), String(queueRow.userId), page.controller.avatarRevision) : ""
                            }
                        }
                        Image {
                            visible: !queueRow.userId
                            anchors.centerIn: parent
                            width: 24
                            height: 24
                            sourceSize: Qt.size(72, 72)
                            source: visible ? "image://sidebar-icons/" + (queueRow.threadId ? "thread"
                                : queueRow.channelType === 2 ? "private" : "group") + "/b7ced9" : ""
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: String(queueRow.display || "")
                        font.pixelSize: 16
                        font.bold: !!queueRow.unread || !!queueRow.mentioned
                        font.underline: !!queueRow.urgent
                        elide: Text.ElideRight
                        color: MobileTheme.sidebarTextColor(!!queueRow.muted,
                            !!queueRow.unread || !!queueRow.mentioned)
                    }
                    Rectangle {
                        visible: !!queueRow.mentioned
                        Layout.preferredWidth: 9
                        Layout.preferredHeight: 9
                        radius: 4.5
                        color: MobileTheme.senderText
                    }
                }
                onClicked: page.controller.activateQueueEntry(String(queueRow.accountId || ""), String(queueRow.channelId || ""), String(queueRow.threadId || ""))
            }
        }
        Label {
            anchors.centerIn: parent
            visible: queueView.count === 0
            text: qsTr("No conversations")
            color: MobileTheme.secondaryText
        }
        ScrollBar.vertical: ScrollBar {}
    }
}
