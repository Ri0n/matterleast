// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    required property var controller
    property string key: ""
    property var details: ({})
    property string conversation: ""
    property string mode: "actions"
    property bool submitting: false
    property string error: ""
    function currentConversation() {
        return controller.accountId + "/" + controller.channelId + "/" + controller.rootId
    }
    function sameConversation() { return currentConversation() === conversation }
    function openFor(postId) {
        let info = controller.postActionDetails(postId)
        if (info.context === undefined)
            return
        key = postId
        details = info
        conversation = currentConversation()
        mode = "actions"
        submitting = false
        error = ""
        open()
    }
    function invoke(action, value) {
        if (!sameConversation()) { close(); return }
        if (controller.performPostAction(key, details.context, action, value || ""))
            close()
        else
            error = qsTr("Message is no longer available for this action.")
    }
    anchors.centerIn: parent
    width: Math.min(340, parent.width - 24)
    height: Math.min(parent.height - 24, content.implicitHeight + 20)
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
        function onPostEditFinished(key, context, success) {
            if (!popup.opened || popup.key !== key || popup.details.context !== context || !popup.submitting)
                return
            popup.submitting = false
            if (success)
                popup.close()
            else
                popup.error = qsTr("Edit failed. Your text is retained.")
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
    contentItem: ScrollView {
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        Column {
            id: content
            width: popup.availableWidth
            spacing: 4
            Column {
                width: parent.width
                visible: popup.mode === "actions"
                Flow {
                    width: parent.width
                    spacing: 4
                    visible: popup.details.online === true
                    Repeater {
                        model: popup.opened && popup.details.online === true && popup.mode === "actions"
                            ? popup.controller.rankedReactions(popup.controller.emojiRevision) : []
                        delegate: ToolButton {
                            required property var modelData
                            width: 34
                            height: 38
                            Accessible.name: String(modelData.name)
                            contentItem: EmojiGlyph { presentation: modelData }
                            onClicked: popup.invoke("react", String(modelData.name))
                        }
                    }
                }
                ActionRow {
                    visible: popup.details.online === true
                    text: qsTr("Add reaction")
                    onClicked: popup.mode = "react"
                }
                ActionRow {
                    text: qsTr("Copy message")
                    icon.source: "qrc:/sidebar-icons/copy.svg"
                    onClicked: popup.invoke("copy")
                }
                ActionRow {
                    text: qsTr("Quote message")
                    onClicked: popup.invoke("quote")
                }
                ActionRow {
                    visible: popup.details.thread === true
                    text: qsTr("Reply in thread")
                    icon.source: "image://sidebar-icons/thread/b7ced9"
                    onClicked: popup.invoke("thread")
                }
                ActionRow {
                    visible: popup.details.online === true
                    text: qsTr("Copy message link")
                    icon.source: "qrc:/sidebar-icons/link.svg"
                    onClicked: popup.invoke("link")
                }
                ActionRow {
                    visible: popup.details.online === true
                    text: popup.details.saved ? qsTr("Remove from saved") : qsTr("Save message")
                    icon.source: "qrc:/sidebar-icons/bookmark.svg"
                    onClicked: popup.invoke("save")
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
                    visible: popup.details.online === true && popup.details.own === true
                    text: qsTr("Edit")
                    icon.source: "qrc:/sidebar-icons/edit.svg"
                    onClicked: {
                        editText.text = popup.details.message || ""
                        popup.mode = "edit"
                        editText.forceActiveFocus()
                    }
                }
                ActionRow {
                    visible: popup.details.online === true && popup.details.own === true
                    text: qsTr("Delete")
                    icon.source: "qrc:/sidebar-icons/trash.svg"
                    onClicked: popup.mode = "delete"
                }
            }
            MobileEmojiPicker {
                width: parent.width
                visible: popup.mode === "react"
                active: popup.opened && visible
                controller: popup.controller
                onPicked: function(name) { popup.invoke("react", name) }
                onCancelled: popup.mode = "actions"
            }
            Column {
                width: parent.width
                spacing: 8
                visible: popup.mode === "edit"
                Label { text: qsTr("Edit message"); font.bold: true; font.pixelSize: 18 }
                TextArea {
                    id: editText
                    width: parent.width
                    height: Math.max(100, Math.min(240, contentHeight + 24))
                    wrapMode: TextEdit.Wrap
                    enabled: !popup.submitting
                }
                RowLayout {
                    width: parent.width
                    Button { text: qsTr("Cancel"); enabled: !popup.submitting; onClicked: popup.close() }
                    Item { Layout.fillWidth: true }
                    Button {
                        text: popup.submitting ? qsTr("Saving…") : qsTr("Save")
                        enabled: !popup.submitting && editText.text.trim().length > 0
                        onClicked: {
                            popup.error = ""
                            popup.submitting = true
                            if (!popup.controller.performPostAction(popup.key, popup.details.context, "edit", editText.text)) {
                                popup.submitting = false
                                popup.error = qsTr("Message is no longer available for editing.")
                            }
                        }
                    }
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
