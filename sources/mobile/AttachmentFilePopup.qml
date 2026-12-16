// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "attachmentFilePopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
    }
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 420)
    modal: true
    focus: true
    padding: 16
    property var service: null
    property var file: ({})
    property string feedback: ""
    function showFile(owner, selected) {
        if (!owner || !selected || !selected.id)
            return
        service = owner
        file = selected
        feedback = ""
        open()
    }
    onClosed: { saveDialog.close(); textViewer.close(); file = ({}); service = null }
    function saveAs() {
        saveDialog.originalId = transfer.fileId
        saveDialog.originalSource = String(transfer.source)
        saveDialog.originalOwner = popup.service
        saveDialog.selectedFile = transfer.suggestedSaveUrl()
        saveDialog.open()
    }
    contentItem: ColumnLayout {
        spacing: 10
        MobileFileSource {
            id: transfer
            service: popup.service
            fileId: popup.file.id || ""
            fileName: popup.file.name || ""
            fileSize: popup.file.size === undefined ? -1 : popup.file.size
            onSaved: function(error) { popup.feedback = error || qsTr("Attachment saved") }
        }
        Label {
            Layout.fillWidth: true
            text: popup.file.name || qsTr("Attachment")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.bold: true
        }
        ProgressBar {
            Layout.fillWidth: true
            visible: transfer.loading
            value: transfer.progress
            indeterminate: transfer.progress === 0
        }
        Label {
            Layout.fillWidth: true
            text: transfer.error || popup.feedback
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: qsTr("Close"); onClicked: popup.close() }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Retry")
                visible: transfer.error.length > 0
                enabled: !transfer.loading && !transfer.saving
                onClicked: transfer.retry()
            }
            Button {
                text: qsTr("Open")
                enabled: String(transfer.source).length > 0 && !transfer.loading && !transfer.saving
                onClicked: {
                    const preview = transfer.textPreview(String(popup.file.mimeType || popup.file.mime_type || ""))
                    if (preview.text !== undefined) {
                        textViewer.body = preview.text
                        textViewer.open()
                    } else if (!transfer.openExternal()) {
                        popup.feedback = qsTr("No application could open this attachment.")
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            enabled: String(transfer.source).length > 0 && !transfer.loading && !transfer.saving
            Button {
                Layout.fillWidth: true
                visible: transfer.defaultSaveAvailable
                text: transfer.saving ? qsTr("Saving…") : qsTr("Save")
                onClicked: if (!transfer.saveDefault()) popup.saveAs()
            }
            Button {
                Layout.fillWidth: true
                text: transfer.saving ? qsTr("Saving…") : qsTr("Save as…")
                onClicked: popup.saveAs()
            }
        }
        Dialog {
            id: textViewer
            popupType: Popup.Item
            property BackLayer backLayer: BackLayer { surface: textViewer }
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: Math.min(parent.width - 16, 800)
            height: Math.min(parent.height - 24, 600)
            title: String(popup.file.name || "")
            property string body: ""
            modal: true
            standardButtons: Dialog.Close
            onClosed: body = ""
            contentItem: ScrollView {
                TextArea {
                    text: textViewer.body
                    readOnly: true
                    textFormat: TextEdit.PlainText
                    font.family: "monospace"
                    wrapMode: TextEdit.NoWrap
                }
            }
        }
        FileDialog {
            id: saveDialog
            property BackLayer backLayer: BackLayer { surface: saveDialog; visibilityOnly: true }
            title: qsTr("Save attachment")
            fileMode: FileDialog.SaveFile
            property string originalId: ""
            property string originalSource: ""
            property var originalOwner: null
            onAccepted: {
                if (popup.opened && originalId === transfer.fileId && originalOwner === popup.service
                    && originalSource === String(transfer.source) && !transfer.saveAs(selectedFile))
                    popup.feedback = qsTr("Cannot save to this destination.")
                originalOwner = null
            }
            onRejected: originalOwner = null
        }
    }
}
