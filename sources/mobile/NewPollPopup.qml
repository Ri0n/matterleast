// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "newPollPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (!popup.busy)
                popup.close()
        }
    }
    required property var controller
    property string context: ""
    property string request: ""
    property int serial: 0
    property bool busy: false
    property string error: ""
    readonly property var options: optionsEdit.text.split("\n").map(row => row.trim()).filter(row => row.length)
    function showEditor() {
        context = String(controller.composerDraft.context || "")
        if (!context.length || !controller.canSend)
            return
        request = ""
        busy = false
        error = ""
        question.text = ""
        optionsEdit.text = ""
        anonymous.checked = false
        anonymousCreator.checked = false
        progress.checked = false
        addOptions.checked = false
        votes.value = 1
        open()
    }
    function submit() {
        if (busy)
            return
        busy = true
        error = ""
        request = String(++serial)
        controller.createPoll(context, request, question.text, options, anonymous.checked,
            anonymousCreator.checked, progress.checked, addOptions.checked, votes.value)
    }
    onAboutToHide: request = ""
    Connections {
        target: popup.controller
        function onChannelChanged() {
            if (popup.visible && String(popup.controller.composerDraft.context || "") !== popup.context)
                popup.close()
        }
        function onAccountChanged() { if (popup.visible) popup.close() }
        function onPollCreationFinished(context, request, success, error) {
            if (!popup.visible || popup.context !== context || popup.request !== request)
                return
            popup.busy = false
            if (success)
                popup.close()
            else
                popup.error = error
        }
    }
    anchors.centerIn: parent
    width: Math.min(380, parent.width - 24)
    height: Math.min(parent.height - 24, content.implicitHeight + 24)
    padding: 12
    modal: true
    focus: true
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ScrollView {
        contentWidth: availableWidth
        ColumnLayout {
            id: content
            width: popup.availableWidth
            spacing: 8
            Label { text: qsTr("Create poll"); font.bold: true; font.pixelSize: 20 }
            TextField {
                id: question
                Layout.fillWidth: true
                enabled: !popup.busy
                placeholderText: qsTr("Question")
            }
            TextArea {
                id: optionsEdit
                Layout.fillWidth: true
                Layout.preferredHeight: 120
                enabled: !popup.busy
                placeholderText: qsTr("One answer per line")
                wrapMode: TextEdit.Wrap
            }
            CheckBox { id: anonymous; text: qsTr("Anonymous votes"); enabled: !popup.busy }
            CheckBox { id: anonymousCreator; text: qsTr("Anonymous creator"); enabled: !popup.busy }
            CheckBox { id: progress; text: qsTr("Show progress"); enabled: !popup.busy }
            CheckBox { id: addOptions; text: qsTr("Allow adding options"); enabled: !popup.busy }
            RowLayout {
                Layout.fillWidth: true
                Label { Layout.fillWidth: true; text: qsTr("Maximum votes"); wrapMode: Text.Wrap }
                SpinBox {
                    id: votes
                    from: 0
                    to: Math.max(1, popup.options.length)
                    enabled: !popup.busy
                    textFromValue: function(value, locale) {
                        return value === 0 ? qsTr("Unlimited") : Number(value).toLocaleString(locale, "f", 0)
                    }
                }
            }
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: popup.busy; visible: running }
            Label {
                Layout.fillWidth: true
                visible: popup.error.length > 0
                text: popup.error
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Button { text: qsTr("Close"); onClicked: popup.close() }
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Create")
                    enabled: !popup.busy && question.text.trim().length > 0 && popup.options.length >= 2
                    onClicked: popup.submit()
                }
            }
        }
    }
}
