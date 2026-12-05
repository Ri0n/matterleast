// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "pollPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.confirmingAction.length) {
                popup.confirmingAction = ""
                return
            }
            if (!popup.busy)
                popup.close()
        }
    }
    required property var controller
    property string key: ""
    property string context: ""
    property string request: ""
    property int serial: 0
    property bool busy: false
    property var details: ({})
    property string error: ""
    property string feedback: ""
    property string definitionSignature: ""
    property bool detailsValid: false
    property string confirmingAction: ""
    property string confirmingLabel: ""
    function showPoll(post) {
        const action = controller.postActionDetails(post)
        if (!action.context || !action.online)
            return
        key = post
        context = String(action.context)
        details = ({})
        error = ""
        feedback = ""
        detailsValid = false
        definitionSignature = JSON.stringify(controller.pollDefinition(key, context))
        confirmingAction = ""
        confirmingLabel = ""
        open()
        load()
    }
    function load() {
        request = String(++serial)
        error = ""
        detailsValid = false
        busy = true
        controller.requestPoll(key, context, request)
    }
    function vote(action) {
        if (busy || !detailsValid || controller.postActionPending(key, controller.postActionRevision))
            return
        request = String(++serial)
        error = ""
        feedback = ""
        busy = true
        controller.votePoll(key, context, request, action)
    }
    onAboutToHide: request = ""
    onClosed: { busy = false; details = ({}) }
    Connections {
        target: popup.controller
        function onChannelChanged() {
            if (popup.visible && String(popup.controller.postActionDetails(popup.key).context || "") !== popup.context)
                popup.close()
        }
        function onAccountChanged() { if (popup.visible) popup.close() }
        function onPollDetailsReceived(key, context, request, details, error) {
            if (!popup.visible || popup.key !== key || popup.context !== context || popup.request !== request)
                return
            popup.busy = false
            popup.detailsValid = !!details.options && !error.length
            popup.details = popup.detailsValid ? details : ({})
            popup.definitionSignature = JSON.stringify(popup.controller.pollDefinition(key, context))
            popup.error = error
        }
        function onPollActionFinished(key, context, request, success, management, error) {
            if (!popup.visible || popup.key !== key || popup.context !== context || popup.request !== request)
                return
            popup.busy = false
            if (!success) {
                popup.error = error
                return
            }
            // Management may open another server dialog, or delete the post.
            // A successful HTTP action is not proof of the final mutation.
            if (management) {
                popup.close()
                return
            }
            popup.feedback = qsTr("Vote accepted.")
            popup.load()
        }
        function onPollDefinitionChanged() {
            if (!popup.visible)
                return
            const definition = popup.controller.pollDefinition(popup.key, popup.context)
            if (!definition.options) {
                popup.close()
                return
            }
            const signature = JSON.stringify(definition)
            if (signature === popup.definitionSignature)
                return
            popup.definitionSignature = signature
            popup.detailsValid = false
            popup.confirmingAction = ""
            if (!popup.busy)
                popup.load()
        }
    }
    anchors.centerIn: parent
    width: Math.min(360, parent.width - 24)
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
            Label {
                Layout.fillWidth: true
                text: String(popup.details.title || qsTr("Poll"))
                font.bold: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
            Repeater {
                model: popup.details.options || []
                ItemDelegate {
                    required property var modelData
                    Layout.fillWidth: true
                    enabled: !popup.busy && popup.detailsValid && !popup.details.ended && !!modelData.action
                        && !popup.confirmingAction.length && !popup.controller.postActionPending(popup.key, popup.controller.postActionRevision)
                    contentItem: Label {
                        text: (modelData.selected ? "✓ " : "") + String(modelData.name || "")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: MobileTheme.primaryText
                    }
                    onClicked: {
                        if (modelData.management && modelData.action !== "addOption") {
                            popup.confirmingAction = String(modelData.action)
                            popup.confirmingLabel = String(modelData.name)
                        } else {
                            popup.vote(String(modelData.action))
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: popup.confirmingAction.length > 0
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Confirm: %1?").arg(popup.confirmingLabel)
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }
                Button {
                    text: qsTr("Cancel")
                    onClicked: popup.confirmingAction = ""
                }
                Button {
                    text: qsTr("Confirm")
                    enabled: !popup.busy && popup.detailsValid
                    onClicked: {
                        const action = popup.confirmingAction
                        popup.confirmingAction = ""
                        popup.vote(action)
                    }
                }
            }
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: popup.busy; visible: running }
            Label {
                Layout.fillWidth: true
                visible: popup.feedback.length > 0
                text: popup.feedback
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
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
                Button { text: qsTr("Refresh"); enabled: !popup.busy; onClicked: popup.load() }
            }
        }
    }
}
