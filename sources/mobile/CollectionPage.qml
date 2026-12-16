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
    function focusScopedSearch() {
        if (collection.mode !== 4 || !search.visible) return
        search.text = collection.searchTerms.trim() + " "
        search.forceActiveFocus(Qt.ShortcutFocusReason)
        search.cursorPosition = search.text.length
        Qt.callLater(function() { if (search.activeFocus && search.visible) Qt.inputMethod.show() })
    }
    function handlePageBack() {
        if (!collection.scheduledOpen) return false
        const scoped = collection.scheduledScoped
        collection.closeScheduled()
        if (scoped) controller.back()
        return true
    }
    ChatBackground { anchors.fill: parent }
    ColumnLayout {
        anchors.fill: parent
        visible: !page.collection.scheduledOpen
        spacing: 4
        ComboBox {
            id: searchScope
            objectName: "searchScope"
            visible: page.collection.mode === 4
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            model: visible ? page.collection.searchScopes : []
            textRole: "label"
            valueRole: "id"
            currentIndex: Math.max(0, indexOfValue(page.collection.searchTeamId))
            onActivated: page.collection.search(search.text, String(currentValue || ""))
        }
        RowLayout {
            id: searchRow
            visible: page.collection.mode === 4
            Layout.fillWidth: true
            Layout.margins: 8
            TextField {
                id: search
                objectName: "collectionSearchEdit"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                placeholderText: qsTr("Search messages")
                property string committedTerms: page.collection.searchTerms
                onCommittedTermsChanged: text = committedTerms
                Component.onCompleted: text = committedTerms
                onAccepted: page.collection.search(text, String(searchScope.currentValue || ""))
                rightPadding: favoriteSearchButton.width + 6
                ToolButton {
                    id: favoriteSearchButton
                    anchors.right: parent.right
                    anchors.rightMargin: 2
                    anchors.verticalCenter: parent.verticalCenter
                    width: 36
                    height: Math.max(0, parent.height - 4)
                    background: null
                    objectName: "favoriteSearchButton"
                    readonly property var existing: {
                        const query = search.text.trim()
                        const team = String(searchScope.currentValue || "")
                        const entries = page.collection.savedSearches
                        for (let i = 0; i < entries.length; ++i)
                            if (entries[i].terms === query && entries[i].teamId === team)
                                return entries[i]
                        return null
                    }
                    text: existing ? "★" : "☆"
                    font.pixelSize: 28
                    enabled: search.text.trim().length > 0
                    Accessible.name: qsTr("Save search to Favorites")
                    onClicked: {
                        favoritePopup.terms = search.text.trim()
                        favoritePopup.teamId = String(searchScope.currentValue || "")
                        favoritePopup.savedId = existing ? existing.id : ""
                        favoriteName.text = existing ? existing.name : favoritePopup.terms
                        favoritePopup.open()
                    }
                }
            }
            ToolButton {
                objectName: "collectionSearchAction"
                icon.source: "qrc:/sidebar-icons/search.svg"
                icon.width: 22
                icon.height: 22
                icon.color: enabled ? MobileTheme.primaryText : MobileTheme.secondaryText
                Accessible.name: qsTr("Search")
                enabled: !page.collection.loading
                onClicked: page.collection.search(search.text, String(searchScope.currentValue || ""))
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
            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
            flickDeceleration: MobileTheme.flickDeceleration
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
                function requestDraftDeletion() {
                    page.collection.stageDraftRemoval(page.controller.accountId, String(rowData.key))
                }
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
                    verticalScrollActive: results.draggingVertically
                    height: implicitHeight
                    postId: String(result.rowData.key || "")
                    channelId: String(result.rowData.channel || "")
                    outgoing: !!result.rowData.outgoing
                    message: String(result.rowData.message || "")
                    author: String(result.rowData.author || "")
                    authorAccountId: page.controller.accountId
                    authorStatusName: String(result.rowData.authorStatusName || "")
                    authorStatusText: String(result.rowData.authorStatusText || "")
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
                    rightSwipeAction: Qt.application.state !== Qt.ApplicationActive ? ""
                        : page.collection.mode === 2 ? "delete"
                        : page.collection.mode === 1 && page.collection.online ? "unsave" : ""
                    rightSwipeScope: page.controller.accountId + "/" + page.collection.mode
                    onRightSwipeRequested: {
                        if (page.collection.mode === 2) result.requestDraftDeletion()
                        else if (page.collection.mode === 1) page.controller.removeSavedEntry(result.rowData.key)
                    }
                    onActivated: page.controller.activateCollectionEntry(result.rowData.key)
                    onActionsRequested: {
                        if (page.collection.mode === 2) result.requestDraftDeletion()
                        else if (page.collection.mode === 1 || page.collection.mode === 5) {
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
    ColumnLayout {
        id: scheduledPage
        objectName: "scheduledPostsPage"
        anchors.fill: parent
        visible: page.collection.scheduledOpen
        spacing: 4
        property string focusId: ""
        property bool restoreFocus: false
        Connections {
            target: page.collection
            function onScheduledMutationFinished(success) {
                if (success && scheduledPage.focusId.length)
                    scheduledPage.restoreFocus = true
                if (!success)
                    scheduledPage.focusId = ""
            }
            function onScheduledChanged() {
                if (!scheduledPage.restoreFocus || page.collection.scheduledBusy) return
                Qt.callLater(function() {
                    if (!scheduledPage.restoreFocus || page.collection.scheduledBusy) return
                    const rows = page.collection.scheduledRows
                    for (let i = 0; i < rows.length; ++i) {
                        if (String(rows[i].id) === scheduledPage.focusId) {
                            scheduledList.positionViewAtIndex(i, ListView.Center)
                            break
                        }
                    }
                    scheduledPage.restoreFocus = false
                    scheduledPage.focusId = ""
                })
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.margins: 8
            visible: text.length > 0
            text: page.collection.scheduledError
            wrapMode: Text.Wrap
            color: MobileTheme.primaryText
        }
        BusyIndicator {
            Layout.alignment: Qt.AlignHCenter
            running: page.collection.scheduledBusy
            visible: running
            Layout.preferredHeight: 24
        }
        ListView {
            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
            flickDeceleration: MobileTheme.flickDeceleration
            id: scheduledList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: page.collection.scheduledRows
            reuseItems: true
            spacing: 4
            delegate: Column {
                id: scheduledRow
                required property var modelData
                readonly property var post: modelData.presentation || ({})
                width: scheduledList.width
                spacing: 3
                Label {
                    width: parent.width
                    visible: text.length > 0
                    text: String(scheduledRow.modelData.dayLabel || "")
                    horizontalAlignment: Text.AlignHCenter
                    color: MobileTheme.secondaryText
                    topPadding: 8
                    bottomPadding: 4
                }
                Label {
                    width: parent.width
                    leftPadding: 12
                    rightPadding: 12
                    color: MobileTheme.senderText
                    elide: Text.ElideRight
                    visible: text.length > 0
                    text: !page.collection.scheduledScoped || String(scheduledRow.post.root || "").length
                        ? String(scheduledRow.post.origin || "") : ""
                }
                MessageBubble {
                    width: parent.width
                    height: implicitHeight
                    postId: String(scheduledRow.modelData.id)
                    channelId: String(scheduledRow.post.channel || "")
                    outgoing: true
                    message: String(scheduledRow.post.message || "")
                    author: String(scheduledRow.post.author || "")
                    avatarSource: page.controller.avatarSource(String(scheduledRow.post.authorId || ""),
                        String(scheduledRow.post.avatarDigest || ""), page.controller.avatarRevision)
                    timestamp: String(scheduledRow.post.timestamp || "")
                    fullTimestamp: String(scheduledRow.post.fullTimestamp || "")
                    scheduledTimestamp: true
                    scheduledDeleteAvailable: true
                    scheduledDeleteEnabled: !page.collection.scheduledBusy
                    onScheduledDeleteRequested: {
                        deleteScheduledPopup.postId = String(scheduledRow.modelData.id)
                        deleteScheduledPopup.accountId = page.controller.accountId
                        deleteScheduledPopup.open()
                    }
                    priority: String(scheduledRow.post.priority || "")
                    media: scheduledRow.post.media || []
                    attachments: scheduledRow.post.attachments || []
                    quote: scheduledRow.post.quote || ({})
                    attachmentService: page.controller.attachmentService
                    audioSession: page.audioSession
                    emojiController: page.controller
                    onFileActivated: function(file) { page.fileRequested(file) }
                    onMediaActivated: function(index) { page.mediaRequested(media, index) }
                    onAudioActivated: function(file) { page.mediaRequested([file], 0) }
                    onTimestampActivated: {
                        if (page.collection.scheduledBusy) return
                        reschedulePopup.postId = String(scheduledRow.modelData.id)
                        rescheduleTime.reset(Number(scheduledRow.modelData.wire.scheduled_at))
                        reschedulePopup.open()
                    }
                    onActivated: if (!page.collection.scheduledBusy)
                        page.controller.editScheduledMessage(String(scheduledRow.modelData.id))
                }
                Label {
                    width: parent.width
                    visible: text.length > 0
                    text: scheduledRow.modelData.wire.error_code
                        ? qsTr("Failed: %1").arg(scheduledRow.modelData.wire.error_code) : ""
                    color: MobileTheme.secondaryText
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignRight
                    rightPadding: 12
                }
            }
            ScrollBar.vertical: ScrollBar {}
        }
        Label {
            Layout.alignment: Qt.AlignHCenter
            visible: !page.collection.scheduledBusy && !page.collection.scheduledRows.length
                && !page.collection.scheduledError.length
            text: qsTr("No scheduled messages")
        }
    }
    Popup {
        id: favoritePopup
        objectName: "favoriteSearchPopup"
        popupType: Popup.Item
        parent: page
        x: Math.max(8, Math.min(page.width - width - 8,
            favoriteSearchButton.mapToItem(page, favoriteSearchButton.width, 0).x - width))
        y: search.mapToItem(page, 0, search.height).y
        width: Math.min(320, page.width - 16)
        padding: 12
        modal: true
        focus: true
        property BackLayer backLayer: BackLayer { surface: favoritePopup }
        property string terms: ""
        property string teamId: ""
        property string savedId: ""
        onOpened: { favoriteName.forceActiveFocus(); favoriteName.selectAll() }
        background: Rectangle { color: MobileTheme.surface; radius: 10; border.color: MobileTheme.divider }
        function save() {
            if (favoriteName.text.trim().length) {
                page.collection.saveSearchFavorite(teamId, terms, favoriteName.text)
                close()
            }
        }
        contentItem: ColumnLayout {
            Label {
                text: qsTr("Edit bookmark")
                font.bold: true
            }
            Label { text: qsTr("Name") }
            TextField {
                id: favoriteName
                objectName: "favoriteSearchName"
                Layout.fillWidth: true
                onAccepted: favoritePopup.save()
            }
            RowLayout {
                Layout.fillWidth: true
                Button {
                    Layout.fillWidth: true
                    text: qsTr("Save")
                    enabled: favoriteName.text.trim().length > 0
                    onClicked: favoritePopup.save()
                }
                Button {
                    Layout.fillWidth: true
                    visible: favoritePopup.savedId.length > 0
                    text: qsTr("Delete")
                    onClicked: {
                        page.collection.removeSearchFavorite(favoritePopup.savedId)
                        favoritePopup.close()
                    }
                }
            }
        }
    }
    Popup {
        id: reschedulePopup
        objectName: "scheduledReschedulePopup"
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(340, parent.width - 24)
        padding: 16
        modal: true
        focus: true
        property BackLayer backLayer: BackLayer { surface: reschedulePopup }
        property string postId: ""
        background: Rectangle { color: MobileTheme.surface; radius: 14; border.color: MobileTheme.divider }
        contentItem: PostTimePanel {
            id: rescheduleTime
            schedule: true
            onCancelled: reschedulePopup.close()
            onChosen: function(value) {
                scheduledPage.focusId = reschedulePopup.postId
                if (page.collection.rescheduleScheduled(reschedulePopup.postId, value))
                    reschedulePopup.close()
                else {
                    scheduledPage.focusId = ""
                    error = qsTr("Choose a valid future time.")
                }
            }
        }
    }
    Popup {
        id: deleteScheduledPopup
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(340, parent.width - 24)
        padding: 16
        modal: true
        focus: true
        objectName: "deleteScheduledConfirmation"
        property BackLayer backLayer: BackLayer { surface: deleteScheduledPopup }
        property string postId: ""
        property string accountId: ""
        background: Rectangle { color: MobileTheme.surface; radius: 14; border.color: MobileTheme.divider }
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: qsTr("Delete this scheduled message?")
                wrapMode: Text.Wrap
            }
            RowLayout {
                Button { text: qsTr("Cancel"); onClicked: deleteScheduledPopup.close() }
                Item { Layout.fillWidth: true }
                Button {
                    objectName: "confirmScheduledDeletion"
                    text: qsTr("Delete")
                    onClicked: {
                        if (deleteScheduledPopup.accountId !== page.controller.accountId) {
                            deleteScheduledPopup.close()
                            return
                        }
                        if (page.collection.cancelScheduled(deleteScheduledPopup.postId))
                            deleteScheduledPopup.close()
                    }
                }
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
