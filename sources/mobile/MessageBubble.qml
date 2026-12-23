// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: root
    required property bool outgoing
    // Logical leading/trailing follows the UI direction, not message text.
    // Author identity controls color and actions independently of placement.
    readonly property bool avatarOnRight: (outgoing && MobileTheme.bubbleAllowTrailing)
        !== (Qt.application.layoutDirection === Qt.RightToLeft)
    required property string message
    property string author: ""
    property string authorAccountId: ""
    property string authorStatusName: ""
    property string authorStatusText: ""
    property var media: []
    property string postId: ""
    property string channelId: ""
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
    readonly property bool imagePreviewsVisible: MobileTheme.automaticImagePreviews
    // The timeline can receive new delegates while parked or in the background.
    property bool previewLoadingEnabled: visible && Qt.application.state === Qt.ApplicationActive
    readonly property var markdownProjection: MobileMarkdown.project(callAction.length > 0 ? "" : message, media, body.font,
        MobileTheme.primaryText, MobileTheme.senderText, mentionGroups, mentionTeam,
        emojiController ? emojiController.markdownEmojiRegistry : null,
        emojiController ? emojiController.emojiRevision : 0,
        emojiController ? emojiController.markdownMentionAccount : null,
        mentionNameRevision)
    readonly property var galleryMedia: markdownProjection.remaining.map(function(index) { return media[index] })
    property var attachments: []
    property var uploadLabels: ({})
    property var uploadProgress: ({})
    property var quote: ({})
    property var previews: []
    property var structured: []
    property var poll: ({})
    property var ktalk: ({})
    signal ktalkMeetingRequested(string link)
    property string callAction: ""
    signal callActionRequested(string action)
    signal pollRequested()
    property bool structuredInteractive: false
    signal structuredActionRequested(string action)
    property string forwarded: ""
    signal referenceActivated(string id)
    signal hashtagActivated(string link)
    function activateLink(link) {
        consumeActionTap()
        if (selectionMode)
            return
        if (link.startsWith("mattermost-hashtag:"))
            hashtagActivated(link)
        else if (emojiController)
            emojiController.openMentionLink(channelId, link)
        else
            MobileMarkdown.openLink(link)
    }
    signal fileActivated(var file)
    signal audioActivated(var file)
    property var attachmentService: null
    property var audioSession: null
    property var reactions: []
    property var emojiController: null
    property bool reactionInteractive: false
    signal reactionActivated(string name)
    signal reactionDetailsRequested(string name)
    signal addReactionRequested()
    signal mediaActivated(int index)
    property bool threadAvailable: false
    property int replyCount: 0
    signal threadRequested()
    signal actionsRequested()
    signal activated()
    // Collection delegates keep their existing gesture contract. The live
    // timeline explicitly opts into tap-menu / hold-selection.
    property bool selectionEnabled: false
    property bool selectingText: false
    readonly property var selectionEditor: selectionLoader.item ? selectionLoader.item.editor : null
    property bool selectionMode: false
    property bool selected: false
    signal selectionRequested()
    readonly property real selectionGutter: selectionMode ? 38 : 0
    property bool actionTapConsumed: false
    property int tapGeneration: 0
    function consumeActionTap() { actionTapConsumed = true }
    Connections {
        target: root
        function onReferenceActivated(id) { root.consumeActionTap() }
        function onMediaActivated(index) { root.consumeActionTap() }
        function onFileActivated(file) { root.consumeActionTap() }
        function onAudioActivated(file) { root.consumeActionTap() }
        function onReactionActivated(name) { root.consumeActionTap() }
        function onAddReactionRequested() { root.consumeActionTap() }
        function onThreadRequested() { root.consumeActionTap() }
        function onCallActionRequested(action) { root.consumeActionTap() }
        function onKtalkMeetingRequested(link) { root.consumeActionTap() }
        function onPollRequested() { root.consumeActionTap() }
        function onStructuredActionRequested(action) { root.consumeActionTap() }
        function onRetryRequested() { root.consumeActionTap() }
        function onScheduledDeleteRequested() { root.consumeActionTap() }
    }
    // A single directional gesture, enabled only by the owning presentation.
    property string rightSwipeAction: ""
    property string rightSwipeScope: ""
    property bool verticalScrollActive: false
    property real rightSwipeOffset: 0
    readonly property real rightSwipeThreshold: 72
    signal rightSwipeRequested()
    onPostIdChanged: rightSwipeOffset = 0
    onRightSwipeScopeChanged: rightSwipeOffset = 0
    onRightSwipeActionChanged: rightSwipeOffset = 0
    property bool profileInteractive: false
    signal profileRequested()
    property url avatarSource: ""
    readonly property real avatarSize: 36
    readonly property real sideMargin: 3
    readonly property real avatarGap: 3
    property string timestamp: ""
    property string fullTimestamp: ""
    property bool edited: false
    property string priority: ""
    readonly property bool hasPriority: priority === "important" || priority === "urgent"
    property bool fullTimestampVisible: false
    property bool scheduledTimestamp: false
    signal timestampActivated()
    property bool scheduledDeleteAvailable: false
    property bool scheduledDeleteEnabled: true
    signal scheduledDeleteRequested()
    onFullTimestampChanged: fullTimestampVisible = false
    property bool pending: false
    property int receipt: 0
    property var receiptReaders: []
    property string delivery: pending ? qsTr("Sending…") : ""
    property bool failed: false
    signal retryRequested()
    property bool showAuthor: !outgoing && author.length > 0
    property bool unreadBoundary: false
    readonly property real boundaryHeight: unreadBoundary ? boundary.implicitHeight + 8 : 0
    implicitHeight: Math.max(bubble.implicitHeight, avatarSize) + 6 + boundaryHeight
    clip: rightSwipeOffset !== 0
    Rectangle {
        visible: root.rightSwipeOffset < 0
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        width: 44
        height: 44
        radius: 22
        color: root.rightSwipeOffset <= -root.rightSwipeThreshold ? MobileTheme.accent : MobileTheme.surface
        ToolButton {
            anchors.fill: parent
            enabled: false
            icon.source: "qrc:/sidebar-icons/message-balloon.svg"
            icon.width: 22
            icon.height: 22
            icon.color: MobileTheme.primaryText
            Accessible.name: qsTr("Open thread")
            background: Item {}
        }
    }


    Rectangle {
        anchors.fill: parent
        visible: root.selectionMode && root.selected
        color: MobileTheme.accent
        opacity: 0.14
    }

    RowLayout {
        id: boundary
        objectName: "unreadEntrySeparator"
        visible: root.unreadBoundary
        x: 12
        y: 4
        width: Math.max(0, root.width - 24)
        height: implicitHeight
        spacing: 8
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: MobileTheme.accent }
        Label {
            text: qsTr("Unread messages")
            color: MobileTheme.accent
            font.pixelSize: 12
            font.bold: true
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: MobileTheme.accent }
    }

    // Only paint an affordance where the translated bubble has exposed it.
    // The surrounding chat geometry and unread separator do not move.
    Rectangle {
        visible: root.rightSwipeOffset > 0
        x: Math.max(root.sideMargin, Math.min(root.width - width, bubble.x + 4))
        y: bubble.y + Math.max(0, (bubble.height - height) / 2)
        width: 36
        height: 36
        radius: 18
        opacity: Math.min(1, root.rightSwipeOffset / 44)
        color: root.rightSwipeOffset >= root.rightSwipeThreshold ? MobileTheme.accent : MobileTheme.surface
        ToolButton {
            anchors.fill: parent
            enabled: false
            focusPolicy: Qt.NoFocus
            icon.source: root.rightSwipeAction === "unsave" ? "qrc:/sidebar-icons/bookmark.svg" : "qrc:/sidebar-icons/trash.svg"
            icon.width: 21
            icon.height: 21
            icon.color: root.rightSwipeOffset >= root.rightSwipeThreshold ? MobileTheme.accentText : MobileTheme.secondaryText
            background: null
        }
    }

    Rectangle {
        id: avatar
        objectName: "messageAvatar"
        transform: Translate { x: root.rightSwipeOffset }
        width: root.avatarSize
        height: width
        radius: width / 2
        x: root.avatarOnRight ? root.width - width - root.sideMargin : root.sideMargin + root.selectionGutter
        y: 3 + root.boundaryHeight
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

    TextMetrics {
        id: senderMetrics
        text: root.author
        font: senderName.font
    }
    TextMetrics {
        id: timestampMetrics
        text: footer.text
        font: footer.font
    }
    readonly property real timestampWidth: Math.ceil(timestampMetrics.advanceWidth)
        + (root.receipt > 0 ? footer.receiptWidth + 4 : 0)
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

    Rectangle {
        id: bubble
        objectName: "messageBubbleSurface"
        readonly property real inset: 12
        readonly property real bottomInset: 7
        readonly property real maximumWidth: Math.max(0, root.width - root.selectionGutter - root.avatarSize - root.avatarGap - 2 * root.sideMargin)
        // Measure a singleton against the available width, not the bubble's
        // final width, which itself depends on this measurement.
        readonly property real preferredMediaWidth: root.media.length === 0 ? 0
            : !root.imagePreviewsVisible ? 260
            : root.media.length === 1 ? Number(MobileImageLayout.calculate(root.media,
                Math.floor(Math.max(0, maximumWidth - 2 * inset))).width || 0) : 600
        x: root.avatarOnRight ? avatar.x - root.avatarGap - width : avatar.x + avatar.width + root.avatarGap
        y: 3 + root.boundaryHeight
        width: Math.min(maximumWidth,
                        Math.max(88, Number(root.markdownProjection.naturalWidth || 0) + 2 * inset,
                                 (root.showAuthor ? Math.ceil(senderMetrics.advanceWidth)
                                        + (authorStatus.available ? authorStatus.width + 4 : 0) : 0)
                                     + (root.edited ? editIndicator.width + (root.showAuthor ? 4 : 0) : 0)
                                     + (root.hasPriority ? priorityLabel.width + (root.showAuthor || root.edited ? 4 : 0) : 0)
                                     + 2 * inset,
                                 footerRow.implicitWidth + 2 * inset,
                                 root.quote.id || root.previews.length > 0 || root.forwarded.length > 0 ? 220 + 2 * inset : 0,
                                 root.attachments.length > 0 || root.structured.length > 0 || root.poll.options || root.ktalk.link || root.callAction.length > 0 ? 260 + 2 * inset : 0,
                                 preferredMediaWidth > 0 ? preferredMediaWidth + 2 * inset : 0))
        implicitHeight: content.implicitHeight + inset + bottomInset
        height: implicitHeight
        radius: 14
        topLeftRadius: root.avatarOnRight ? radius : 0
        topRightRadius: root.avatarOnRight ? 0 : radius
        color: root.outgoing ? MobileTheme.outgoingBubble : MobileTheme.incomingBubble
        transform: Translate { x: root.rightSwipeOffset }
        HorizontalSwipeHandler {
            id: rightSwipe
            objectName: "messageRightSwipe"
            enabled: !root.selectingText && !root.selectionMode && (root.rightSwipeAction.length > 0 || root.threadAvailable)
            allowLeft: root.threadAvailable
            allowRight: root.rightSwipeAction.length > 0
            verticalScrollActive: root.verticalScrollActive
            property string capturedPost: ""
            property string capturedScope: ""
            property string capturedAction: ""
            function current() {
                return capturedPost.length > 0 && capturedPost === root.postId
                    && capturedScope === root.rightSwipeScope && capturedAction === root.rightSwipeAction
            }
            function updateOffset() {
                if (current()) {
                    const x = activeTranslation.x
                    root.rightSwipeOffset = x < 0 && root.threadAvailable ? Math.max(-104, x)
                        : root.rightSwipeAction.length > 0 ? Math.min(104, Math.max(0, x)) : 0
                }
            }
            function finish(commit) {
                const triggered = commit && current() && root.rightSwipeOffset >= root.rightSwipeThreshold
                const openThread = commit && current() && root.threadAvailable
                    && root.rightSwipeOffset <= -root.rightSwipeThreshold
                capturedPost = ""
                root.rightSwipeOffset = 0
                if (openThread) root.threadRequested()
                else if (triggered) root.rightSwipeRequested()
            }
            onActiveChanged: if (active) {
                capturedPost = root.postId
                capturedScope = root.rightSwipeScope
                capturedAction = root.rightSwipeAction
                updateOffset()
            }
            onActiveTranslationChanged: if (active) updateOffset()
            onSwipeFinished: function(committed) { finish(committed) }
        }
        TapHandler {
            enabled: !root.selectingText && !root.selectionMode
            acceptedButtons: Qt.LeftButton
            gesturePolicy: TapHandler.DragThreshold
            property bool held: false
            onPressedChanged: if (pressed) {
                held = false
                root.actionTapConsumed = false
                ++root.tapGeneration
            }
            onLongPressed: {
                held = true
                for (let i = 0; i < reactionRepeater.count; ++i) {
                    const chip = reactionRepeater.itemAt(i)
                    if (chip && chip.contains(chip.mapFromItem(bubble, point.position)))
                        return
                }
                if (root.actionTapConsumed) return
                if (root.selectionEnabled)
                    root.selectionRequested()
                else
                    root.actionsRequested()
            }
            onTapped: {
                if (held)
                    return
                if (!root.selectionEnabled) {
                    root.activated()
                    return
                }
                // A child link/button may emit its action on the same
                // release. Do not open the message menu in addition to it.
                const generation = root.tapGeneration
                const id = root.postId
                Qt.callLater(function() {
                    if (root.tapGeneration === generation && root.postId === id
                            && !root.actionTapConsumed && !root.selectionMode)
                        root.activated()
                })
            }
        }
        Column {
            id: content
            x: bubble.inset
            y: bubble.inset
            width: Math.max(0, bubble.width - 2 * bubble.inset)
            spacing: 4
            Row {
                id: authorHeader
                width: parent.width
                readonly property real otherWidth: (root.edited ? editIndicator.width + spacing : 0)
                    + (root.hasPriority ? priorityLabel.width + spacing : 0)
                visible: root.showAuthor || root.edited || root.hasPriority
                layoutDirection: root.showAuthor ? Qt.LeftToRight : Qt.RightToLeft
                spacing: 4
                Text {
                    id: senderName
                    objectName: "messageAuthorName"
                    visible: root.showAuthor
                    width: Math.min(implicitWidth, Math.max(0, authorHeader.width - authorHeader.otherWidth
                        - (authorStatus.visible ? authorStatus.width + authorHeader.spacing : 0)))
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.author
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font.bold: true
                    color: MobileTheme.senderText
                }
                CustomStatusEmoji {
                    id: authorStatus
                    objectName: "messageAuthorStatus"
                    anchors.verticalCenter: parent.verticalCenter
                    controller: root.emojiController
                    accountId: root.authorAccountId
                    emojiName: root.showAuthor ? root.authorStatusName : ""
                    statusText: root.authorStatusText
                    fits: root.showAuthor && authorHeader.width - authorHeader.otherWidth
                        >= width + authorHeader.spacing + Math.min(24, senderName.implicitWidth)
                }
                ToolButton {
                    id: editIndicator
                    objectName: "messageEditedIndicator"
                    visible: root.edited
                    enabled: false
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(12, Math.round(body.font.pixelSize * 0.85))
                    height: width
                    padding: 0
                    focusPolicy: Qt.NoFocus
                    display: AbstractButton.IconOnly
                    icon.source: "qrc:/sidebar-icons/edit.svg"
                    icon.width: width
                    icon.height: height
                    icon.color: MobileTheme.secondaryText
                    background: null
                    contentItem.opacity: 1
                    Accessible.role: Accessible.StaticText
                    Accessible.name: qsTr("Edited")
                }
                ToolButton {
                    id: priorityLabel
                    objectName: "messagePriorityLabel"
                    visible: root.hasPriority
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.ceil(priorityGlyph.implicitWidth)
                    height: priorityGlyph.implicitHeight
                    padding: 0
                    focusPolicy: Qt.NoFocus
                    text: root.priority === "urgent" ? "!!" : "!"
                    readonly property string description: root.priority === "urgent"
                        ? qsTr("Urgent") : qsTr("Important")
                    font.bold: true
                    font.pixelSize: Math.max(11, body.font.pixelSize - 2)
                    background: null
                    contentItem: Text {
                        id: priorityGlyph
                        text: priorityLabel.text
                        font: priorityLabel.font
                        color: root.priority === "urgent"
                            ? (MobileTheme.dark ? "#ff8585" : "#b42318") : MobileTheme.senderText
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    Accessible.name: description
                    ToolTip.text: description
                    ToolTip.visible: hovered || pressed
                    ToolTip.delay: 400
                    onClicked: { root.consumeActionTap(); ToolTip.show(description, 1500) }
                }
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
            Loader {
                objectName: "messageQuoteLoader"
                active: !!root.quote.id
                visible: active
                width: parent.width
                height: item ? item.implicitHeight : 0
                sourceComponent: ReferencePreview {
                    reference: root.quote
                    onActivated: root.referenceActivated(String(root.quote.id))
                }
            }
            AnimatedRichText {
                id: body
                objectName: "messageBody"
                font: MobileTheme.chatFont
                visible: !root.selectingText && root.callAction.length === 0 && root.message.length > 0 && root.markdownProjection.parts.length === 0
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
                    width: content.width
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
            Repeater {
                model: root.previews
                delegate: ReferencePreview {
                    required property var modelData
                    width: content.width
                    reference: modelData
                    onActivated: root.referenceActivated(String(modelData.id))
                }
            }
            Loader {
                objectName: "messageCallLoader"
                active: root.callAction.length > 0
                visible: active
                width: parent.width
                height: item ? item.implicitHeight : 0
                sourceComponent: RowLayout {
                    Button {
                        Layout.fillWidth: true
                        text: root.callAction === "accept" ? qsTr("Accept")
                            : root.callAction === "callback" ? (root.outgoing ? qsTr("Call again") : qsTr("Call back"))
                            : qsTr("Join call")
                        icon.source: "qrc:/sidebar-icons/call-start.svg"
                        onClicked: root.callActionRequested(root.callAction)
                    }
                    Button {
                        visible: root.callAction === "accept"
                        Layout.fillWidth: true
                        text: qsTr("Decline")
                        onClicked: root.callActionRequested("decline")
                    }
                }
            }
            Loader {
                objectName: "messageMeetingLoader"
                active: !!root.ktalk.link
                visible: active
                width: parent.width
                height: item ? item.implicitHeight : 0
                sourceComponent: Column {
                    spacing: 4
                    Label {
                        width: parent.width
                        text: String(root.ktalk.topic || qsTr("KTalk Meeting"))
                        textFormat: Text.PlainText
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                    Label {
                        width: parent.width
                        visible: !!root.ktalk.id
                        text: root.ktalk.personal ? qsTr("Personal Meeting ID (PMI): %1").arg(root.ktalk.id)
                            : qsTr("Meeting ID: %1").arg(root.ktalk.id)
                        textFormat: Text.PlainText
                        color: MobileTheme.secondaryText
                        wrapMode: Text.Wrap
                    }
                    Button {
                        text: qsTr("Join meeting")
                        icon.source: "qrc:/sidebar-icons/call-start.svg"
                        onClicked: root.ktalkMeetingRequested(String(root.ktalk.link))
                    }
                }
            }
            Loader {
                objectName: "messagePollLoader"
                active: !!root.poll.options
                visible: active
                width: parent.width
                height: item ? item.implicitHeight : 0
                sourceComponent: Column {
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
                            MobileTheme.primaryText, MobileTheme.senderText, root.mentionGroups,
                                root.emojiController ? root.emojiController.markdownEmojiRegistry : null,
                                root.emojiController ? root.emojiController.emojiRevision : 0)
                        textFormat: Text.RichText
                        color: MobileTheme.primaryText
                        wrapMode: Text.Wrap
                        onLinkActivated: function(link) { root.activateLink(link) }
                    }
                    Repeater {
                        model: root.poll.options || []
                        delegate: Button {
                            id: pollOption
                            objectName: "inlinePollOption"
                            required property var modelData
                            width: parent.width
                            enabled: root.structuredInteractive && !root.poll.ended && !!modelData.action
                            text: String(modelData.name || "") + (root.poll.ended && modelData.detail ? " · " + modelData.detail : "")
                            ToolTip.visible: hovered && !!modelData.detail && !root.poll.ended
                            ToolTip.text: String(modelData.detail || "")
                            contentItem: Label {
                                objectName: "inlinePollOptionLabel"
                                text: pollOption.text
                                font: pollOption.font
                                textFormat: Text.PlainText
                                color: pollOption.enabled ? MobileTheme.primaryText : MobileTheme.secondaryText
                                wrapMode: Text.Wrap
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: root.structuredActionRequested(String(modelData.action))
                        }
                    }
                    Button {
                        width: parent.width
                        visible: root.structuredInteractive && !root.poll.ended
                        text: qsTr("Poll details")
                        onClicked: root.pollRequested()
                    }
                    Label {
                        visible: !!root.poll.ended
                        text: qsTr("Poll closed")
                        color: MobileTheme.secondaryText
                    }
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
                            MobileTheme.primaryText, MobileTheme.senderText, root.mentionGroups,
                            root.emojiController ? root.emojiController.markdownEmojiRegistry : null,
                            root.emojiController ? root.emojiController.emojiRevision : 0)
                        color: MobileTheme.primaryText
                        wrapMode: Text.Wrap
                        onLinkActivated: function(link) { root.activateLink(link) }
                    }
                    MessageInsetCard {
                        width: parent.width
                        accent: MobileAppearance.structuredCardAccent(
                            String(structuredCard.modelData.color || ""),
                            MobileTheme.accent, MobileTheme.surface)
                        Text {
                            width: parent.width
                            textFormat: Text.RichText
                            text: MobileMarkdown.render(String(structuredCard.modelData.markdown || ""), font,
                                MobileTheme.primaryText, MobileTheme.senderText, root.mentionGroups,
                                root.emojiController ? root.emojiController.markdownEmojiRegistry : null,
                                root.emojiController ? root.emojiController.emojiRevision : 0)
                            color: MobileTheme.primaryText
                            wrapMode: Text.Wrap
                            onLinkActivated: function(link) { root.activateLink(link) }
                        }
                        Repeater {
                            model: structuredCard.modelData.actions || []
                            delegate: Button {
                                required property var modelData
                                width: parent.width
                                enabled: root.structuredInteractive
                                text: String(modelData.name)
                                contentItem: Label {
                                    text: String(modelData.name)
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    color: MobileTheme.primaryText
                                }
                                onClicked: root.structuredActionRequested(String(modelData.id))
                            }
                        }
                    }
                }
            }
            Loader {
                objectName: "messageMediaLoader"
                active: root.galleryMedia.length > 0
                visible: active
                width: Math.min(parent.width, 600)
                height: item ? item.implicitHeight : 0
                sourceComponent: MessageImageGrid {
                    objectName: "messageImageGrid"
                    media: root.galleryMedia
                    uploadLabels: root.uploadLabels
                    uploadProgress: root.uploadProgress
                    service: root.attachmentService
                    imagePreviewsVisible: root.imagePreviewsVisible
                    previewLoadingEnabled: root.previewLoadingEnabled
                    onMediaActivated: function(index) { root.mediaActivated(root.markdownProjection.remaining[index]) }
                    onFileRequested: function(file) { root.fileActivated(file) }
                }
            }
            Repeater {
                model: root.attachments
                delegate: Loader {
                    id: attachment
                    required property var modelData
                    width: content.width
                    height: item ? item.implicitHeight : 0
                    sourceComponent: modelData.audio && root.imagePreviewsVisible ? audioAttachment : fileAttachment
                    Component {
                        id: audioAttachment
                        InlineAudioPlayer {
                            file: attachment.modelData
                            uploadLabel: String(root.uploadLabels[attachment.modelData.id] || "")
                            service: root.attachmentService
                            session: root.audioSession
                            onSaveRequested: root.fileActivated(attachment.modelData)
                        }
                    }
                    Component {
                        id: fileAttachment
                        ItemDelegate {
                            id: fileCard
                            readonly property int percent: Number(root.uploadProgress[attachment.modelData.id] ?? -1)
                            implicitHeight: Math.max(52, implicitContentHeight + topPadding + bottomPadding)
                            enabled: String(attachment.modelData.id || "").length > 0
                            background: Rectangle {
                                radius: 8
                                color: parent.down ? MobileTheme.headerBackground : MobileTheme.surface
                            }
                            contentItem: RowLayout {
                                Image {
                                    Layout.preferredWidth: 22
                                    Layout.preferredHeight: 22
                                    sourceSize: Qt.size(66, 66)
                                    source: "image://sidebar-icons/download/"
                                        + String(MobileTheme.primaryText).substring(1)
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    spacing: 0
                                    Label {
                                        Layout.fillWidth: true
                                        text: String(attachment.modelData.name || qsTr("Attachment"))
                                        textFormat: Text.PlainText
                                        elide: Text.ElideMiddle
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: String(root.uploadLabels[attachment.modelData.id] || qsTr("File"))
                                        elide: Text.ElideRight
                                        color: MobileTheme.secondaryText
                                        font.pixelSize: 12
                                    }
                                    ProgressBar {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 3
                                        visible: fileCard.percent >= 0
                                        from: 0
                                        to: 100
                                        value: Math.max(0, fileCard.percent)
                                    }
                                }
                                ToolButton {
                                    visible: !!attachment.modelData.audio
                                    text: qsTr("Open")
                                    onClicked: root.audioActivated(attachment.modelData)
                                }
                            }
                            onClicked: root.fileActivated(attachment.modelData)
                        }
                    }
                }
            }
            Item {
                id: footerRow
                objectName: "messageFooter"
                readonly property real chipHeight: 28
                readonly property real chipRadius: 9
                readonly property real gap: 4
                readonly property bool hasActions: root.threadAvailable || root.reactions.length > 0
                    || root.reactionInteractive || root.scheduledDeleteAvailable
                property int reactionMetricsRevision: 0
                readonly property real reactionWidth: {
                    // Delegate implicit widths are unconstrained by the flow.
                    // Re-evaluate when a delegate is created or removed.
                    const revision = reactionMetricsRevision
                    let total = 0
                    for (let i = 0; i < reactionRepeater.count; ++i) {
                        const item = reactionRepeater.itemAt(i)
                        total += item ? item.implicitWidth : 40
                    }
                    return total
                }
                readonly property real actionWidth: (root.threadAvailable ? threadButton.width
                    + (root.reactions.length ? gap : 0) : 0)
                    + (root.reactionInteractive ? addReactionButton.width : 0)
                    + reactionWidth
                    + (root.scheduledDeleteAvailable ? scheduledDeleteButton.width : 0)
                    + Math.max(0, root.reactions.length + (root.threadAvailable ? 1 : 0)
                        + (root.reactionInteractive ? 1 : 0)
                        + (root.scheduledDeleteAvailable ? 1 : 0) - 1) * gap
                visible: hasActions || footer.visible
                width: parent.width
                implicitWidth: actionWidth + (footer.visible ? root.timestampWidth + (hasActions ? 6 : 0) : 0)
                implicitHeight: Math.max(reactionFlow.visible ? reactionFlow.implicitHeight : 0,
                                         footer.visible ? footer.implicitHeight : 0)
                height: implicitHeight

                // One flow for the entire action group. Wrap only when the
                // actual bubble is too narrow, reserving room for the timestamp.
                Flow {
                    id: reactionFlow
                    objectName: "reactionFlow"
                    visible: footerRow.hasActions
                    width: Math.max(0, parent.width - (footer.visible ? footer.width + 6 : 0))
                    spacing: footerRow.gap
                    Item {
                        visible: root.threadAvailable
                        width: threadButton.width + (root.reactions.length ? footerRow.gap : 0)
                        height: footerRow.chipHeight
                        ToolButton {
                            id: threadButton
                            objectName: "messageThreadButton"
                            visible: root.threadAvailable
                            width: Math.max(footerRow.chipHeight, implicitWidth)
                            height: footerRow.chipHeight
                            padding: 4
                            focusPolicy: Qt.NoFocus
                            icon.source: "qrc:/sidebar-icons/message-balloon.svg"
                            icon.width: 18
                            icon.height: 18
                            icon.color: MobileTheme.secondaryText
                            display: AbstractButton.TextBesideIcon
                            text: root.replyCount > 0 ? String(root.replyCount) : ""
                            font.pixelSize: 13
                            palette.buttonText: MobileTheme.primaryText
                            Accessible.name: root.replyCount > 0
                                ? qsTr("Open thread (%1 replies)").arg(root.replyCount)
                                : qsTr("Reply in thread")
                            background: Rectangle {
                                radius: footerRow.chipRadius
                                color: root.replyCount > 0 || threadButton.down ? MobileTheme.surface : "transparent"
                            }
                            onClicked: root.threadRequested()
                        }
                    }
                    Repeater {
                        id: reactionRepeater
                        model: root.reactions
                        onItemAdded: footerRow.reactionMetricsRevision++
                        onItemRemoved: footerRow.reactionMetricsRevision++
                        delegate: ToolButton {
                            id: chip
                            required property var modelData
                            objectName: "messageReactionChip"
                            height: footerRow.chipHeight
                            width: Math.min(implicitWidth, reactionFlow.width)
                            padding: 4
                            focusPolicy: Qt.NoFocus
                            Accessible.name: String(modelData.name) + " · " + String(modelData.count)
                            onClicked: {
                                root.consumeActionTap()
                                if (root.reactionInteractive) root.reactionActivated(String(modelData.name))
                            }
                            onPressAndHold: {
                                root.consumeActionTap()
                                root.reactionDetailsRequested(String(modelData.name))
                            }
                            background: Rectangle {
                                radius: footerRow.chipRadius
                                color: chip.modelData.mine ? MobileTheme.accent : MobileTheme.surface
                            }
                            contentItem: RowLayout {
                                spacing: 3
                                EmojiGlyph {
                                    Layout.preferredWidth: Math.min(64, implicitWidth)
                                    Layout.preferredHeight: 20
                                    glyphExtent: 20
                                    presentation: root.emojiController
                                        ? root.emojiController.emojiPresentation(String(chip.modelData.name),
                                            root.emojiController.emojiRevision)
                                        : ({ name: chip.modelData.name, glyph: ":" + chip.modelData.name + ":" })
                                }
                                Label {
                                    text: String(chip.modelData.count)
                                    font.pixelSize: 13
                                    color: MobileTheme.primaryText
                                }
                            }
                        }
                    }
                    ToolButton {
                        id: scheduledDeleteButton
                        objectName: "scheduledDeleteButton"
                        visible: root.scheduledDeleteAvailable
                        enabled: root.scheduledDeleteEnabled
                        width: footerRow.chipHeight
                        height: footerRow.chipHeight
                        padding: 4
                        focusPolicy: Qt.NoFocus
                        icon.source: "qrc:/sidebar-icons/trash.svg"
                        icon.width: 18
                        icon.height: 18
                        icon.color: MobileTheme.secondaryText
                        Accessible.name: qsTr("Delete scheduled message")
                        background: Rectangle {
                            radius: footerRow.chipRadius
                            color: scheduledDeleteButton.down ? MobileTheme.surface : "transparent"
                        }
                        onClicked: root.scheduledDeleteRequested()
                    }
                    ToolButton {
                        id: addReactionButton
                        objectName: "messageAddReactionButton"
                        visible: root.reactionInteractive
                        width: footerRow.chipHeight
                        height: footerRow.chipHeight
                        padding: 4
                        focusPolicy: Qt.NoFocus
                        icon.source: "qrc:/sidebar-icons/emoji.svg"
                        icon.width: 20
                        icon.height: 20
                        icon.color: MobileTheme.secondaryText
                        Accessible.name: qsTr("Add reaction")
                        background: Rectangle {
                            radius: footerRow.chipRadius
                            color: addReactionButton.down ? MobileTheme.surface : "transparent"
                        }
                        onClicked: root.addReactionRequested()
                    }
                }
                ToolButton {
                    id: footer
                    objectName: "messageTimestamp"
                    visible: root.timestamp.length > 0 || root.delivery.length > 0 || root.receipt > 0
                    anchors.right: parent.right
                    anchors.rightMargin: root.receipt > 0 ? bubble.bottomInset - bubble.inset : 0
                    anchors.bottom: parent.bottom
                    width: Math.min(root.timestampWidth, Math.max(0, parent.width -
                        (footerRow.hasActions ? Math.min(parent.width * 0.6,
                            (root.threadAvailable ? threadButton.width + footerRow.gap : 0)
                            + (root.reactionInteractive ? addReactionButton.width : 0)
                            + (root.reactions.length ? 40 : 0)
                            + (root.scheduledDeleteAvailable ? scheduledDeleteButton.width : 0)) + 6 : 0)))
                    height: implicitHeight
                    padding: 0
                    focusPolicy: Qt.NoFocus
                    enabled: root.fullTimestamp.length > 0
                    text: (root.fullTimestampVisible && root.fullTimestamp.length ? root.fullTimestamp : root.timestamp)
                        + (root.delivery.length > 0 ? " · " + root.delivery : "")
                    // FontMetrics.capHeight is a C++ API name, not a QML
                    // property. Use a flat capital's ink height on all Qt 6
                    // versions (capitalHeight only exists since Qt 6.9).
                    readonly property int receiptHeight: Math.max(7, Math.round(
                        (receiptFontMetrics.xHeight + receiptFontMetrics.tightBoundingRect("H").height) / 2))
                    readonly property int receiptWidth: Math.round(receiptHeight * 1.62)
                    FontMetrics { id: receiptFontMetrics; font: footer.font }
                    readonly property string receiptDescription: root.receiptReaders.length
                        ? qsTr("Read by: %1").arg(root.receiptReaders.join(", "))
                        : root.receipt === 2 ? qsTr("Conversation viewed by recipient")
                        : root.receipt === 1 ? qsTr("Accepted by server") : ""
                    Accessible.name: (root.fullTimestamp.length ? root.fullTimestamp : text)
                        + (receiptDescription.length ? " · " + receiptDescription : "")
                    ToolTip.visible: root.receipt > 0 && (hovered || pressed)
                    ToolTip.text: receiptDescription
                    ToolTip.delay: 400
                    font.pixelSize: Math.max(10, body.font.pixelSize * 0.8)
                    background: Rectangle { color: "transparent" }
                    contentItem: RowLayout {
                        spacing: 4
                        Text {
                            Layout.fillWidth: true
                            text: footer.text
                            textFormat: Text.PlainText
                            font: footer.font
                            color: MobileTheme.secondaryText
                            horizontalAlignment: Text.AlignRight
                            verticalAlignment: Text.AlignBottom
                            wrapMode: Text.Wrap
                        }
                        Item {
                            visible: root.receipt > 0
                            Layout.minimumWidth: footer.receiptWidth
                            Layout.preferredWidth: footer.receiptWidth
                            Layout.preferredHeight: footer.receiptHeight
                            Layout.alignment: Qt.AlignRight | Qt.AlignBottom
                            ToolButton {
                                objectName: "messageReceiptIndicator"
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                width: root.receipt === 2 ? footer.receiptWidth : Math.round(footer.receiptHeight * 1.17)
                                height: footer.receiptHeight
                                padding: 0
                                focusPolicy: Qt.NoFocus
                                icon.source: root.receipt === 2 ? "qrc:/sidebar-icons/receipt-read.svg"
                                    : "qrc:/sidebar-icons/receipt-sent.svg"
                                icon.width: width
                                icon.height: height
                                icon.color: MobileAppearance.receiptColor(
                                    root.receipt === 2 ? MobileTheme.senderText : MobileTheme.secondaryText,
                                    bubble.color)
                                background: Item {}
                                onClicked: footer.clicked()
                            }
                        }
                    }
                    onClicked: {
                        root.consumeActionTap()
                        if (root.scheduledTimestamp) root.timestampActivated()
                        else root.fullTimestampVisible = !root.fullTimestampVisible
                    }
                }
            }
            Loader {
                objectName: "messageRetryLoader"
                active: root.failed
                visible: active
                height: item ? item.implicitHeight : 0
                sourceComponent: Button {
                    text: qsTr("Retry")
                    onClicked: root.retryRequested()
                }
            }
        }
    }
    Rectangle {
        visible: root.selectionMode && root.selectionEnabled
        x: 7
        y: root.boundaryHeight + Math.max(4, (root.height - root.boundaryHeight - height) / 2)
        width: 24
        height: 24
        radius: width / 2
        border.width: 2
        border.color: root.selected ? MobileTheme.accent : MobileTheme.secondaryText
        color: root.selected ? MobileTheme.accent : "transparent"
        ToolButton {
            anchors.fill: parent
            visible: root.selected
            enabled: false
            padding: 0
            icon.source: Qt.resolvedUrl("icons/check.svg")
            icon.width: 16
            icon.height: 16
            icon.color: MobileTheme.accentText
            background: Item {}
        }
    }
    // During selection, taps anywhere in a row toggle that row, not a
    // link, attachment or reaction. Vertical drags outside the gutter
    // can still be stolen by the surrounding Flickable.
    MouseArea {
        anchors.fill: parent
        z: 10
        enabled: root.selectionMode
        visible: enabled
        onClicked: if (root.selectionEnabled) root.selectionRequested()
    }

}
