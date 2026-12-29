// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

Popup {
    id: popup
    required property var page
    required property var controller
    property BackLayer backLayer: BackLayer { surface: popup }
    property bool editing: false
    property bool loading: false
    modal: true
    focus: true
    anchors.centerIn: parent
    width: Math.min(parent.width - 12, 760)
    height: parent.height - 24
    padding: 12
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: MobileTheme.surface; radius: 12 }

    function sync(opening) {
        loading = true
        titleField.text = page.title
        editor.text = page.text
        editing = page.creating || (!opening && page.dirty)
        loading = false
    }
    function updateDraft() {
        if (!loading && visible) page.edit(titleField.text, editor.text)
    }
    Connections {
        target: popup.page
        function onOpened() { popup.sync(true); popup.open() }
        function onClosed() { popup.close() }
        function onContentChanged() { if (popup.visible) popup.sync(false) }
    }
    onClosed: {
        saveDialog.close()
        discardDialog.close()
        page.close()
        editor.clear()
        titleField.clear()
    }
    FileDialog {
        id: saveDialog
        property BackLayer backLayer: BackLayer { surface: saveDialog; visibilityOnly: true }
        fileMode: FileDialog.SaveFile
        defaultSuffix: "md"
        onAccepted: popup.page.exportTo(selectedFile)
    }
    Popup {
        id: discardDialog
        property BackLayer backLayer: BackLayer { surface: discardDialog }
        modal: true
        anchors.centerIn: parent
        width: parent.width
        ColumnLayout {
            width: discardDialog.availableWidth
            Label {
                text: qsTr("Discard your local changes?")
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            RowLayout {
                Button { text: qsTr("Cancel"); onClicked: discardDialog.close() }
                Button { text: qsTr("Discard"); onClicked: { popup.page.discard(); discardDialog.close() } }
            }
        }
    }
    ColumnLayout {
        anchors.fill: parent
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: MobileTheme.primaryText
                font.bold: true
                text: popup.page.creating ? qsTr("Create page") : popup.page.title
            }
            Button { text: qsTr("Close"); enabled: !popup.page.busy; onClicked: popup.close() }
        }
        TextField {
            id: titleField
            Layout.fillWidth: true
            visible: popup.page.creating
            readOnly: popup.page.busy
            placeholderText: qsTr("Title")
            onTextEdited: popup.updateDraft()
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: MobileTheme.primaryText
            text: popup.page.notice
        }
        ScrollView {
            visible: popup.editing
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            TextArea {
                id: editor
                readOnly: popup.page.busy
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                placeholderText: qsTr("Write in Markdown…")
                onTextChanged: popup.updateDraft()
            }
        }
        ScrollView {
            id: viewer
            visible: !popup.editing
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            MessageMarkdownBody {
                width: viewer.availableWidth
                message: popup.editing || !popup.visible ? "" : editor.text
                channelId: popup.controller.channelId
                emojiController: popup.controller
                onActivateLink: function(link) {
                    if (link.startsWith("mattermost-hashtag:"))
                        popup.controller.openHashtagSearch(link)
                    else
                        popup.controller.openMentionLink(channelId, link)
                }
            }
        }
        BackComboBox {
            Layout.fillWidth: true
            visible: popup.page.history.length > 0
            enabled: !popup.page.busy
            model: popup.page.history
            displayText: qsTr("Local history")
            onActivated: index => popup.page.restore(index)
        }
        Flow {
            Layout.fillWidth: true
            spacing: 4
            Button {
                text: popup.editing ? qsTr("Preview") : qsTr("Edit")
                onClicked: { Qt.inputMethod.commit(); popup.editing = !popup.editing }
            }
            Button {
                enabled: !popup.page.busy && (popup.page.dirty || popup.page.notice.length > 0)
                text: popup.page.dirty ? qsTr("Save") : qsTr("Refresh")
                onClicked: { Qt.inputMethod.commit(); popup.page.save() }
            }
            Button { text: qsTr("Export…"); onClicked: saveDialog.open() }
            Button {
                visible: popup.page.dirty
                enabled: !popup.page.busy
                text: qsTr("Discard")
                onClicked: discardDialog.open()
            }
        }
    }
}
