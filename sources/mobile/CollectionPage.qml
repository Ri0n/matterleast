// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: page
    required property var controller
    property var audioSession: null
    readonly property var collection: controller.collection
    signal fileRequested(var file)
    signal mediaRequested(var media, int index)
    ChatBackground { anchors.fill: parent }
    ColumnLayout {
        anchors.fill: parent
        spacing: 4
        RowLayout {
            visible: page.collection.mode === 4
            Layout.fillWidth: true
            Layout.margins: 8
            TextField {
                id: search
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                placeholderText: qsTr("Search messages")
                property string committedTerms: page.collection.searchTerms
                onCommittedTermsChanged: text = committedTerms
                Component.onCompleted: text = committedTerms
                onAccepted: page.collection.search(text)
            }
            Button {
                text: qsTr("Search")
                enabled: !page.collection.loading
                onClicked: page.collection.search(search.text)
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            visible: text.length > 0
            text: page.controller.status.length ? page.controller.status : page.collection.status
            wrapMode: Text.WordWrap
            color: MobileTheme.secondaryText
        }
        Button {
            objectName: "collectionRetryButton"
            Layout.alignment: Qt.AlignHCenter
            visible: page.collection.failed && page.collection.online && !page.collection.loading
            text: qsTr("Retry")
            onClicked: page.collection.refresh()
        }
        Button {
            visible: page.collection.scheduledAvailable
            text: qsTr("Scheduled")
            Layout.alignment: Qt.AlignRight
            Layout.rightMargin: 8
            onClicked: page.collection.openScheduled()
        }
        ListView {
            id: results
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: page.collection
            reuseItems: true
            spacing: 4
            delegate: Column {
                id: result
                required property var rowData
                width: results.width
                spacing: 2
                Label {
                    width: parent.width
                    leftPadding: 12
                    rightPadding: 12
                    font.bold: true
                    color: MobileTheme.senderText
                    text: String(result.rowData.origin || "")
                    elide: Text.ElideRight
                    TapHandler { onTapped: page.controller.activateCollectionEntry(result.rowData.key) }
                }
                MessageBubble {
                    width: result.width
                    height: implicitHeight
                    postId: String(result.rowData.key || "")
                    channelId: String(result.rowData.channel || "")
                    outgoing: !!result.rowData.outgoing
                    message: String(result.rowData.message || "")
                    author: String(result.rowData.author || "")
                    showAuthor: true
                    timestamp: String(result.rowData.timestamp || "")
                    fullTimestamp: String(result.rowData.fullTimestamp || "")
                    edited: !!result.rowData.edited
                    priority: String(result.rowData.priority || "")
                    avatarSource: page.controller.avatarSource(String(result.rowData.authorId || ""),
                        String(result.rowData.avatarDigest || ""), page.controller.avatarRevision)
                    media: result.rowData.media || []
                    attachments: result.rowData.attachments || []
                    quote: result.rowData.quote || ({})
                    previews: result.rowData.previews || []
                    structured: result.rowData.structured || []
                    poll: result.rowData.poll || ({})
                    ktalk: result.rowData.ktalk || ({})
                    onKtalkMeetingRequested: function(link) { page.controller.openKTalkMeeting(link) }
                    forwarded: result.rowData.forwarded || ""
                    onReferenceActivated: function(id) { page.controller.openPostReference(result.rowData.key, id) }
                    onHashtagActivated: function(link) { page.controller.openHashtagSearch(link) }
                    onFileActivated: function(file) { page.fileRequested(file) }
                    reactions: result.rowData.reactions || []
                    emojiController: page.controller
                    attachmentService: page.controller.attachmentService
                    audioSession: page.audioSession
                    onActivated: page.controller.activateCollectionEntry(result.rowData.key)
                    onActionsRequested: {
                        if (page.collection.mode === 1 || page.collection.mode === 5) {
                            savedMenu.postKey = result.rowData.key
                            savedMenu.open()
                        }
                    }
                    onMediaActivated: function(index) { page.mediaRequested(media, index) }
                    onAudioActivated: function(file) { page.mediaRequested([file], 0) }
                }
            }
            onMovementEnded: {
                if (atYEnd && page.collection.canLoad)
                    page.collection.loadMore()
            }
            ScrollBar.vertical: ScrollBar {}
        }
        Button {
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: 8
            visible: page.collection.canLoad
            text: qsTr("Load more")
            onClicked: page.collection.loadMore()
        }
    }
    Popup {
        id: scheduledPopup
        objectName: "scheduledPostsPopup"
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(480, parent.width - 20)
        height: Math.min(620, parent.height - 24)
        modal: true
        focus: true
        property BackLayer backLayer: BackLayer { surface: scheduledPopup }
        property string editingId: ""
        property string deleteId: ""
        function syncOpen() {
            if (page.collection.scheduledOpen && !visible) {
                editingId = ""
                deleteId = ""
                open()
            }
        }
        Component.onCompleted: syncOpen()
        onClosed: page.collection.closeScheduled()
        background: Rectangle { color: MobileTheme.surface; radius: 12; border.color: MobileTheme.divider }
        Connections {
            target: page.collection
            function onChanged() {
                if (scheduledPopup.opened && !page.collection.scheduledAvailable)
                    scheduledPopup.close()
            }
            function onScheduledChanged() { scheduledPopup.syncOpen() }
            function onScheduledMutationFinished(success) {
                if (success) {
                    scheduledPopup.editingId = ""
                    scheduledPopup.deleteId = ""
                }
            }
        }
        contentItem: ColumnLayout {
            Label { Layout.fillWidth: true; text: qsTr("Scheduled messages"); font.bold: true; font.pixelSize: 20 }
            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: page.collection.scheduledError
                wrapMode: Text.Wrap
                color: MobileTheme.primaryText
            }
            BusyIndicator {
                Layout.alignment: Qt.AlignHCenter
                running: page.collection.scheduledBusy
                visible: running
                Layout.preferredHeight: 32
            }
            ListView {
                id: scheduledList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                visible: !scheduledPopup.editingId.length && !scheduledPopup.deleteId.length
                model: page.collection.scheduledRows
                spacing: 8
                delegate: ColumnLayout {
                    required property var modelData
                    width: scheduledList.width
                    Label { Layout.fillWidth: true; text: modelData.originLabel + " · " + modelData.timeLabel; wrapMode: Text.Wrap; font.bold: true }
                    Label {
                        Layout.fillWidth: true
                        text: String(modelData.message || "")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        text: modelData.error_code ? qsTr("Failed: %1").arg(modelData.error_code) : ""
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        Button {
                            enabled: !page.collection.scheduledBusy
                            text: qsTr("Edit…")
                            onClicked: {
                                scheduledPopup.editingId = String(modelData.id)
                                scheduledText.text = String(modelData.message || "")
                                scheduledTime.reset(Number(modelData.scheduled_at))
                            }
                        }
                        Button {
                            enabled: !page.collection.scheduledBusy
                            text: qsTr("Cancel message…")
                            onClicked: scheduledPopup.deleteId = String(modelData.id)
                        }
                    }
                }
                ScrollBar.vertical: ScrollBar {}
            }
            Label {
                visible: scheduledList.visible && !page.collection.scheduledBusy
                    && !page.collection.scheduledRows.length && !page.collection.scheduledError.length
                text: qsTr("No scheduled messages")
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: scheduledPopup.editingId.length > 0
                clip: true
                contentWidth: availableWidth
                ColumnLayout {
                    width: parent.width
                    TextArea {
                        id: scheduledText
                        Layout.fillWidth: true
                        Layout.preferredHeight: 100
                        wrapMode: TextEdit.Wrap
                        readOnly: page.collection.scheduledBusy
                    }
                    PostTimePanel {
                        id: scheduledTime
                        Layout.fillWidth: true
                        enabled: !page.collection.scheduledBusy
                        schedule: true
                        onCancelled: scheduledPopup.editingId = ""
                        onChosen: function(value) {
                            if (!page.collection.editScheduled(scheduledPopup.editingId, scheduledText.text, value))
                                error = qsTr("Choose a valid future time.")
                        }
                    }
                }
            }
            ColumnLayout {
                visible: scheduledPopup.deleteId.length > 0
                Label { Layout.fillWidth: true; text: qsTr("Delete this scheduled message?"); wrapMode: Text.Wrap }
                RowLayout {
                    Button { text: qsTr("Back"); enabled: !page.collection.scheduledBusy; onClicked: scheduledPopup.deleteId = "" }
                    Button {
                        text: qsTr("Delete")
                        enabled: !page.collection.scheduledBusy
                        onClicked: page.collection.cancelScheduled(scheduledPopup.deleteId)
                    }
                }
                Item { Layout.fillHeight: true }
            }
            Button {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Close")
                onClicked: scheduledPopup.close()
            }
        }
    }
    Menu {
        id: savedMenu
        popupType: Popup.Item
        property string postKey: ""
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(300, parent.width - 24)
        padding: 6
        background: Rectangle { color: MobileTheme.surface; radius: 12 }
        objectName: "savedMenu"
        property BackLayer backLayer: BackLayer { surface: savedMenu }
        MenuItem {
            height: 48
            text: page.collection.mode === 5 ? qsTr("Unpin message") : qsTr("Remove from saved")
            icon.source: page.collection.mode === 5 ? "qrc:/sidebar-icons/pin.svg" : "qrc:/sidebar-icons/bookmark.svg"
            icon.color: MobileTheme.secondaryText
            icon.width: 22
            icon.height: 22
            enabled: page.collection.online
            onTriggered: {
                if (page.collection.mode === 5)
                    page.controller.removePinnedEntry(savedMenu.postKey)
                else if (page.collection.mode === 1)
                    page.controller.removeSavedEntry(savedMenu.postKey)
            }
        }
    }
}
