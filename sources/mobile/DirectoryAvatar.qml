// SPDX-License-Identifier: MIT
import QtQuick

Item {
    id: root
    required property var controller
    property string accountId: ""
    property string userId: ""
    property string label: ""
    property string presence: ""
    property string symbol: ""
    signal profileRequested(string account, string user)
    TapHandler {
        enabled: !!root.userId && !!root.accountId
        onTapped: root.profileRequested(root.accountId, root.userId)
    }
    implicitWidth: 36
    implicitHeight: 36
    Rectangle {
        anchors.fill: parent
        radius: width / 2
        visible: !!root.userId
        color: MobileTheme.avatarPlaceholder
        Text {
            anchors.centerIn: parent
            text: root.label.charAt(0).toUpperCase()
            color: MobileTheme.primaryText
            visible: avatar.status !== Image.Ready
        }
        Image {
            id: avatar
            anchors.fill: parent
            sourceSize: Qt.size(96, 96)
            source: root.userId && root.visible
                ? root.controller.accountAvatarSource(root.accountId, root.userId, root.controller.avatarRevision) : ""
        }
        Rectangle {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: 13
            height: width
            radius: width / 2
            border.width: 2
            border.color: MobileTheme.surface
            color: root.presence === "online" ? "#57c987"
                 : root.presence === "away" ? "#dfb55b"
                 : root.presence === "dnd" ? "#dc6b70" : "#8497a3"
        }
    }
    Image {
        anchors.centerIn: parent
        width: 24
        height: width
        sourceSize: Qt.size(72, 72)
        visible: !root.userId && !!root.symbol
        source: visible ? "image://sidebar-icons/" + root.symbol + "/"
            + String(MobileTheme.secondaryText).substring(1) : ""
    }
    Text {
        anchors.centerIn: parent
        visible: !root.userId && !root.symbol
        text: "#"
        color: MobileTheme.secondaryText
        font.pixelSize: 24
    }
}
