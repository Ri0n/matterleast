// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

Popup {
    id: popup
    objectName: "channelBookmarkDialog"
    required property var controller
    required property var bookmarks
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (titleField.choosingEmoji) titleField.choosingEmoji = false
            else popup.close()
        }
    }
    onAboutToHide: titleField.choosingEmoji = false
    property var entry: ({})
    property string mode: "edit"
    property url selected: ""
    property string error: ""
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 420)
    height: Math.min(parent.height - 24, form.implicitHeight + (actions.visible ? actions.implicitHeight : 0) + 44)
    modal: true
    focus: true
    padding: 16
    background: Rectangle { radius: 12; color: MobileTheme.surface }

    function edit(row) {
        entry = row
        selected = ""
        titleField.text = row.display_name || ""
        urlField.text = row.link_url || ""
        titleField.emoji = row.emoji || ""
        error = ""
        mode = "edit"
        open()
    }
    function manage(row) {
        entry = row
        mode = "manage"
        error = ""
        open()
    }
    Connections {
        target: popup.bookmarks
        function onReset() { picker.close(); popup.close() }
        function onSaved() { popup.close() }
        function onFailed(reason) {
            popup.error = reason
            if (!popup.visible) {
                popup.mode = "error"
                popup.open()
            }
        }
    }
    FileDialog {
        id: picker
        property BackLayer backLayer: BackLayer { surface: picker; visibilityOnly: true }
        fileMode: FileDialog.OpenFile
        onAccepted: {
            popup.selected = selectedFile
            urlField.clear()
            if (!titleField.text.length && selectedFile.toString().startsWith("file:"))
                titleField.text = decodeURIComponent(selectedFile.toString().split("/").pop())
        }
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 12
        ScrollView {
            id: scroller
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: form
                width: scroller.availableWidth
                Label {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    font.bold: true
                    font.pixelSize: 18
                    color: MobileTheme.primaryText
                    text: popup.mode === "delete" ? qsTr("Remove this bookmark for everyone in the channel?")
                        : popup.mode === "manage" ? popup.entry.display_name
                        : popup.mode === "error" ? qsTr("Channel bookmarks")
                        : popup.entry.id ? qsTr("Edit bookmark") : qsTr("Add bookmark")
                }
                Button {
                    Layout.fillWidth: true
                    visible: !titleField.choosingEmoji && popup.mode === "edit" && !popup.entry.id
                    text: qsTr("Create page…")
                    enabled: !popup.bookmarks.busy
                    onClicked: { popup.close(); popup.bookmarks.page.create() }
                }
                EmojiTextField {
                    id: titleField
                    objectName: "bookmarkTitleField"
                    controller: popup.controller
                    enabled: !popup.bookmarks.busy
                    visible: popup.mode === "edit"
                    placeholderText: qsTr("Title")
                }
                TextField {
                    id: urlField
                    Layout.fillWidth: true
                    visible: !titleField.choosingEmoji && popup.mode === "edit" && popup.entry.type !== "file"
                    placeholderText: "https://"
                    inputMethodHints: Qt.ImhUrlCharactersOnly
                    onTextEdited: popup.selected = ""
                }
                Button {
                    Layout.fillWidth: true
                    visible: !titleField.choosingEmoji && popup.mode === "edit" && popup.entry.type !== "link"
                    text: popup.selected.toString().length ? qsTr("Change file…") : qsTr("Choose file…")
                    onClicked: picker.open()
                }
                Label {
                    visible: !titleField.choosingEmoji && popup.mode === "edit" && popup.selected.toString().length > 0
                    Layout.fillWidth: true
                    elide: Text.ElideMiddle
                    color: MobileTheme.secondaryText
                    textFormat: Text.PlainText
                    text: decodeURIComponent(popup.selected.toString().split("/").pop())
                }
                Button {
                    visible: popup.mode === "manage"
                    Layout.fillWidth: true
                    text: qsTr("Edit bookmark")
                    onClicked: popup.edit(popup.entry)
                }
                Button {
                    visible: popup.mode === "manage"
                    Layout.fillWidth: true
                    text: qsTr("Delete…")
                    onClicked: popup.mode = "delete"
                }
                Label {
                    visible: popup.error.length > 0
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    text: popup.error
                    color: MobileTheme.primaryText
                }
            }
        }
        RowLayout {
            id: actions
            visible: !titleField.choosingEmoji
            Layout.alignment: Qt.AlignRight
            Button { text: qsTr("Cancel"); onClicked: popup.close() }
            Button {
                visible: popup.mode === "edit" || popup.mode === "delete"
                enabled: !popup.bookmarks.busy
                text: popup.mode === "delete" ? qsTr("Delete") : qsTr("Save")
                onClicked: {
                    popup.error = ""
                    if (popup.mode === "delete") popup.bookmarks.remove(popup.entry.id)
                    else popup.bookmarks.save(popup.entry.id || "", titleField.text,
                                              urlField.text, titleField.emoji, popup.selected)
                }
            }
        }
    }
}
