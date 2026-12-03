// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: root
    required property bool outgoing
    required property string message
    property string author: ""
    property var media: []
    property var attachmentService: null
    signal mediaActivated(int index)
    property url avatarSource: ""
    readonly property real avatarSize: 36
    readonly property real sideMargin: 3
    readonly property real avatarGap: 3
    property string timestamp: ""
    property bool pending: false
    property string delivery: pending ? qsTr("Sending…") : ""
    property bool failed: false
    signal retryRequested()
    property bool showAuthor: !outgoing && author.length > 0
    implicitHeight: Math.max(bubble.implicitHeight, avatarSize) + 6

    Rectangle {
        id: avatar
        width: root.avatarSize
        height: width
        radius: width / 2
        x: root.outgoing ? root.width - width - root.sideMargin : root.sideMargin
        y: 3
        color: MobileTheme.avatarPlaceholder
        Text {
            anchors.centerIn: parent
            text: root.author.length ? root.author.charAt(0).toUpperCase() : "?"
            color: MobileTheme.primaryText
            font.bold: true
            font.pixelSize: 15
            visible: image.status !== Image.Ready
        }
        Image {
            id: image
            anchors.fill: parent
            source: root.avatarSource
            sourceSize: Qt.size(96, 96)
            asynchronous: false
            fillMode: Image.PreserveAspectFit
        }
    }

    Rectangle {
        id: bubble
        readonly property real inset: 12
        x: root.outgoing ? avatar.x - root.avatarGap - width : avatar.x + avatar.width + root.avatarGap
        y: 3
        width: Math.min(Math.max(0, root.width - root.avatarSize - root.avatarGap - 2 * root.sideMargin),
                        Math.max(88, body.implicitWidth + 2 * inset,
                                 senderName.visible ? senderName.implicitWidth + 2 * inset : 0,
                                 footer.implicitWidth + 2 * inset,
                                 root.media.length > 0 ? 600 + 2 * inset : 0))
        implicitHeight: content.implicitHeight + 2 * inset
        height: implicitHeight
        radius: 14
        topLeftRadius: root.outgoing ? radius : 0
        topRightRadius: root.outgoing ? 0 : radius
        color: root.outgoing ? MobileTheme.outgoingBubble : MobileTheme.incomingBubble
        Column {
            id: content
            x: bubble.inset
            y: bubble.inset
            width: Math.max(0, bubble.width - 2 * bubble.inset)
            spacing: 4
            Text {
                id: senderName
                visible: root.showAuthor
                width: parent.width
                text: root.author
                textFormat: Text.PlainText
                elide: Text.ElideRight
                font.bold: true
                color: MobileTheme.senderText
            }
            Text {
                id: body
                objectName: "messageBody"
                visible: root.message.length > 0
                width: parent.width
                text: MobileMarkdown.render(root.message, font, MobileTheme.primaryText,
                                            MobileTheme.senderText)
                textFormat: Text.RichText
                wrapMode: Text.Wrap
                color: MobileTheme.primaryText
                clip: true
                onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
            }
            MessageImageGrid {
                objectName: "messageImageGrid"
                width: Math.min(parent.width, 600)
                media: root.media
                service: root.attachmentService
                visible: root.media.length > 0
                onMediaActivated: function(index) { root.mediaActivated(index) }
            }
            Text {
                id: footer
                visible: root.timestamp.length > 0 || root.delivery.length > 0
                anchors.right: parent.right
                width: Math.min(parent.width, implicitWidth)
                text: root.timestamp + (root.delivery.length > 0 ? " · " + root.delivery : "")
                textFormat: Text.PlainText
                elide: Text.ElideRight
                font.pixelSize: Math.max(10, body.font.pixelSize * 0.8)
                color: MobileTheme.secondaryText
            }
            Button {
                visible: root.failed
                text: qsTr("Retry")
                onClicked: root.retryRequested()
            }
        }
    }
}
