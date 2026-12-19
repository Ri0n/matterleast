// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "postActionsPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.submitting)
                return
            if (popup.mode === "actions" || popup.mode === "react") {
                popup.close()
            } else {
                if (popup.mode === "forward") {
                    forwardSearchTimer.stop()
                    popup.controller.abandonForward(popup.details.context)
                    popup.remoteForwardRows = []
                    popup.forwardState = ({})
                }
                popup.error = ""
                popup.mode = "actions"
            }
        }
    }
    required property var controller
    property string key: ""
    property var details: ({})
    property string conversation: ""
    property string mode: "actions"
    signal quoteSelected(string quote, string destination)
    property bool submitting: false
    property string error: ""
    property var forwardState: ({})
    property string forwardTarget: ""
    property var remoteForwardRows: []
    function filteredDestinations(term) {
        const rows = forwardState.destinations || []
        const filtered = []
        const needle = term.trim().toLowerCase()
        for (let i = 0; i < rows.length; ++i) {
            if (!needle.length || String(rows[i].search).toLowerCase().indexOf(needle) >= 0)
                filtered.push(rows[i])
        }
        return filtered.concat(remoteForwardRows)
    }
    function updateForwardTarget() {
        const rows = filteredDestinations(forwardFilter.text)
        if (!rows.some(row => row.id === forwardTarget))
            forwardTarget = rows.length ? rows[0].id : ""
    }
    Timer {
        id: forwardSearchTimer
        interval: 250
        onTriggered: if (popup.opened && popup.mode === "forward" && !popup.submitting)
            popup.controller.searchForwardUsers(popup.details.context, forwardFilter.text)
    }
    function openForward() {
        const state = controller.beginForward(key, details.context)
        if (state.destinations === undefined) {
            error = qsTr("No forwarding destination is available.")
            return
        }
        forwardState = state
        forwardFilter.text = ""
        forwardComment.text = ""
        remoteForwardRows = []
        forwardTarget = state.destinations.length ? state.destinations[0].id : ""
        forwardPermalink.checked = state.canPermalink && state.usePermalink
        error = ""
        mode = "forward"
    }
    function prepareFollow() {
        if (mode === "actions" && details.follow === true)
            controller.preparePostThreadFollow(key, details.context)
    }
    onAboutToShow: prepareFollow()
    // Let the Column settle before positioning the scroll view. Submenus start at the top.
    function positionMenu() {
        if (!opened) return
        const view = scroll.contentItem
        view.contentY = view.originY + (mode === "actions" ? Math.max(0, content.height - view.height) : 0)
    }
    onOpened: Qt.callLater(positionMenu)
    onModeChanged: if (opened) {
        prepareFollow()
        Qt.callLater(positionMenu)
    }
    onClosed: {
        controller.closePostThreadFollow()
        forwardSearchTimer.stop()
        controller.abandonForward(details.context || "")
        remoteForwardRows = []
        forwardState = ({})
    }
    function currentConversation() {
        return controller.accountId + "/" + controller.channelId + "/" + controller.rootId
    }
    function sameConversation() { return currentConversation() === conversation }
    function openFor(postId, initialMode) {
        let info = controller.postActionDetails(postId)
        if (info.context === undefined || (initialMode === "react" && info.online !== true)
            || (initialMode === "delete" && (info.online !== true || info.own !== true)))
            return
        key = postId
        details = info
        conversation = currentConversation()
        mode = initialMode || "actions"
        submitting = false
        error = ""
        open()
    }
    function acceptQuoteSelection() {
        if (!sameConversation()) { close(); return }
        const quote = controller.selectionQuote(key, details.context, selectionText.selectedText)
        if (!quote.length) {
            error = qsTr("Message is no longer available for this action.")
            return
        }
        const destination = String(controller.composerDraft.context)
        close()
        quoteSelected(quote, destination)
    }
    function invoke(action, value) {
        if (!sameConversation()) { close(); return }
        if (controller.performPostAction(key, details.context, action, value || ""))
            close()
        else
            error = qsTr("Message is no longer available for this action.")
    }
    property real keyboardInset: 0
    readonly property real usableHeight: Math.max(0, parent.height - keyboardInset)
    x: Math.round((parent.width - width) / 2)
    y: mode === "actions" ? usableHeight - height - 12 : Math.round((usableHeight - height) / 2)
    width: Math.min(340, parent.width - 24)
    height: Math.min(Math.max(0, usableHeight - 24), content.implicitHeight + 20)
    padding: 10
    modal: true
    focus: true
    closePolicy: submitting ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    Connections {
        target: popup.controller
        function onForwardUsersFound(context, term, rows) {
            if (!popup.opened || popup.mode !== "forward" || popup.submitting
                || popup.details.context !== context || forwardFilter.text !== term)
                return
            popup.remoteForwardRows = rows
            popup.updateForwardTarget()
        }
        function onForwardFinished(context, success, message) {
            if (!popup.opened || popup.mode !== "forward" || popup.details.context !== context)
                return
            popup.submitting = false
            if (success)
                popup.close()
            else
                popup.error = message || qsTr("The message could not be forwarded.")
        }

    }
    // The same controls are used for all message actions. Only implemented
    // actions are offered; own-post actions are checked again by C++.
    component ActionRow: ItemDelegate {
        width: content.width
        height: 48
        font.pixelSize: 16
        leftPadding: 12
        rightPadding: 12
        icon.width: 22
        icon.height: 22
        icon.color: MobileTheme.secondaryText
        background: Rectangle {
            radius: 8
            color: parent.down ? MobileTheme.headerBackground : "transparent"
        }
    }
    Connections {
        target: popup.controller.postThreadFollow
        function onFailed() {
            if (popup.opened)
                popup.error = qsTr("Could not change thread subscription.")
        }
    }
    component ThreadFollowRow: ActionRow {
        readonly property var subscription: popup.controller.postThreadFollow
        visible: popup.details.follow === true
        enabled: subscription.canToggle
        text: subscription.loading ? qsTr("Checking thread subscription…")
            : !subscription.known ? qsTr("Thread subscription unavailable")
            : subscription.following ? qsTr("Unfollow thread") : qsTr("Follow thread")
        icon.source: subscription.following ? "qrc:/sidebar-icons/bell-filled.svg"
                                            : "qrc:/sidebar-icons/bell.svg"
        icon.color: enabled ? MobileTheme.secondaryText : MobileTheme.placeholderText
        onClicked: {
            popup.error = ""
            if (!popup.sameConversation()) {
                popup.close()
                return
            }
            if (!popup.controller.togglePostThreadFollow(popup.key, popup.details.context))
                popup.error = qsTr("Message is no longer available for this action.")
        }
    }
    contentItem: MobileScrollView {
        id: scroll
        onHeightChanged: if (popup.opened && popup.mode === "actions") Qt.callLater(popup.positionMenu)
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        Column {
            id: content
            width: popup.availableWidth
            spacing: 4
            Column {
                width: parent.width
                visible: popup.mode === "selectText"
                spacing: 8
                Label {
                    width: parent.width
                    text: qsTr("Select the text to quote")
                    color: MobileTheme.secondaryText
                    wrapMode: Text.Wrap
                }
                MobileScrollView {
                    width: parent.width
                    height: Math.min(260, Math.max(80, selectionText.implicitHeight))
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    TextArea {
                        id: selectionText
                        objectName: "messageSelectionText"
                        width: parent.width
                        text: popup.mode === "selectText" ? String(popup.details.message || "") : ""
                        textFormat: TextEdit.MarkdownText
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        color: MobileTheme.primaryText
                        font: MobileTheme.customChatFont ? MobileTheme.chatFont : Qt.font({pixelSize: 16})
                        background: Item {}
                        // Qt Quick selectByMouse does not select on a touch
                        // screen. In this explicit selection surface, a drag
                        // selects text instead of activating the message.
                        DragHandler {
                            id: touchSelection
                            target: null
                            acceptedDevices: PointerDevice.TouchScreen
                            property int anchor: 0
                            onActiveChanged: {
                                if (active) {
                                    anchor = selectionText.positionAt(centroid.pressPosition.x, centroid.pressPosition.y)
                                    selectionText.select(anchor, anchor)
                                }
                            }
                            onActiveTranslationChanged: {
                                if (active)
                                    selectionText.select(anchor, selectionText.positionAt(centroid.position.x, centroid.position.y))
                            }
                        }
                    }
                }
                RowLayout {
                    width: parent.width
                    Button {
                        Layout.fillWidth: true
                        text: qsTr("Copy")
                        enabled: selectionText.selectedText.length > 0
                        onClicked: selectionText.copy()
                    }
                    Button {
                        objectName: "quoteMessageSelectionButton"
                        Layout.fillWidth: true
                        text: qsTr("Quote")
                        icon.source: Qt.resolvedUrl("icons/reply.svg")
                        enabled: selectionText.selectedText.trim().length > 0
                        onClicked: popup.acceptQuoteSelection()
                    }
                }
                Button {
                    width: parent.width
                    text: qsTr("Back")
                    onClicked: popup.mode = "actions"
                }
            }
            PostTimePanel {
                id: reminderPanel
                width: parent.width
                visible: popup.mode === "remind"
                onCancelled: popup.mode = "actions"
                onChosen: function(value) {
                    if (!popup.sameConversation()) { popup.close(); return }
                    if (popup.controller.performPostAction(popup.key, popup.details.context, "remind", value))
                        popup.close()
                    else
                        error = qsTr("Choose a future date and time.")
                }
            }
            Column {
                width: parent.width
                visible: popup.mode === "actions"
                ActionRow {
                    objectName: "removePostAction"
                    visible: popup.details.online === true && popup.details.own === true
                    text: qsTr("Delete")
                    icon.source: "qrc:/sidebar-icons/trash.svg"
                    onClicked: popup.mode = "delete"
                }
                ActionRow {
                    text: qsTr("Copy message")
                    icon.source: "qrc:/sidebar-icons/copy.svg"
                    onClicked: popup.invoke("copy")
                }
                ActionRow {
                    objectName: "selectMessageTextAction"
                    visible: popup.details.quote === true && String(popup.details.message || "").trim().length > 0
                    text: qsTr("Select text")
                    icon.source: "qrc:/sidebar-icons/copy.svg"
                    onClicked: {
                        popup.mode = "selectText"
                        selectionText.select(0, 0)
                        selectionText.forceActiveFocus()
                    }
                }
                ActionRow {
                    visible: popup.details.thread === true
                    text: qsTr("Reply in thread")
                    icon.source: "image://sidebar-icons/thread/b7ced9"
                    onClicked: popup.invoke("thread")
                }
                ActionRow {
                    visible: popup.details.reminder === true
                    text: qsTr("Remind me")
                    icon.source: Qt.resolvedUrl("icons/clock.svg")
                    onClicked: { reminderPanel.reset(); popup.mode = "remind" }
                }
                ActionRow {
                    visible: popup.details.online === true
                    text: popup.details.pinned ? qsTr("Unpin message") : qsTr("Pin message")
                    icon.source: "qrc:/sidebar-icons/pin.svg"
                    onClicked: popup.invoke("pin")
                }
                ActionRow {
                    visible: popup.details.online === true
                    text: qsTr("Mark as unread")
                    icon.source: "qrc:/sidebar-icons/unread.svg"
                    onClicked: popup.invoke("unread")
                }
                ActionRow {
                    visible: popup.details.edit === true
                    text: qsTr("Edit")
                    icon.source: "qrc:/sidebar-icons/edit.svg"
                    onClicked: popup.invoke("edit")
                }
                Rectangle {
                    visible: popup.details.online === true || popup.details.quote === true
                    width: parent.width
                    height: 1
                    color: MobileTheme.divider
                }
                ThreadFollowRow { objectName: "followPostAction" }
                ActionRow {
                    objectName: "savePostAction"
                    visible: popup.details.online === true
                    text: popup.details.saved ? qsTr("Remove from saved") : qsTr("Save message")
                    icon.source: "qrc:/sidebar-icons/bookmark.svg"
                    onClicked: popup.invoke("save")
                }
                ActionRow {
                    objectName: "forwardPostAction"
                    visible: popup.details.online === true
                    text: qsTr("Forward message")
                    icon.source: Qt.resolvedUrl("icons/forward.svg")
                    onClicked: popup.openForward()
                }
                ActionRow {
                    objectName: "linkPostAction"
                    visible: popup.details.online === true
                    text: qsTr("Copy message link")
                    icon.source: "qrc:/sidebar-icons/link.svg"
                    onClicked: popup.invoke("link")
                }
                ActionRow {
                    objectName: "quotePostAction"
                    visible: popup.details.quote === true
                    text: qsTr("Quote message")
                    icon.source: Qt.resolvedUrl("icons/reply.svg")
                    onClicked: popup.invoke("quote")
                }
            }
            Column {
                width: parent.width
                spacing: 6
                visible: popup.mode === "forward"
                Label {
                    width: parent.width
                    text: qsTr("Forward to")
                    font.bold: true
                    font.pixelSize: 18
                }
                Label {
                    width: parent.width
                    visible: popup.forwardState.publicSource === false
                    text: qsTr("Private messages can only be forwarded within their original conversation.")
                    wrapMode: Text.WordWrap
                }
                TextField {
                    id: forwardFilter
                    width: parent.width
                    visible: popup.forwardState.publicSource === true
                    enabled: !popup.submitting
                    placeholderText: qsTr("Filter conversations")
                    onTextChanged: {
                        popup.remoteForwardRows = []
                        popup.updateForwardTarget()
                        // Immediately invalidate any previous server request, then debounce.
                        forwardSearchTimer.stop()
                        if (popup.mode === "forward" && !popup.submitting) {
                            popup.controller.searchForwardUsers(popup.details.context, "")
                            if (text.trim().length >= 2)
                                forwardSearchTimer.restart()
                        }
                    }
                }
                ListView {
                    maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                    flickDeceleration: MobileTheme.flickDeceleration
                    id: destinations
                    width: parent.width
                    height: Math.min(220, count * 44)
                    clip: true
                    reuseItems: true
                    model: popup.mode === "forward" ? popup.filteredDestinations(forwardFilter.text) : []
                    delegate: ItemDelegate {
                        required property var modelData
                        width: destinations.width
                        height: 44
                        text: String(modelData.label)
                        highlighted: popup.forwardTarget === modelData.id
                        enabled: !popup.submitting
                        onClicked: popup.forwardTarget = modelData.id
                    }
                    ScrollBar.vertical: ScrollBar {}
                }
                Label {
                    width: parent.width
                    text: popup.forwardState.preview || ""
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    maximumLineCount: 3
                    elide: Text.ElideRight
                    color: MobileTheme.secondaryText
                }
                TextArea {
                    id: forwardComment
                    width: parent.width
                    height: 72
                    enabled: !popup.submitting
                    placeholderText: qsTr("Comment (optional)")
                    wrapMode: TextEdit.Wrap
                }
                CheckBox {
                    id: forwardPermalink
                    width: parent.width
                    text: qsTr("Forward as permalink")
                    enabled: !popup.submitting && popup.forwardState.canPermalink === true
                             && popup.forwardState.hasAttachments !== true
                }
                Label {
                    width: parent.width
                    visible: popup.forwardState.hasAttachments === true && popup.forwardState.canPermalink !== true
                    text: qsTr("A message with attachments requires a valid permalink.")
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    width: parent.width
                    Button {
                        text: qsTr("Cancel")
                        enabled: !popup.submitting
                        onClicked: {
                            forwardSearchTimer.stop()
                            popup.controller.abandonForward(popup.details.context)
                            popup.remoteForwardRows = []
                            popup.mode = "actions"
                        }
                    }
                    Item { Layout.fillWidth: true }
                    Button {
                        text: popup.submitting ? qsTr("Forwarding…") : qsTr("Forward")
                        enabled: !popup.submitting && popup.forwardTarget.length > 0
                            && (forwardPermalink.checked ? popup.forwardState.canPermalink === true
                                                         : popup.forwardState.hasAttachments !== true)
                        onClicked: {
                            popup.error = ""
                            popup.submitting = true
                            if (!popup.controller.submitForward(popup.details.context, popup.forwardTarget,
                                    forwardComment.text, forwardPermalink.checked)) {
                                popup.submitting = false
                                popup.error = qsTr("Forwarding destination is no longer available.")
                            }
                        }
                    }
                }
            }
            Column {
                id: reactionPanel
                width: parent.width
                visible: popup.mode === "react"
                Flow {
                    width: parent.width
                    spacing: 4
                    Repeater {
                        model: popup.opened && reactionPanel.visible
                            ? popup.controller.rankedReactions(popup.controller.emojiRevision) : []
                        delegate: ToolButton {
                            required property var modelData
                            width: 44
                            height: 44
                            Accessible.name: String(modelData.name)
                            contentItem: EmojiGlyph {
                                presentation: modelData
                                rasterizeUnicode: true
                            }
                            onClicked: popup.invoke("react", String(modelData.name))
                        }
                    }
                }
                MobileEmojiPicker {
                    width: parent.width
                    active: popup.opened && reactionPanel.visible
                    controller: popup.controller
                    onPicked: function(name) { popup.invoke("react", name) }
                    onCancelled: popup.close()
                }
            }
            Column {
                width: parent.width
                spacing: 12
                visible: popup.mode === "delete"
                Label {
                    width: parent.width
                    text: qsTr("Delete this message?")
                    wrapMode: Text.WordWrap
                    font.bold: true
                    font.pixelSize: 18
                }
                RowLayout {
                    width: parent.width
                    Button { text: qsTr("Cancel"); onClicked: popup.close() }
                    Item { Layout.fillWidth: true }
                    Button { text: qsTr("Delete"); onClicked: popup.invoke("delete") }
                }
            }
            Label {
                visible: popup.error.length > 0
                width: parent.width
                text: popup.error
                wrapMode: Text.WordWrap
            }
        }
    }
}
