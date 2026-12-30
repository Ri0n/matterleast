// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Column {
    id: root
    spacing: 4
    required property string message
    required property string channelId
    required property var emojiController
    property var media: []
    property var attachmentService: null
    property var uploadLabels: ({})
    property var uploadProgress: ({})
    property bool imagePreviewsVisible: false
    property bool previewLoadingEnabled: false
    property bool selectingText: false
    property bool selectionMode: false
    readonly property var selectionEditor: selectionLoader.item ? selectionLoader.item.editor : null
    signal activateLink(string link)
    signal fileActivated(var file)
    signal mediaActivated(int index)

    readonly property var mentionGroups: emojiController
        ? emojiController.mentionGroups(channelId, emojiController.mentionRevision) : ({})
    readonly property string mentionTeam: emojiController ? emojiController.mentionTeamName(channelId) : ""
    property int mentionNameRevision: 0
    Connections {
        target: root.emojiController
        function onMentionProfileChanged(username) {
            if (root.markdownProjection && root.markdownProjection.userMentions
                    && root.markdownProjection.userMentions.indexOf(username) !== -1)
                ++root.mentionNameRevision
        }
    }
    readonly property var markdownProjection: MobileMarkdown.project(message, media, body.font,
        MobileTheme.primaryText, MobileTheme.senderText, mentionGroups, mentionTeam,
        emojiController ? emojiController.markdownEmojiRegistry : null,
        emojiController ? emojiController.emojiRevision : 0,
        emojiController ? emojiController.markdownMentionAccount : null,
        mentionNameRevision)

    component MarkdownPart: Loader {
        id: part
        required property var modelData
        width: parent.width
        sourceComponent: modelData.mediaIndex >= 0 ? inlineTile : modelData.externalUrl ? externalTile : richPart
        Component {
            id: richPart
            AnimatedRichText {
                html: String(part.modelData.html || "")
                animations: root.markdownProjection.animations
                font: body.font
                color: MobileTheme.primaryText
                onLinkActivated: function(link) { root.activateLink(link) }
            }
        }
        Component {
            id: externalTile
            Column {
                width: part.width
                MobileAttachmentImage {
                    id: externalImage
                    width: parent.width
                    height: ready ? Math.min(480, width * imageSize.height / Math.max(1, imageSize.width)) : 0
                    visible: ready
                    service: root.attachmentService
                    previewLoadingEnabled: root.previewLoadingEnabled
                    externalUrl: root.imagePreviewsVisible ? String(part.modelData.externalUrl) : ""
                    TapHandler {
                        enabled: !root.selectionMode
                        onTapped: root.activateLink(String(part.modelData.externalUrl))
                    }
                }
                Button {
                    width: parent.width
                    visible: !externalImage.ready
                    text: String(part.modelData.label || qsTr("Image"))
                    enabled: !root.selectionMode
                    onClicked: root.activateLink(String(part.modelData.externalUrl))
                }
            }
        }
        Component {
            id: inlineTile
            MessageImageGrid {
                media: [root.media[part.modelData.mediaIndex]]
                uploadLabels: root.uploadLabels
                uploadProgress: root.uploadProgress
                service: root.attachmentService
                imagePreviewsVisible: root.imagePreviewsVisible
                previewLoadingEnabled: root.previewLoadingEnabled
                onMediaActivated: root.mediaActivated(part.modelData.mediaIndex)
                onFileRequested: function(file) { root.fileActivated(file) }
            }
        }
    }

    AnimatedRichText {
        id: body
        objectName: "messageBody"
        font: MobileTheme.chatFont
        visible: !root.selectingText && root.message.length > 0 && root.markdownProjection.parts.length === 0
        width: parent.width
        html: root.markdownProjection.html
        animations: root.markdownProjection.animations
        color: MobileTheme.primaryText
        clip: true
        onLinkActivated: function(link) { root.activateLink(link) }
    }
    Loader {
        id: selectionLoader
        active: root.selectingText
        visible: active
        width: parent.width
        height: item ? item.implicitHeight : 0
        z: 2
        sourceComponent: InlineTextSelection {
            html: root.markdownProjection.html || root.markdownProjection.selectionHtml || ""
            textFont: body.font
        }
    }
    Repeater {
        model: root.selectingText ? [] : root.markdownProjection.parts
        delegate: Loader {
            id: projectedPart
            required property var modelData
            width: root.width
            sourceComponent: modelData.quoteParts === undefined ? ordinaryPart : quotePart

            Component {
                id: ordinaryPart
                MarkdownPart { modelData: projectedPart.modelData }
            }
            Component {
                id: quotePart
                MessageInsetCard {
                    objectName: "markdownQuoteCard"
                    accent: MobileTheme.secondaryText
                    Repeater {
                        model: projectedPart.modelData.quoteParts
                        delegate: MarkdownPart {}
                    }
                }
            }
        }
    }
}
