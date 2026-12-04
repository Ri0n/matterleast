// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: root
    required property bool outgoing
    required property string message
    property string author: ""
    property var media: []
    readonly property var markdownProjection: MobileMarkdown.project(message, media, body.font,
        MobileTheme.primaryText, MobileTheme.senderText)
    readonly property var galleryMedia: markdownProjection.remaining.map(function(index) { return media[index] })
    property var attachments: []
    property var quote: ({})
    property var previews: []
    property var structured: []
    property var poll: ({})
    signal pollRequested()
    property bool structuredInteractive: false
    signal structuredActionRequested(string action)
    property string forwarded: ""
    signal referenceActivated(string id)
    signal fileActivated(var file)
    property var attachmentService: null
    property var reactions: []
    property var emojiController: null
    property bool reactionInteractive: false
    signal reactionActivated(string name)
    signal mediaActivated(int index)
    property bool threadAvailable: false
    property int replyCount: 0
    signal threadRequested()
    signal actionsRequested()
    signal activated()
    property bool profileInteractive: false
    signal profileRequested()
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
        TapHandler {
            enabled: root.profileInteractive
            gesturePolicy: TapHandler.DragThreshold
            onTapped: root.profileRequested()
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
                                 footerRow.implicitWidth + 2 * inset,
                                 root.reactions.length > 0 ? Math.min(240, 110 * root.reactions.length) + 2 * inset : 0,
                                 root.quote.id || root.previews.length > 0 || root.forwarded.length > 0 ? 220 + 2 * inset : 0,
                                 root.attachments.length > 0 || root.structured.length > 0 || root.poll.options ? 260 + 2 * inset : 0,
                                 root.media.length > 0 ? 600 + 2 * inset : 0))
        implicitHeight: content.implicitHeight + 2 * inset
        height: implicitHeight
        radius: 14
        topLeftRadius: root.outgoing ? radius : 0
        topRightRadius: root.outgoing ? 0 : radius
        color: root.outgoing ? MobileTheme.outgoingBubble : MobileTheme.incomingBubble
        TapHandler {
            acceptedButtons: Qt.LeftButton
            gesturePolicy: TapHandler.DragThreshold
            property bool held: false
            onPressedChanged: if (pressed) held = false
            onLongPressed: {
                held = true
                root.actionsRequested()
            }
            onTapped: if (!held) root.activated()
        }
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
                width: parent.width
                visible: root.forwarded.length > 0
                text: root.forwarded
                textFormat: Text.PlainText
                elide: Text.ElideRight
                font.italic: true
                color: MobileTheme.secondaryText
            }
            ReferencePreview {
                width: parent.width
                visible: !!root.quote.id
                reference: root.quote
                onActivated: root.referenceActivated(String(root.quote.id))
            }
            Text {
                id: body
                objectName: "messageBody"
                visible: root.message.length > 0 && root.markdownProjection.parts.length === 0
                width: parent.width
                text: root.markdownProjection.html
                textFormat: Text.RichText
                wrapMode: Text.Wrap
                color: MobileTheme.primaryText
                clip: true
                onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
            }
            Repeater {
                model: root.markdownProjection.parts
                delegate: Loader {
                    id: part
                    required property var modelData
                    width: content.width
                    sourceComponent: modelData.mediaIndex >= 0 ? inlineTile : richPart
                    Component {
                        id: richPart
                        Text {
                            text: String(part.modelData.html || "")
                            textFormat: Text.RichText
                            font: body.font
                            color: MobileTheme.primaryText
                            wrapMode: Text.Wrap
                            onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
                        }
                    }
                    Component {
                        id: inlineTile
                        MessageImageGrid {
                            media: [root.media[part.modelData.mediaIndex]]
                            service: root.attachmentService
                            onMediaActivated: root.mediaActivated(part.modelData.mediaIndex)
                        }
                    }
                }
            }
            Repeater {
                model: root.previews
                delegate: ReferencePreview {
                    required property var modelData
                    width: content.width
                    reference: modelData
                    onActivated: root.referenceActivated(String(modelData.id))
                }
            }
            Column {
                width: parent.width
                visible: !!root.poll.options
                spacing: 4
                Label {
                    width: parent.width
                    text: String(root.poll.title || "")
                    textFormat: Text.PlainText
                    font.bold: true
                    wrapMode: Text.Wrap
                }
                Text {
                    width: parent.width
                    visible: !!root.poll.text
                    text: MobileMarkdown.render(String(root.poll.text || ""), font,
                        MobileTheme.primaryText, MobileTheme.senderText)
                    textFormat: Text.RichText
                    color: MobileTheme.primaryText
                    wrapMode: Text.Wrap
                    onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
                }
                Repeater {
                    model: root.poll.options || []
                    Label {
                        required property var modelData
                        width: parent.width
                        text: String(modelData.name || "") + (modelData.detail ? " · " + modelData.detail : "")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                }
                Button {
                    width: parent.width
                    visible: root.structuredInteractive && !root.poll.ended
                    text: qsTr("Vote")
                    onClicked: root.pollRequested()
                }
                Label {
                    visible: !!root.poll.ended
                    text: qsTr("Poll closed")
                    color: MobileTheme.secondaryText
                }
            }
            Repeater {
                model: root.structured
                delegate: Column {
                    id: structuredCard
                    required property var modelData
                    width: content.width
                    spacing: 4
                    Text {
                        width: parent.width
                        visible: !!structuredCard.modelData.pretext
                        textFormat: Text.RichText
                        text: MobileMarkdown.render(String(structuredCard.modelData.pretext || ""), font,
                            MobileTheme.primaryText, MobileTheme.senderText)
                        color: MobileTheme.primaryText
                        wrapMode: Text.Wrap
                        onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
                    }
                    Rectangle {
                        width: parent.width
                        implicitHeight: cardContent.implicitHeight + 12
                        radius: 6
                        color: MobileTheme.surface
                        Rectangle {
                            width: 3
                            height: parent.height
                            radius: 2
                            color: MobileTheme.accent
                        }
                        Column {
                            id: cardContent
                            x: 10
                            y: 6
                            width: Math.max(0, parent.width - 16)
                            spacing: 4
                            Text {
                                width: parent.width
                                textFormat: Text.RichText
                                text: MobileMarkdown.render(String(structuredCard.modelData.markdown || ""), font,
                                    MobileTheme.primaryText, MobileTheme.senderText)
                                color: MobileTheme.primaryText
                                wrapMode: Text.Wrap
                                onLinkActivated: function(link) { MobileMarkdown.openLink(link) }
                            }
                            Repeater {
                                model: structuredCard.modelData.actions || []
                                delegate: Button {
                                    required property var modelData
                                    width: cardContent.width
                                    enabled: root.structuredInteractive
                                    text: String(modelData.name)
                                    onClicked: root.structuredActionRequested(String(modelData.id))
                                }
                            }
                        }
                    }
                }
            }
            MessageImageGrid {
                objectName: "messageImageGrid"
                width: Math.min(parent.width, 600)
                media: root.galleryMedia
                service: root.attachmentService
                visible: media.length > 0
                onMediaActivated: function(index) { root.mediaActivated(root.markdownProjection.remaining[index]) }
            }
            Repeater {
                model: root.attachments
                delegate: ItemDelegate {
                    required property var modelData
                    width: content.width
                    height: 52
                    enabled: String(modelData.id || "").length > 0
                    contentItem: RowLayout {
                        Label {
                            text: modelData.audio ? "▶" : "↓"
                            font.pixelSize: 22
                            color: MobileTheme.senderText
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 0
                            Label {
                                Layout.fillWidth: true
                                text: String(modelData.name || qsTr("Attachment"))
                                textFormat: Text.PlainText
                                elide: Text.ElideMiddle
                            }
                            Label {
                                Layout.fillWidth: true
                                text: modelData.audio ? qsTr("Audio") : qsTr("File")
                                color: MobileTheme.secondaryText
                                font.pixelSize: 12
                            }
                        }
                    }
                    onClicked: root.fileActivated(modelData)
                }
            }
            Flow {
                id: reactionFlow
                objectName: "reactionFlow"
                width: parent.width
                visible: root.reactions.length > 0
                spacing: 4
                Repeater {
                    model: root.reactions
                    delegate: ToolButton {
                        id: chip
                        required property var modelData
                        height: 32
                        width: Math.min(implicitWidth, reactionFlow.width)
                        padding: 5
                        enabled: root.reactionInteractive
                        Accessible.name: String(modelData.name) + " · " + String(modelData.count)
                        onClicked: root.reactionActivated(String(modelData.name))
                        background: Rectangle {
                            radius: 12
                            color: chip.modelData.mine ? MobileTheme.accent : MobileTheme.surface
                        }
                        contentItem: RowLayout {
                            spacing: 4
                            EmojiGlyph {
                                Layout.preferredWidth: Math.min(88, implicitWidth)
                                Layout.preferredHeight: 22
                                presentation: root.emojiController
                                    ? root.emojiController.emojiPresentation(String(chip.modelData.name), root.emojiController.emojiRevision)
                                    : ({ name: chip.modelData.name, glyph: ":" + chip.modelData.name + ":" })
                            }
                            Label { text: String(chip.modelData.count); color: MobileTheme.primaryText }
                        }
                    }
                }
            }
            Item {
                id: footerRow
                visible: threadButton.visible || footer.visible
                width: parent.width
                implicitWidth: (threadButton.visible ? threadButton.implicitWidth + 8 : 0)
                               + footer.implicitWidth
                implicitHeight: Math.max(threadButton.visible ? threadButton.height : 0,
                                         footer.visible ? footer.implicitHeight : 0)
                height: implicitHeight
                ToolButton {
                    id: threadButton
                    visible: root.threadAvailable && root.replyCount > 0
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    height: 36
                    width: Math.min(parent.width, Math.max(40, implicitWidth))
                    icon.source: "image://sidebar-icons/thread/b7ced9"
                    icon.width: 18
                    icon.height: 18
                    icon.color: MobileTheme.secondaryText
                    text: root.replyCount > 0 ? String(root.replyCount) : ""
                    Accessible.name: root.replyCount > 0
                        ? qsTr("Open thread (%1 replies)").arg(root.replyCount)
                        : qsTr("Reply in thread")
                    onClicked: root.threadRequested()
                }
                Text {
                    id: footer
                    visible: root.timestamp.length > 0 || root.delivery.length > 0
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth,
                                    Math.max(0, parent.width - (threadButton.visible ? threadButton.width + 8 : 0)))
                    text: root.timestamp + (root.delivery.length > 0 ? " · " + root.delivery : "")
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font.pixelSize: Math.max(10, body.font.pixelSize * 0.8)
                    color: MobileTheme.secondaryText
                }
            }
            Button {
                visible: root.failed
                text: qsTr("Retry")
                onClicked: root.retryRequested()
            }
        }
    }
}
