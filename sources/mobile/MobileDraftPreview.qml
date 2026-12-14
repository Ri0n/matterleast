// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

MobileScrollView {
    id: preview
    required property var controller
    required property string sourceText
    required property string context
    required property var draft
    property var projection: ({html: "", parts: []})
    property var paths: []
    property string projectedContext: ""
    clip: true
    contentWidth: availableWidth
    implicitHeight: body.implicitHeight + 16
    function invalidate() {
        projection = ({html: "", parts: []})
        paths = []
        projectedContext = ""
    }
    function schedule() {
        if (visible) refresh.restart()
    }
    onSourceTextChanged: schedule()
    Connections {
        target: MobileTheme
        function onChatFontChanged() { preview.schedule() }
    }
    Connections {
        target: preview.controller
        function onEmojisChanged() { preview.schedule() }
    }
    onDraftChanged: {
        // An ordinal can be reused after removal. Immediately discard stale
        // image delegates when the file list changes, not on timer expiry.
        const next = draft.attachments || []
        if (next.length !== paths.length || next.some(function(path, i) { return path !== paths[i] }))
            invalidate()
        schedule()
    }
    onContextChanged: { invalidate(); schedule() }
    onVisibleChanged: {
        if (visible) schedule()
        else { refresh.stop(); invalidate() }
    }
    Timer {
        id: refresh
        interval: 120
        onTriggered: {
            if (!preview.visible || preview.context !== preview.draft.context)
                return
            preview.paths = preview.draft.attachments || []
            preview.projectedContext = preview.context
            preview.projection = MobileMarkdown.projectDraft(preview.sourceText,
                preview.draft.inlineImages || [], plain.font, MobileTheme.primaryText, MobileTheme.senderText,
                preview.controller.markdownEmojiRegistry)
        }
    }
    Column {
        id: body
        width: preview.availableWidth
        spacing: 4
        Text {
            id: plain
            width: parent.width
            padding: 8
            visible: preview.projection.parts.length === 0
            wrapMode: Text.Wrap
            textFormat: Text.RichText
            color: MobileTheme.primaryText
            font: MobileTheme.customChatFont ? MobileTheme.chatFont : Qt.font({pixelSize: 16})
            text: preview.projection.html
        }
        Repeater {
            model: preview.projection.parts
            delegate: Loader {
                id: part
                required property var modelData
                width: body.width
                sourceComponent: modelData.mediaIndex >= 0 ? imagePart : textPart
                Component {
                    id: textPart
                    Text {
                        padding: 8
                        font: plain.font
                        text: String(part.modelData.html || "")
                        wrapMode: Text.Wrap
                        textFormat: Text.RichText
                        color: MobileTheme.primaryText
                    }
                }
                Component {
                    id: imagePart
                    Item {
                        implicitHeight: 128
                        MobileAttachmentImage {
                            id: picture
                            anchors.fill: parent
                            anchors.margins: 8
                            localFile: preview.controller.draftImageSource(part.modelData.mediaIndex,
                                String(preview.paths[part.modelData.mediaIndex] || ""), preview.projectedContext)
                        }
                        Label {
                            anchors.centerIn: parent
                            visible: !picture.ready
                            text: picture.loading ? qsTr("Loading…") : qsTr("Image unavailable")
                            color: MobileTheme.secondaryText
                        }
                    }
                }
            }
        }
    }
}
