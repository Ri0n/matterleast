// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQml.Models
import QtQuick.Dialogs

ApplicationWindow {
    id: window
    required property var controller
    required property var settingsForm
    required property var fontCodec
    property var updater: null
    BookmarkPagePopup {
        parent: window.contentItem
        page: window.controller.bookmarks.page
        controller: window.controller
    }
    ChannelBookmarkDialog {
        id: bookmarkDialog
        parent: window.contentItem
        controller: window.controller
        bookmarks: window.controller.bookmarks
    }
    Binding {
        target: window.controller.bookmarks
        property: "active"
        value: window.chatVisible && window.active && !window.controller.rootId.length
    }
    Connections {
        target: window.controller.bookmarks
        function onFileRequested(file) { filePopup.showFile(window.controller.attachmentService, file) }
    }
    Loader {
        id: updates
        active: !!window.updater
        Component.onCompleted: if (active) setSource("UpdatePopup.qml", { updater: window.updater })
        function open() { if (item) item.open() }
    }
    Connections {
        target: window.updater
        function onNotifyUser() {
            if (updates.item && !updates.item.visible && Qt.application.state === Qt.ApplicationActive)
                updateNotice.open()
        }
    }
    Popup {
        id: updateNotice
        parent: Overlay.overlay
        width: Math.min(360, parent.width - 24)
        x: (parent.width - width) / 2
        y: 16 + window.SafeArea.margins.top
        padding: 0
        background: Rectangle { color: MobileTheme.surface; radius: 10; border.color: MobileTheme.divider }
        onOpened: hideNotice.restart()
        Timer { id: hideNotice; interval: 10000; onTriggered: updateNotice.close() }
        contentItem: Button {
            flat: true
            contentItem: Label {
                text: window.updater ? window.updater.status : ""
                textFormat: Text.PlainText
                color: MobileTheme.accent
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
            }
            onClicked: { updateNotice.close(); updates.open() }
        }
    }
    property var nativeNotifications: null
    property var nativeDownloads: null
    property var nativeSystemBars: null
    QtObject {
        id: inlineAudioSession
        objectName: "attachmentPlaybackSession"
        // One owner across audio delegates, collections and gallery video.
        property var activePlayer: null
    }
    property var rtcProbe: null
    property var mobileCalls: null
    readonly property bool keepCallScreenAwake: visible && Qt.application.state === Qt.ApplicationActive
        && !!callPopup && callPopup.keepScreenAwake
    function updateCallScreenAwake() {
        if (nativeSystemBars) nativeSystemBars.setCallScreenAwake(keepCallScreenAwake)
    }
    onKeepCallScreenAwakeChanged: updateCallScreenAwake()
    onNativeSystemBarsChanged: updateCallScreenAwake()
    Binding {
        target: MobileTheme
        property: "chatFont"
        value: window.fontCodec.decode(String(window.settingsForm.values["font.chat"] || ""), false)
    }
    Binding {
        target: MobileTheme
        property: "customChatFont"
        value: String(window.settingsForm.values["font.chat"] || "").length > 0
    }
    Binding {
        target: MobileTheme
        property: "automaticImagePreviews"
        value: window.settingsForm.values["config/imagePreviews"] !== false
    }
    Binding {
        target: MobileTheme
        property: "bubbleAllowTrailing"
        value: window.settingsForm.values["appearance/bubbleAllowTrailing"] !== false
    }
    Binding {
        target: MobileTheme
        property: "scheme"
        value: String(window.settingsForm.values["appearance/colorScheme"] || "default")
    }
    readonly property bool darkAppearance: MobileTheme.dark
    function updateSystemBarTheme() {
        if (nativeSystemBars)
            nativeSystemBars.setAppearance(MobileTheme.windowBackground, MobileTheme.headerBackground, darkAppearance)
    }
    onDarkAppearanceChanged: Qt.callLater(updateSystemBarTheme)
    Component.onCompleted: updateSystemBarTheme()
    width: 400
    height: 800
    visible: true
    title: qsTr("MatterLeast")
    color: MobileTheme.windowBackground
    palette.window: MobileTheme.windowBackground
    palette.windowText: MobileTheme.primaryText
    palette.base: MobileTheme.surface
    palette.alternateBase: MobileTheme.incomingBubble
    palette.text: MobileTheme.primaryText
    palette.button: MobileTheme.surface
    palette.buttonText: MobileTheme.primaryText
    palette.highlight: MobileTheme.accent
    palette.highlightedText: MobileTheme.accentText
    palette.placeholderText: MobileTheme.placeholderText
    palette.mid: MobileTheme.divider
    palette.dark: MobileTheme.divider
    palette.link: MobileTheme.senderText
    property bool catalogReady: false
    property bool showLogin: false
    property string loginAccountId: ""
    function openLogin(id) {
        loginAccountId = id
        showLogin = true
    }
    onShowLoginChanged: if (!showLogin) loginAccountId = ""
    readonly property bool loginVisible: showLogin || (catalogReady && !controller.hasAccounts)
    readonly property bool chatVisible: catalogReady && !loginVisible
                                        && controller.channelId.length > 0
    readonly property bool postSelectionMode: chatVisible && controller.selectedPostIds.length > 0
    readonly property bool textSelectionMode: chatVisible && !!postActions.selectionTarget
    onPostSelectionModeChanged: if (postSelectionMode) {
        postActions.selectionTarget = null
        Qt.inputMethod.hide()
    }
    onTextSelectionModeChanged: if (textSelectionMode) Qt.inputMethod.hide()
    readonly property bool collectionVisible: catalogReady && !loginVisible && !chatVisible
                                              && controller.collection.mode > 0
    onCollectionVisibleChanged: if (!collectionVisible && controller)
        controller.collection.cancelDraftRemovals()
    readonly property bool channelActionsVisible: catalogReady && !loginVisible && !chatVisible
        && !collectionVisible && controller.accountId.length > 0
    readonly property bool activityTab: controller.queueMode === 1
    readonly property bool teamTitleVisible: channelActionsVisible && !activityTab
        && controller.sidebarTeamTitle.length > 0
    onActivityTabChanged: closeChannelSearch()
    property bool channelSearchActive: false
    function openChannelSearch() {
        if (!channelActionsVisible || channelSearchActive)
            return
        channelSearchActive = true
        channelSearchField.clear()
        controller.setConversationSearch("")
        channelSearchField.forceActiveFocus(Qt.ShortcutFocusReason)
        Qt.callLater(function() {
            if (window.channelSearchActive && channelSearchField.activeFocus)
                Qt.inputMethod.show()
        })
    }
    function closeChannelSearch() {
        if (!channelSearchActive)
            return
        channelSearchActive = false
        channelSearchField.clear()
        controller.setConversationSearch("")
        channelSearchField.focus = false
        Qt.inputMethod.hide()
    }
    onChannelActionsVisibleChanged: {
        if (!channelActionsVisible) {
            closeChannelSearch()
            if (userGroupsPopup && userGroupsPopup.visible)
                userGroupsPopup.close()
            if (channelActionsMenu && channelActionsMenu.visible)
                channelActionsMenu.close()
        }
    }
    onChatVisibleChanged: {
        if (!chatVisible && conversationMenu && conversationMenu.visible)
            conversationMenu.close()
    }
    readonly property var activeBackPopup: MobileBackNavigation.topSurface
    property bool pendingScopedSearchFocus: false
    function focusPendingScopedSearch() {
        if (!pendingScopedSearchFocus || activeBackPopup !== null || detailPageVisible) return
        const item = pageLoader.item
        if (controller.collection.mode !== 4) {
            pendingScopedSearchFocus = false
            return
        }
        if (item && typeof item.focusScopedSearch === "function") {
            pendingScopedSearchFocus = false
            item.focusScopedSearch()
        }
    }
    onActiveBackPopupChanged: if (pendingScopedSearchFocus) Qt.callLater(focusPendingScopedSearch)
    readonly property bool detailPageVisible: navigationStack.depth > 1
    // Pages share the content safe area. Only the active form subtracts the
    // remaining IME intersection; the hidden conversation stays mounted.
    readonly property real detailKeyboardInset: keyboardTop < 0 ? 0
        : Math.max(0, Math.min(contentItem.height, contentItem.y + contentItem.height - keyboardTop))
    function openChannelDetails(details, action, sidebar) {
        if (detailPageVisible || !details || !details.channel) return
        if (action === "leave") {
            if (!sidebar && details.canLeave) leaveChannelConfirmation.show(details.context)
            return
        }
        if (action === "convert" ? sidebar || !details.canConvert : !details.teamChannel) return
        channelDetailsPage.prepare(action, details, sidebar)
        navigationStack.push(channelDetailsPage, StackView.Immediate)
    }
    function openChannelCreation(account, team) {
        if (detailPageVisible) return
        channelCreationPage.prepare(account || "", team || "")
        navigationStack.push(channelCreationPage, StackView.Immediate)
    }
    function closeDetailPage(page) {
        if (navigationStack.depth > 1 && navigationStack.currentItem === page)
            navigationStack.pop(StackView.Immediate)
    }
    // Isolate the IME input for the offscreen navigation regression test.
    property bool keyboardVisible: Qt.inputMethod.visible
    // IME top in Qt window coordinates. Native Android insets are reliable
    // even when adjustResize leaves an edge-to-edge surface at full height.
    property real keyboardTop: nativeSystemBars ? nativeSystemBars.keyboardTop
        : keyboardVisible && Qt.inputMethod.keyboardRectangle.height > 0
            ? Qt.inputMethod.keyboardRectangle.y : -1
    // Android may consume Back inside the IME before delivering a key event
    // to Quick. A real keyboard dismissal while the filter owns focus also
    // exits the filter; do not close it just because the app is backgrounded.
    onKeyboardVisibleChanged: {
        if (!keyboardVisible && channelSearchActive && channelSearchField.activeFocus
            && !detailPageVisible && activeBackPopup === null && Qt.application.state === Qt.ApplicationActive)
            closeChannelSearch()
    }

    component HeaderActionItem: MenuItem {
        height: visible ? 48 : 0
        leftPadding: 12
        rightPadding: 12
        font.pixelSize: 16
        icon.width: 22
        icon.height: 22
        icon.color: enabled ? MobileTheme.secondaryText : MobileTheme.divider
        background: Rectangle {
            radius: 8
            color: parent.highlighted || parent.down
                ? MobileTheme.headerBackground : "transparent"
        }
    }

    // Keep the desktop's flat composer appearance without reducing touch targets.
    component ComposerActionButton: ToolButton {
        id: actionButton
        focusPolicy: Qt.NoFocus
        font.pixelSize: 16
        icon.width: 24
        icon.height: 24
        icon.color: !enabled ? MobileTheme.placeholderText
            : checked ? MobileTheme.accent : MobileTheme.primaryText
        palette.buttonText: checked ? MobileTheme.accent : MobileTheme.primaryText
        background: Rectangle {
            radius: Math.min(width, height) / 2
            color: actionButton.down ? MobileTheme.headerBackground : "transparent"
        }
    }
    readonly property bool notificationDestinationVisible: window.chatVisible && window.active
        && !window.detailPageVisible && window.activeBackPopup === null && Qt.application.state === Qt.ApplicationActive
    onNotificationDestinationVisibleChanged: controller.setNotificationViewVisible(notificationDestinationVisible)
    function handleBack() {
        if (channelSearchActive && !detailPageVisible && activeBackPopup === null) {
            closeChannelSearch()
            return true
        }
        if (keyboardVisible) {
            Qt.inputMethod.hide()
            return true
        }
        if (MobileBackNavigation.dismissTop())
            return true
        if (textSelectionMode) {
            postActions.selectionTarget = null
            return true
        }
        if (detailPageVisible) {
            const detail = navigationStack.currentItem
            if (detail && typeof detail.requestBack === "function") detail.requestBack()
            return true
        }
        const page = pageLoader.item
        if (page && typeof page.cancelSidebarDrag === "function" && page.cancelSidebarDrag())
            return true
        if (controller.busy || controller.voiceBusy || controller.importingFiles)
            return true
        const currentPage = pageLoader.item
        if (currentPage && typeof currentPage.handlePageBack === "function"
            && currentPage.handlePageBack())
            return true
        if (backAvailable()) {
            goBack()
            return true
        }
        // The Qt key filter consumes both halves of Back. Explicitly move
        // the Android task to the background only at the navigation root.
        if (nativeSystemBars) {
            nativeSystemBars.backgroundTask()
            return true
        }
        return false
    }
    function goBack() {
        if (postSelectionMode && !detailPageVisible) {
            controller.clearPostSelection()
            return
        }
        if (detailPageVisible) {
            handleBack()
            return
        }
        if (channelSearchActive)
            closeChannelSearch()
        else if (showLogin)
            showLogin = false
        else if (collectionVisible && pageLoader.item
            && typeof pageLoader.item.handlePageBack === "function" && pageLoader.item.handlePageBack()) {
            return
        } else
            controller.back()
    }
    function backAvailable() {
        return loginVisible ? controller.hasAccounts : controller.accountId.length > 0
    }
    readonly property bool headerInteractionAvailable: catalogReady && !loginVisible
        && !detailPageVisible && !channelSearchActive && !postSelectionMode && !textSelectionMode
        && activeBackPopup === null && !controller.busy
        && !controller.voiceBusy && !controller.importingFiles
        && !(pageLoader.item && pageLoader.item.sidebarDragActive === true)
    readonly property bool historyGestureAvailable: headerInteractionAvailable && !keyboardVisible
    function moveHistory(forward) {
        if (!historyGestureAvailable)
            return false
        return forward ? controller.historyForward() : controller.historyBack()
    }
    InteractiveDialogPopup {
        id: serverDialogPopup
        parent: Overlay.overlay
        dialogModel: window.controller.interactiveDialog
    }
    Connections {
        target: window.controller.interactiveDialog
        function onOpened(token, presentation) {
            serverDialogPopup.showDialog(token, presentation)
        }
    }
    Popup {
        id: ktalkPopup
        objectName: "ktalkConfirmation"
        popupType: Popup.Item
        property BackLayer backLayer: BackLayer { surface: ktalkPopup }
        property string context: ""
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(360, parent.width - 24)
        padding: 16
        modal: true
        focus: true
        function confirmMeeting() {
            context = String(window.controller.composerDraft.context)
            ktalkSound.checked = false
            open()
        }
        Connections {
            target: window.controller
            function onAccountChanged() {
                if (ktalkPopup.opened && (!window.controller.canSend
                        || ktalkPopup.context !== String(window.controller.composerDraft.context)))
                    ktalkPopup.close()
            }
            function onChannelChanged() {
                if (ktalkPopup.opened && ktalkPopup.context !== String(window.controller.composerDraft.context))
                    ktalkPopup.close()
            }
            function onKtalkChanged() {
                if (!window.controller.ktalkAvailable)
                    ktalkPopup.close()
            }
        }
        background: Rectangle {
            radius: 14
            color: MobileTheme.surface
            border.color: MobileTheme.divider
        }
        contentItem: ColumnLayout {
            spacing: 8
            Label {
                Layout.fillWidth: true
                text: qsTr("Start KTalk Meeting")
                font.bold: true
                font.pixelSize: 20
            }
            Label {
                Layout.fillWidth: true
                text: window.controller.rootId.length
                    ? qsTr("Are you sure you want to start a call in this thread?")
                    : qsTr("Are you sure you want to start a call in this conversation?")
                wrapMode: Text.Wrap
            }
            CheckBox {
                id: ktalkSound
                Layout.fillWidth: true
                text: qsTr("Call with sound")
            }
            RowLayout {
                Layout.fillWidth: true
                Button { text: qsTr("Cancel"); onClicked: ktalkPopup.close() }
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Call")
                    enabled: window.controller.canSend && window.controller.ktalkAvailable
                    onClicked: {
                        window.controller.startKTalk(ktalkPopup.context, ktalkSound.checked)
                        ktalkPopup.close()
                    }
                }
            }
        }
    }
    MessagePriorityPopup {
        id: priorityPopup
        parent: Overlay.overlay
        controller: window.controller
    }
    NewPollPopup {
        id: newPollPopup
        parent: Overlay.overlay
        controller: window.controller
    }
    PollPopup {
        id: pollPopup
        parent: Overlay.overlay
        controller: window.controller
    }
    UserGroupsPopup {
        id: userGroupsPopup
        parent: Overlay.overlay
        keyboardTop: window.keyboardTop
        controller: window.controller
        onProfileRequested: function(account, user) { profilePopup.showProfile(account, user) }
    }
    JoinTeamPopup {
        id: joinTeamPopup
        parent: Overlay.overlay
        controller: window.controller
    }
    SettingsPopup {
        id: applicationSettingsPopup
        parent: window.contentItem
        form: window.settingsForm
        fontCodec: window.fontCodec
        nativeNotifications: window.nativeNotifications
        nativeDownloads: window.nativeDownloads
    }
    Popup {
        id: aboutPopup
        objectName: "mobileAboutPopup"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(320, parent.width - 24)
        modal: true
        focus: true
        popupType: Popup.Item
        padding: 16
        property BackLayer backLayer: BackLayer { surface: aboutPopup }
        property int versionTaps: 0
        readonly property bool diagnosticsUnlocked: versionTaps >= 7
        background: Rectangle {
            color: MobileTheme.surface
            radius: 14
            border.color: MobileTheme.divider
        }
        contentItem: ColumnLayout {
            spacing: 10
            Button {
                objectName: "aboutVersionButton"
                Layout.fillWidth: true
                text: qsTr("MatterLeast") + "\n" + Qt.application.version
                font.pixelSize: 20
                background: null
                contentItem: Label {
                    text: parent.text
                    font: parent.font
                    color: MobileTheme.primaryText
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
                onClicked: {
                    if (!aboutPopup.diagnosticsUnlocked)
                        ++aboutPopup.versionTaps
                }
            }
            Button {
                objectName: "aboutRtcProbeButton"
                Layout.fillWidth: true
                visible: aboutPopup.diagnosticsUnlocked && !!window.rtcProbe
                text: qsTr("WebRTC diagnostic")
                onClicked: {
                    aboutPopup.close()
                    if (window.rtcProbe)
                        window.rtcProbe.open()
                }
            }
            Button {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Close")
                onClicked: aboutPopup.close()
            }
        }
    }
    SidebarCategoryPopup {
        id: categoryPopup
        parent: Overlay.overlay
        controller: window.controller
        onChannelDetailsRequested: function(details, action) { window.openChannelDetails(details, action, true) }
        onMembersRequested: function(account, team, channel) { directoryPopup.showSidebarMembers(account, team, channel) }
        onInvitationsRequested: userPickerPopup.showInvitations()
        onProfileRequested: function(account, user) { profilePopup.showProfile(account, user) }
    }
    UserProfilePopup {
        id: profilePopup
        // Size against the safe content rectangle, not the system-bar overlay.
        parent: window.contentItem
        controller: window.controller
    }
    Connections {
        target: window.controller
        function onMentionProfileRequested(account, user) { profilePopup.showProfile(account, user) }
        function onMentionGroupRequested() { userGroupsPopup.showMention() }
    }
    DirectoryPopup {
        id: directoryPopup
        parent: Overlay.overlay
        keyboardTop: window.keyboardTop
        controller: window.controller
        onProfileRequested: function(userId) {
            profilePopup.showProfile(String(window.controller.directory.accountId), userId)
        }
        onCreationRequested: function(account, team) { window.openChannelCreation(account, team) }
        onAddMembersRequested: {
            window.controller.openInvitePicker()
            if (window.controller.userPicker.active) {
                directoryPopup.close()
                userPickerPopup.showInvitations()
            }
        }
    }
    UserPickerPopup {
        id: userPickerPopup
        parent: Overlay.overlay
        keyboardTop: window.keyboardTop
        controller: window.controller
        onProfileRequested: function(account, user) { profilePopup.showProfile(account, user) }
    }
    CallPopup {
        id: callPopup
        // Use the ApplicationWindow content rectangle, not the full-screen
        // overlay: the call controls must stay inside Android's safe area.
        parent: window.contentItem
        calls: window.mobileCalls
        controller: window.controller
    }
    ChannelCreationPage {
        id: channelCreationPage
        parent: window.contentItem
        visible: false
        controller: window.controller
        keyboardInset: window.detailKeyboardInset
        onCloseRequested: window.closeDetailPage(channelCreationPage)
    }
    OwnStatusPopup {
        id: ownStatusPopup
        parent: window.contentItem
        controller: window.controller
        keyboardInset: window.detailKeyboardInset
    }
    WorkspaceLayoutPage {
        id: workspaceLayoutPage
        parent: window.contentItem
        visible: false
        controller: window.controller
        keyboardInset: window.detailKeyboardInset
        onCloseRequested: window.closeDetailPage(workspaceLayoutPage)
    }
    ChannelDetailsPage {
        id: channelDetailsPage
        parent: window.contentItem
        visible: false
        controller: window.controller
        keyboardInset: window.detailKeyboardInset
        onCloseRequested: window.closeDetailPage(channelDetailsPage)
    }
    // A short destructive confirmation remains a popup, not a form page.
    Popup {
        id: leaveChannelConfirmation
        objectName: "leaveChannelConfirmation"
        property BackLayer backLayer: BackLayer {
            surface: leaveChannelConfirmation
            dismiss: function() { if (!leaveChannelConfirmation.request.length) leaveChannelConfirmation.close() }
        }
        property string context: ""
        property string request: ""
        property int serial: 0
        property string error: ""
        function show(target) {
            context = target
            request = ""
            error = ""
            open()
        }
        parent: window.contentItem
        popupType: Popup.Item
        anchors.centerIn: parent
        width: Math.min(360, parent.width - 24)
        height: Math.min(240, parent.height - 24)
        padding: 16
        modal: true
        focus: true
        closePolicy: request.length ? Popup.NoAutoClose : Popup.CloseOnPressOutside
        background: Rectangle { radius: 14; color: MobileTheme.surface; border.color: MobileTheme.divider }
        onAboutToHide: request = ""
        Connections {
            target: window.controller
            function onChannelChanged() {
                if (leaveChannelConfirmation.visible && window.controller.channelDetails().context !== leaveChannelConfirmation.context)
                    leaveChannelConfirmation.close()
            }
            function onAccountChanged() {
                if (!leaveChannelConfirmation.visible || window.controller.canSend) return
                leaveChannelConfirmation.request = ""
                leaveChannelConfirmation.error = qsTr("Connection lost.")
            }
            function onChannelActionFinished(context, request, success, error) {
                if (!leaveChannelConfirmation.visible || !leaveChannelConfirmation.request.length
                    || leaveChannelConfirmation.context !== context || leaveChannelConfirmation.request !== request) return
                leaveChannelConfirmation.request = ""
                if (success) leaveChannelConfirmation.close()
                else leaveChannelConfirmation.error = error || qsTr("Could not leave the channel.")
            }
        }
        contentItem: ColumnLayout {
            spacing: 8
            Label {
                Layout.fillWidth: true
                text: qsTr("Leave channel")
                font.bold: true
                font.pixelSize: 20
                color: MobileTheme.primaryText
            }
            MobileScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                contentWidth: availableWidth
                Label {
                    width: parent.width
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    text: qsTr("Leave this channel? You will no longer receive its messages.")
                        + (leaveChannelConfirmation.error.length ? "\n\n" + leaveChannelConfirmation.error : "")
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Cancel")
                    enabled: !leaveChannelConfirmation.request.length
                    onClicked: leaveChannelConfirmation.close()
                }
                Button {
                    text: qsTr("Leave")
                    enabled: window.controller.canSend && !leaveChannelConfirmation.request.length
                    onClicked: {
                        leaveChannelConfirmation.request = "leave-" + String(++leaveChannelConfirmation.serial)
                        window.controller.leaveCurrentChannel(leaveChannelConfirmation.context, leaveChannelConfirmation.request)
                    }
                }
            }
        }
    }
    MediaGallery {
        id: gallery
        // Overlay.overlay includes Android's system-bar regions. The
        // content rectangle instead follows the current safe area.
        parent: window.contentItem
        session: inlineAudioSession
        onImmersiveChanged: {
            if (window.nativeSystemBars)
                window.nativeSystemBars.setImmersive(immersive)
        }
        onSaveRequested: function(file) {
            const owner = gallery.service
            gallery.close()
            filePopup.showFile(owner, file)
        }
        Connections {
            target: window.controller
            function onChannelChanged() {
                inlineAudioSession.activePlayer = null
                if (gallery.visible) gallery.close()
            }
            function onAccountChanged() {
                if (gallery.visible && gallery.service !== window.controller.attachmentService)
                    gallery.close()
            }
        }
    }
    AttachmentFilePopup {
        id: filePopup
        parent: Overlay.overlay
        Connections {
            target: window.controller
            function onChannelChanged() { if (filePopup.opened) filePopup.close() }
            function onAccountChanged() {
                if (filePopup.opened && filePopup.service !== window.controller.attachmentService)
                    filePopup.close()
            }
        }
    }
    component LoginFeedback: Column {
        id: feedback
        required property string summary
        required property string details
        spacing: 6
        visible: summary.length > 0 || details.length > 0
        Label {
            width: parent.width
            text: feedback.summary
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        Button {
            id: expandDetails
            visible: feedback.details.length > 0
            checkable: true
            text: checked ? qsTr("Hide details") : qsTr("Details")
            onVisibleChanged: if (!visible) checked = false
        }
        Label {
            width: parent.width
            visible: expandDetails.visible && expandDetails.checked
            text: feedback.details
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            color: MobileTheme.secondaryText
        }
    }
    Dialog {
        id: serverSettings
        objectName: "serverSettings"
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 400)
        height: Math.min(parent.height - 32, implicitHeight)
        title: qsTr("Server settings")
        modal: true
        property BackLayer backLayer: BackLayer { surface: serverSettings; dismiss: function() { serverSettings.reject() } }
        property string error: ""
        property string errorDetails: ""
        readonly property bool saving: window.controller.serverEditBusy
        readonly property bool credentialsEditable: window.controller.serverCredentialsEditable
        function identityChanged() {
            if (editSecretField) editSecretField.discardSecret()
            if (editUserId) editUserId.text = ""
        }
        function edit(id) {
            const details = window.controller.beginServerEdit(id)
            if (!details || !Object.keys(details).length)
                return
            error = String(details.error || "")
            errorDetails = String(details.details || "")
            editScroll.contentItem.contentY = 0
            aliasField.text = String(details.alias || "")
            editMirrors.text = String(details.mirrors || "")
            editServerField.text = String(details.server || "")
            editLoginField.text = String(details.login || "")
            editUserId.text = String(details.userId || "")
            editTokenMode.checked = false
            editSecretField.discardSecret()
            window.controller.requestLoginHint(editServerField.text)
            open()
        }
        function save() {
            error = ""
            errorDetails = ""
            window.controller.saveServerEdit(aliasField.text, editServerField.text,
                                             editLoginField.text, editSecretField.text, editTokenMode.checked, editMirrors.text)
        }
        onAboutToHide: {
            window.controller.cancelServerEdit()
            window.controller.clearLoginHint()
            editSecretField.discardSecret()
        }
        Connections {
            target: window.controller
            function onServerEditFinished(success, error, details) {
                if (!serverSettings.visible)
                    return
                if (success)
                    serverSettings.accept()
                else {
                    serverSettings.error = error
                    serverSettings.errorDetails = details
                    editScroll.contentItem.contentY = 0
                }
            }
        }
        contentItem: MobileScrollView {
            id: editScroll
            contentWidth: availableWidth
            contentHeight: editForm.implicitHeight
            implicitHeight: editForm.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true
            Column {
                id: editForm
                width: editScroll.availableWidth
                spacing: 10
                LoginFeedback {
                    width: parent.width
                    summary: serverSettings.error
                    details: serverSettings.errorDetails
                }
                Label { text: qsTr("Display name") }
                TextField {
                    id: aliasField
                    objectName: "serverEditAlias"
                    width: parent.width
                    height: 48
                    enabled: !serverSettings.saving
                    selectByMouse: true
                }
                Label { text: qsTr("Server URL") }
                TextField {
                    id: editServerField
                    objectName: "serverEditUrl"
                    width: parent.width
                    height: 48
                    readOnly: !serverSettings.credentialsEditable
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    onTextChanged: serverSettings.identityChanged()
                    onTextEdited: window.controller.clearLoginHint()
                    onEditingFinished: if (serverSettings.visible && serverSettings.credentialsEditable)
                        window.controller.requestLoginHint(text)
                }
                Label { text: qsTr("Mirrors") }
                TextArea {
                    id: editMirrors
                    objectName: "editMirrors"
                    width: parent.width
                    enabled: !serverSettings.saving
                    placeholderText: qsTr("One server URL per line")
                    wrapMode: TextEdit.Wrap
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                }
                Label {
                    text: window.controller.loginHint
                    textFormat: Text.PlainText
                }
                TextField {
                    id: editLoginField
                    objectName: "serverEditLogin"
                    onTextChanged: serverSettings.identityChanged()
                    width: parent.width
                    height: 48
                    readOnly: !serverSettings.credentialsEditable
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    selectByMouse: true
                }
                CheckBox {
                    id: editTokenMode
                    objectName: "serverEditTokenMode"
                    width: parent.width
                    text: qsTr("Use personal access token")
                    enabled: serverSettings.credentialsEditable
                    onCheckedChanged: if (editSecretField) editSecretField.discardSecret()
                }
                Label { text: editTokenMode.checked ? qsTr("Personal access token") : qsTr("Password") }
                PasswordField {
                    id: editSecretField
                    objectName: "serverEditSecret"
                    width: parent.width
                    height: 48
                    personalAccessToken: editTokenMode.checked
                    enabled: serverSettings.credentialsEditable
                }
                Label {
                    width: parent.width
                    text: serverSettings.credentialsEditable ? qsTr("Leave empty to save without signing in.")
                        : qsTr("Disconnect to change server URL or credentials")
                    color: MobileTheme.secondaryText
                    wrapMode: Text.WordWrap
                }
                Label {
                    visible: editUserId.visible
                    text: qsTr("Server user ID")
                }
                TextField {
                    id: editUserId
                    objectName: "serverEditUserId"
                    width: parent.width
                    height: 48
                    visible: text.length > 0
                    readOnly: true
                    selectByMouse: true
                }
                BusyIndicator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    running: serverSettings.saving
                    visible: running
                }
                Button {
                    objectName: "serverEditRemove"
                    width: parent.width
                    visible: serverSettings.credentialsEditable
                    text: qsTr("Remove account")
                    onClicked: removeAccount.open()
                }
            }
        }
        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                objectName: "serverEditSave"
                text: editSecretField.text.length ? qsTr("Sign in") : qsTr("Save")
                enabled: !serverSettings.saving
                DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
                onClicked: serverSettings.save()
            }
        }
    }
    Dialog {
        id: removeAccount
        objectName: "confirmAccountRemoval"
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(window.width - 32, 360)
        modal: true
        title: qsTr("Remove account")
        property BackLayer backLayer: BackLayer { surface: removeAccount; dismiss: function() { removeAccount.reject() } }
        standardButtons: Dialog.Yes | Dialog.Cancel
        contentItem: Label {
            text: qsTr("Remove this account from all profiles and views?")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        onAccepted: window.controller.removeServerEdit()
    }
    Dialog {
        id: reactionDetails
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 360)
        height: Math.min(parent.height - 32, 400)
        modal: true
        title: qsTr("Reactions")
        standardButtons: Dialog.Close
        property string postKey: ""
        property string reactionName: ""
        property var readers: []
        property BackLayer backLayer: BackLayer { surface: reactionDetails }
        contentItem: ListView {
            clip: true
            model: reactionDetails.readers
            delegate: Label {
                required property string modelData
                width: ListView.view.width
                padding: 8
                text: modelData
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
        }
        Connections {
            target: window.controller
            function onReactionDetailsReady(key, name, readers, initial) {
                if (initial) {
                    reactionDetails.postKey = key
                    reactionDetails.reactionName = name
                    reactionDetails.readers = readers
                    reactionDetails.open()
                } else if (reactionDetails.opened && reactionDetails.postKey === key && reactionDetails.reactionName === name) {
                    reactionDetails.readers = readers
                }
            }
            function onChannelChanged() { reactionDetails.close() }
            function onAccountChanged() { reactionDetails.close() }
        }
    }
    Dialog {
        id: selectionDelete
        popupType: Popup.Item
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 360)
        title: qsTr("Delete selected messages")
        modal: true
        property var expected: []
        property BackLayer backLayer: BackLayer { surface: selectionDelete; dismiss: function() { selectionDelete.reject() } }
        standardButtons: Dialog.Yes | Dialog.Cancel
        contentItem: Label {
            text: qsTr("Delete %1 selected messages?").arg(selectionDelete.expected.length)
            wrapMode: Text.Wrap
        }
        onAccepted: window.controller.deleteSelectedPosts(expected)
        Connections {
            target: window.controller
            function onPostSelectionChanged() {
                if (selectionDelete.opened && JSON.stringify(selectionDelete.expected) !== JSON.stringify(window.controller.selectedPostIds))
                    selectionDelete.reject()
            }
        }
    }
    PostActionsPopup {
        id: postActions
        parent: window.contentItem
        keyboardInset: window.detailKeyboardInset
        controller: window.controller
        Connections {
            target: window.controller
            function onChannelChanged() {
                if (!postActions.sameConversation()) postActions.selectionTarget = null
                if (postActions.opened && !postActions.sameConversation())
                    postActions.close()
            }
            function onAccountChanged() {
                if (!postActions.sameConversation()) postActions.selectionTarget = null
                if (postActions.opened && (!postActions.sameConversation()
                    || (postActions.details.online && !window.controller.canSend)))
                    postActions.close()
            }
        }
    }
    onClosing: function(close) {
        // Compatibility with Qt/Android versions that deliver Back as
        // a window close. Desktop root window close remains intentional.
        if (window.handleBack() || Qt.platform.os === "android")
            close.accepted = false
    }
    Connections {
        target: window.controller
        function onConfigurationSaved() { window.showLogin = false }
        function onScopedSearchInputRequested() {
            window.pendingScopedSearchFocus = true
            Qt.callLater(window.focusPendingScopedSearch)
        }
    }
    // Retain the workspace as the root item: pushing an editor does not
    // recreate the sidebar, timeline, or composer.
    StackView {
        id: navigationStack
        objectName: "mobileNavigationStack"
        anchors.fill: parent
        initialItem: Item {
            id: workspace
            objectName: "mobileWorkspace"
            // ApplicationWindow's content area respects the Android safe area.
            // Unlike its header slot, it does not put the system status bar inside
            // the requested toolbar height. Reserve touch targets plus equal padding.
            ToolBar {
                id: mobileHeader
                objectName: "mobileHeader"
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: window.loginVisible ? 76 : 56
                topPadding: (height - 48) / 2
                bottomPadding: topPadding
                leftPadding: 8
                rightPadding: 8
                background: Rectangle { color: MobileTheme.headerBackground }
                contentItem: Item {
                    objectName: "mobileHeaderContent"
                    ToolButton {
                        id: backButton
                        objectName: "headerBackButton"
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 48
                        height: 48
                        visible: window.backAvailable() && !window.postSelectionMode && !window.textSelectionMode
                        enabled: !window.controller.busy
                        icon.source: Qt.resolvedUrl(window.channelSearchActive ? "icons/close.svg" : "icons/back.svg")
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: window.channelSearchActive ? qsTr("Close search") : qsTr("Back")
                        onClicked: window.goBack()
                    }
                    ToolButton {
                        id: conversationMenuButton
                        objectName: "headerActionsButton"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: 48
                        height: 48
                        visible: !window.postSelectionMode && !window.textSelectionMode && (window.chatVisible || (window.channelActionsVisible && !window.channelSearchActive))
                        icon.source: "qrc:/sidebar-icons/burger_icon.svg"
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: window.chatVisible ? qsTr("Conversation actions") : qsTr("Channel actions")
                        onClicked: {
                            if (window.chatVisible)
                                conversationMenu.open()
                            else if (window.channelActionsVisible)
                                channelActionsMenu.open()
                        }
                        Menu {
                            id: channelActionsMenu
                            property BackLayer backLayer: BackLayer { surface: channelActionsMenu }
                            objectName: "channelActionsMenu"
                            property var pendingAction: null
                            function deferAction(callback) {
                                pendingAction = callback
                                if (visible) close()
                                else Qt.callLater(dispatchAction)
                            }
                            function dispatchAction() {
                                if (visible || !pendingAction) return
                                const callback = pendingAction
                                pendingAction = null
                                if (window.channelActionsVisible) callback()
                            }
                            onClosed: Qt.callLater(dispatchAction)
                            popupType: Popup.Item
                            width: Math.min(280, window.width - 24)
                            x: conversationMenuButton.width - width
                            y: conversationMenuButton.height + 4
                            padding: 6
                            margins: 8
                            background: Rectangle {
                                radius: 12
                                color: MobileTheme.surface
                                border.color: MobileTheme.divider
                                border.width: 1
                            }
                            HeaderActionItem {
                                objectName: "searchMessagesAction"
                                text: qsTr("Search messages")
                                icon.source: "qrc:/sidebar-icons/search.svg"
                                onTriggered: if (window.channelActionsVisible) window.controller.openCollection(4)
                            }
                            HeaderActionItem {
                                objectName: "newConversationAction"
                                text: qsTr("New conversation")
                                icon.source: "qrc:/sidebar-icons/message-balloon.svg"
                                onTriggered: if (window.channelActionsVisible) userPickerPopup.showConversations()
                            }
                            HeaderActionItem {
                                objectName: "newChannelAction"
                                text: qsTr("New channel")
                                icon.source: "qrc:/sidebar-icons/add.svg"
                                onTriggered: {
                                    const target = window.controller.sidebarTeamTarget()
                                    channelActionsMenu.deferAction(function() { window.openChannelCreation(String(target.account || ""), String(target.team || "")) })
                                }
                            }
                            HeaderActionItem {
                                objectName: "browsePublicChannelsAction"
                                text: qsTr("Browse public channels")
                                icon.source: "qrc:/sidebar-icons/menu-folder.svg"
                                onTriggered: if (window.channelActionsVisible) directoryPopup.chooseTeam()
                            }
                            HeaderActionItem {
                                objectName: "addTeamAction"
                                text: qsTr("Add another team")
                                icon.source: "qrc:/sidebar-icons/add.svg"
                                onTriggered: if (window.channelActionsVisible) joinTeamPopup.showTeams()
                            }
                            HeaderActionItem {
                                objectName: "userGroupsAction"
                                text: qsTr("User groups")
                                icon.source: "qrc:/sidebar-icons/members.svg"
                                onTriggered: if (window.channelActionsVisible) userGroupsPopup.showGroups()
                            }
                            HeaderActionItem {
                                objectName: "applicationSettingsAction"
                                text: qsTr("Settings")
                                icon.source: "qrc:/sidebar-icons/menu-settings.svg"
                                onTriggered: applicationSettingsPopup.open()
                            }
                            HeaderActionItem {
                                objectName: "updatesAction"
                                visible: !!window.updater
                                text: qsTr("Updates")
                                icon.source: "qrc:/sidebar-icons/refresh.svg"
                                onTriggered: { updateNotice.close(); updates.open() }
                            }
                            HeaderActionItem {
                                objectName: "aboutAction"
                                text: qsTr("About")
                                icon.source: "qrc:/sidebar-icons/menu-info.svg"
                                onTriggered: aboutPopup.open()
                            }
                            HeaderActionItem {
                                objectName: "myProfileAction"
                                text: qsTr("My profile")
                                icon.source: "image://sidebar-icons/member/b7ced9"
                                enabled: window.controller.accountId.length > 0
                                onTriggered: if (window.channelActionsVisible)
                                    profilePopup.showProfile(window.controller.accountId, window.controller.ownProfileId())
                            }
                            HeaderActionItem {
                                objectName: "myStatusAction"
                                text: qsTr("Set status")
                                icon.source: "qrc:/sidebar-icons/emoji.svg"
                                enabled: window.controller.accountId.length > 0 && window.controller.ownProfileId().length > 0
                                onTriggered: {
                                    const account = window.controller.accountId
                                    const user = window.controller.ownProfileId()
                                    channelActionsMenu.deferAction(function() { ownStatusPopup.showStatus(account, user) })
                                }
                            }
                        }
                        Menu {
                            id: conversationMenu
                            property BackLayer backLayer: BackLayer { surface: conversationMenu }
                            objectName: "conversationActionsMenu"
                            property var state: ({})
                            property var pendingDetails: null
                            function showChannelDetails(action) {
                                const context = String(window.controller.channelDetails().context || "")
                                if (!context.length) return
                                pendingDetails = { action: action, context: context }
                                if (visible) close()
                                else Qt.callLater(openPendingDetails)
                            }
                            function openPendingDetails() {
                                if (!pendingDetails || visible) return
                                const request = pendingDetails
                                pendingDetails = null
                                if (window.chatVisible && String(window.controller.channelDetails().context || "") === request.context)
                                    window.openChannelDetails(window.controller.channelDetails(), request.action, false)
                            }
                            onClosed: Qt.callLater(openPendingDetails)
                            readonly property bool thread: !!window.controller.rootId.length
                            readonly property bool currentCall: !!window.mobileCalls && window.mobileCalls.active && !window.mobileCalls.finished
                                && window.mobileCalls.accountId === window.controller.accountId
                                && window.mobileCalls.channelId === window.controller.channelId
                            onAboutToShow: {
                                state = window.controller.conversationMenuState()
                                if (!thread && (state.direct || state.group) && window.mobileCalls && window.mobileCalls.available)
                                    window.controller.checkCallsSupport()
                            }
                            Connections {
                                target: window.controller
                                function onChannelChanged() { conversationMenu.state = window.controller.conversationMenuState() }
                                function onAccountChanged() { conversationMenu.state = window.controller.conversationMenuState() }
                            }
                            popupType: Popup.Item
                            width: Math.min(280, window.width - 24)
                            x: conversationMenuButton.width - width
                            y: conversationMenuButton.height + 4
                            padding: 6
                            margins: 8
                            background: Rectangle {
                                radius: 12
                                color: MobileTheme.surface
                                border.color: MobileTheme.divider
                                border.width: 1
                            }
                            HeaderActionItem {
                                objectName: "searchConversationAction"
                                text: qsTr("Search in conversation")
                                icon.source: "qrc:/sidebar-icons/search.svg"
                                enabled: window.controller.canSend
                                onTriggered: window.controller.searchConversation()
                            }
                            HeaderActionItem {
                                objectName: "copyConversationReferenceAction"
                                visible: window.controller.canCopyChannelReference
                                icon.source: "qrc:/sidebar-icons/copy.svg"
                                text: qsTr("Copy reference")
                                enabled: window.controller.canCopyChannelReference
                                onTriggered: window.controller.copyChannelReference()
                            }
                            HeaderActionItem {
                                objectName: "copyConversationLinkAction"
                                icon.source: "qrc:/sidebar-icons/link.svg"
                                text: conversationMenu.thread ? qsTr("Copy link to thread") : qsTr("Copy link to chat")
                                enabled: !!conversationMenu.state.copyLink
                                onTriggered: window.controller.copyChannelLink()
                            }
                            HeaderActionItem {
                                objectName: "addChannelBookmark"
                                visible: !conversationMenu.thread && window.controller.bookmarks.available
                                enabled: !window.controller.bookmarks.busy && window.controller.bookmarks.rows.length < 50
                                text: qsTr("Add bookmark…")
                                icon.source: "qrc:/sidebar-icons/link.svg"
                                onTriggered: bookmarkDialog.edit({})
                            }
                            HeaderActionItem {
                                objectName: "toggleConversationFavoriteAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.favorite
                                text: conversationMenu.state.isFavorite ? qsTr("Remove from Favorites") : qsTr("Add to Favorites")
                                icon.source: "qrc:/sidebar-icons/heart-filled.svg"
                                enabled: window.controller.canSend
                                onTriggered: window.controller.setChannelFavorite(String(conversationMenu.state.context),
                                    "", !conversationMenu.state.isFavorite)
                            }
                            HeaderActionItem {
                                objectName: "moveConversationToCategoryMenu"
                                visible: !conversationMenu.thread && !!conversationMenu.state.categories
                                text: qsTr("Move to category…")
                                icon.source: "qrc:/sidebar-icons/menu-folder.svg"
                                enabled: window.controller.canSend
                                onTriggered: {
                                    categoryPopup.showTarget(conversationMenu.state.categoryTarget, null)
                                    categoryPopup.mode = "move"
                                }
                            }
                            HeaderActionItem {
                                objectName: "removeConversationFromCategoryAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.customCategory
                                text: qsTr("Remove from category")
                                icon.source: "qrc:/sidebar-icons/menu-folder.svg"
                                enabled: window.controller.canSend
                                onTriggered: {
                                    categoryPopup.showTarget(conversationMenu.state.categoryTarget, null)
                                    categoryPopup.submit("removeCategory", "")
                                }
                            }
                            HeaderActionItem {
                                objectName: "toggleConversationMuteAction"
                                visible: !conversationMenu.thread
                                icon.source: "qrc:/sidebar-icons/bell.svg"
                                text: window.controller.channelMuted ? qsTr("Unmute conversation")
                                                                      : qsTr("Mute conversation")
                                enabled: window.controller.canSend
                                onTriggered: window.controller.toggleChannelMuted()
                            }
                            HeaderActionItem {
                                visible: window.controller.rootId.length > 0
                                icon.source: "qrc:/sidebar-icons/bell.svg"
                                text: window.controller.threadFollowing ? qsTr("Unfollow thread") : qsTr("Follow thread")
                                enabled: window.controller.canToggleThreadFollowing
                                onTriggered: window.controller.toggleThreadFollowing()
                            }
                            HeaderActionItem {
                                objectName: "mobileCallAction"
                                visible: !!window.mobileCalls && !conversationMenu.thread
                                    && (conversationMenu.currentCall || (window.mobileCalls.available
                                        && window.controller.callsSupported && window.controller.canSend
                                        && (conversationMenu.state.direct || conversationMenu.state.group)))
                                icon.source: "qrc:/sidebar-icons/call-start.svg"
                                text: conversationMenu.currentCall ? qsTr("Return to call") : qsTr("Start audio call")
                                enabled: !!window.mobileCalls && (conversationMenu.currentCall
                                    || (!window.mobileCalls.active && !window.mobileCalls.pending && !window.mobileCalls.incoming
                                        && !window.controller.voiceBusy && window.controller.canSend))
                                onTriggered: if (window.mobileCalls)
                                    window.mobileCalls.join(window.controller.accountId,
                                        window.controller.channelId, window.controller.channelTitle)
                            }
                            HeaderActionItem {
                                objectName: "ktalkCallAction"
                                visible: window.controller.ktalkAvailable
                                icon.source: "qrc:/sidebar-icons/call-start.svg"
                                text: qsTr("Start KTalk Meeting")
                                enabled: window.controller.canSend && !window.controller.voiceBusy
                                onTriggered: ktalkPopup.confirmMeeting()
                            }
                            HeaderActionItem {
                                objectName: "createPollAction"
                                text: qsTr("Create poll")
                                icon.source: "qrc:/sidebar-icons/menu-poll.svg"
                                enabled: window.controller.canSend && !!conversationMenu.state.poll
                                    && !window.controller.voiceBusy && !window.controller.importingFiles
                                onTriggered: newPollPopup.showEditor()
                            }
                            HeaderActionItem {
                                objectName: "viewConversationProfileAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.direct
                                text: qsTr("View Profile")
                                icon.source: "qrc:/sidebar-icons/members.svg"
                                enabled: !!window.controller.channelProfileId.length
                                onTriggered: profilePopup.showProfile(window.controller.accountId, window.controller.channelProfileId)
                            }
                            HeaderActionItem {
                                objectName: "convertGroupMessageAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.group
                                enabled: window.controller.canSend
                                text: qsTr("Convert to private channel…")
                                icon.source: "qrc:/sidebar-icons/edit.svg"
                                onTriggered: conversationMenu.showChannelDetails("convert")
                            }
                            HeaderActionItem {
                                objectName: "viewChannelDetailsAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.teamChannel
                                text: qsTr("Channel properties…")
                                icon.source: "qrc:/sidebar-icons/menu-info.svg"
                                onTriggered: conversationMenu.showChannelDetails("")
                            }
                            HeaderActionItem {
                                objectName: "viewChannelMembersAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.teamChannel
                                text: qsTr("View channel members")
                                icon.source: "qrc:/sidebar-icons/members.svg"
                                enabled: window.controller.canSend
                                onTriggered: directoryPopup.showMembers()
                            }
                            HeaderActionItem {
                                objectName: "leaveConversationAction"
                                visible: !conversationMenu.thread && !!conversationMenu.state.teamChannel
                                enabled: window.controller.canSend
                                text: qsTr("Leave channel…")
                                icon.source: "qrc:/sidebar-icons/menu-logout.svg"
                                onTriggered: conversationMenu.showChannelDetails("leave")
                            }
                            HeaderActionItem {
                                visible: !window.controller.rootId.length
                                icon.source: "qrc:/sidebar-icons/pin.svg"
                                text: qsTr("Pinned messages")
                                enabled: window.controller.channelId.length > 0 && !window.controller.rootId.length
                                onTriggered: window.controller.openPinnedPosts()
                            }
                        }
                    }
                    ToolButton {
                        id: addServerButton
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        visible: window.catalogReady && !window.loginVisible && !window.backAvailable()
                        width: 48
                        height: 48
                        icon.source: "qrc:/sidebar-icons/add.svg"
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: qsTr("Add server")
                        onClicked: window.openLogin("")
                    }
                    ToolButton {
                        id: editWorkspaceButton
                        objectName: "serversEditLayout"
                        anchors.right: addServerButton.left
                        anchors.verticalCenter: parent.verticalCenter
                        visible: addServerButton.visible && window.controller.hasAccounts
                        width: 48
                        height: 48
                        icon.source: "qrc:/sidebar-icons/menu-settings.svg"
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: qsTr("Edit layout")
                        onClicked: if (!window.detailPageVisible && workspaceLayoutPage.prepare())
                            navigationStack.push(workspaceLayoutPage, StackView.Immediate)
                    }
                    ToolButton {
                        id: channelSearchButton
                        objectName: "channelSearchButton"
                        anchors.right: conversationMenuButton.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 40
                        height: 48
                        visible: window.channelActionsVisible && !window.channelSearchActive
                        icon.source: "qrc:/sidebar-icons/search.svg"
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: qsTr("Search conversations")
                        onClicked: window.openChannelSearch()
                    }
                    TextField {
                        id: channelSearchField
                        objectName: "conversationSearch"
                        readonly property string treeFilter: window.activityTab ? "" : text.trim()
                        anchors.left: backButton.right
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 4
                        anchors.rightMargin: 8
                        height: 44
                        visible: window.channelSearchActive
                        font.pixelSize: 16
                        leftPadding: 8
                        rightPadding: 8
                        verticalAlignment: TextInput.AlignVCenter
                        color: MobileTheme.headerText
                        placeholderTextColor: MobileTheme.headerText
                        placeholderText: qsTr("Search conversations")
                        inputMethodHints: Qt.ImhNoPredictiveText
                        background: Rectangle { color: "transparent" }
                        onTextChanged: if (window.channelSearchActive) window.controller.setConversationSearch(text)
                    }
                    Row {
                        id: draftRemovalActions
                        objectName: "draftRemovalActions"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        visible: window.collectionVisible && !window.loginVisible
                            && window.controller.collection.mode === 2
                            && !window.controller.collection.scheduledOpen
                            && window.controller.collection.pendingDraftRemovalCount > 0
                        ToolButton {
                            objectName: "undoDraftRemovalButton"
                            width: 44
                            height: 48
                            icon.source: Qt.resolvedUrl("icons/reply.svg")
                            icon.width: 24
                            icon.height: 24
                            icon.color: MobileTheme.headerText
                            Accessible.name: qsTr("Undo last draft removal")
                            onClicked: window.controller.collection.undoDraftRemoval()
                        }
                        ToolButton {
                            id: confirmDraftRemovals
                            objectName: "confirmDraftRemovalsButton"
                            width: Math.max(56, implicitWidth)
                            height: 48
                            icon.source: "qrc:/sidebar-icons/trash.svg"
                            icon.width: 22
                            icon.height: 22
                            icon.color: MobileTheme.headerText
                            display: AbstractButton.TextBesideIcon
                            text: String(window.controller.collection.pendingDraftRemovalCount)
                            Accessible.name: qsTr("Delete %n draft(s)", "", window.controller.collection.pendingDraftRemovalCount)
                            palette.buttonText: MobileTheme.headerText
                            font.bold: true
                            onClicked: window.controller.collection.commitDraftRemovals()
                        }
                    }
                    RowLayout {
                        objectName: "messageTextToolbar"
                        anchors.fill: parent
                        visible: window.textSelectionMode
                        spacing: 2
                        ToolButton {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            icon.source: Qt.resolvedUrl("icons/close.svg")
                            icon.color: MobileTheme.headerText
                            Accessible.name: qsTr("Cancel selection")
                            onClicked: postActions.selectionTarget = null
                        }
                        ToolButton {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            text: qsTr("Select all")
                            palette.buttonText: MobileTheme.headerText
                            onClicked: if (postActions.selectionEditor) postActions.selectionEditor.selectAll()
                        }
                        ToolButton {
                            objectName: "copyMessageSelectionButton"
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            enabled: !!postActions.selectionEditor && postActions.selectionEditor.selectedText.length > 0
                            icon.source: "qrc:/sidebar-icons/copy.svg"
                            icon.color: MobileTheme.headerText
                            Accessible.name: qsTr("Copy")
                            onClicked: {
                                postActions.selectionEditor.copy()
                                postActions.selectionTarget = null
                            }
                        }
                        ToolButton {
                            objectName: "quoteMessageSelectionButton"
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            visible: postActions.details.quote === true
                            enabled: !!postActions.selectionEditor && postActions.selectionEditor.selectedText.trim().length > 0
                            icon.source: Qt.resolvedUrl("icons/reply.svg")
                            icon.color: MobileTheme.headerText
                            Accessible.name: qsTr("Quote")
                            onClicked: postActions.acceptQuoteSelection()
                        }
                    }
                    RowLayout {
                        objectName: "postSelectionToolbar"
                        anchors.fill: parent
                        visible: window.postSelectionMode
                        spacing: 2
                        ToolButton {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            icon.source: Qt.resolvedUrl("icons/close.svg")
                            icon.width: 24
                            icon.height: 24
                            icon.color: MobileTheme.headerText
                            Accessible.name: qsTr("Cancel selection")
                            onClicked: window.controller.clearPostSelection()
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("%1 selected").arg(window.controller.selectedPostIds.length)
                            font.bold: true
                            color: MobileTheme.headerText
                            elide: Text.ElideRight
                        }
                        ToolButton {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            icon.source: "qrc:/sidebar-icons/copy.svg"
                            icon.width: 24
                            icon.height: 24
                            icon.color: MobileTheme.headerText
                            Accessible.name: qsTr("Copy selected messages")
                            onClicked: window.controller.copySelectedPosts()
                        }
                        ToolButton {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            enabled: window.controller.selectedPostsDeletable
                            icon.source: "qrc:/sidebar-icons/trash.svg"
                            icon.width: 24
                            icon.height: 24
                            icon.color: enabled ? MobileTheme.headerText : MobileTheme.secondaryText
                            Accessible.name: qsTr("Delete selected messages")
                            onClicked: {
                                selectionDelete.expected = window.controller.selectedPostIds.slice()
                                selectionDelete.open()
                            }
                        }
                    }
                    Item {
                        id: navigationTitle
                        objectName: "mobileNavigationTitle"
                        visible: !window.channelSearchActive && !window.postSelectionMode && !window.textSelectionMode
                        anchors.centerIn: parent
                        width: Math.max(0, parent.width - 2 * (Math.max(backButton.visible ? backButton.width : 0,
                                (conversationMenuButton.visible ? conversationMenuButton.width : 0)
                                    + (channelSearchButton.visible ? channelSearchButton.width : 0),
                                (addServerButton.visible ? addServerButton.width : 0)
                                    + (editWorkspaceButton.visible ? editWorkspaceButton.width : 0),
                                draftRemovalActions.visible ? draftRemovalActions.width : 0) + 4))
                        height: parent.height
                        clip: true
                        readonly property string text: window.loginVisible ? (window.controller.hasAccounts ? qsTr("Sign in") : qsTr("MatterLeast"))
                            : !window.catalogReady ? qsTr("MatterLeast")
                            : window.chatVisible ? window.controller.channelTitle
                            : window.collectionVisible ? (window.controller.collection.scheduledOpen
                                ? qsTr("Scheduled messages") : window.controller.collection.title)
                            : window.teamTitleVisible ? window.controller.sidebarTeamTitle
                                + (window.controller.sidebarTeamCount > 1
                                    ? "  ·  " + window.controller.sidebarTeamPosition + "/" + window.controller.sidebarTeamCount : "")
                            : window.controller.accountId.length > 0 ? qsTr("Conversations") : qsTr("Servers")
                        readonly property bool threadLink: window.chatVisible && window.controller.rootId.length > 0
                        Accessible.role: threadLink ? Accessible.Link
                            : window.teamTitleVisible && window.controller.sidebarTeamCount > 1
                                ? Accessible.Button : Accessible.StaticText
                        Accessible.name: text
                        Accessible.onPressAction: activateTitle()
                        function activateTitle() {
                            if (!titleTap.enabled)
                                return
                            if (threadLink)
                                window.controller.openThreadRootInChannel()
                            else if (window.teamTitleVisible && window.controller.sidebarTeamCount > 1)
                                teamMenu.openChoices()
                        }
                        readonly property bool previousAvailable: window.historyGestureAvailable
                            && (window.teamTitleVisible ? window.controller.sidebarTeamCount > 1
                                : window.controller.canHistoryBack)
                        readonly property bool nextAvailable: window.historyGestureAvailable
                            && (window.teamTitleVisible ? window.controller.sidebarTeamCount > 1
                                : window.controller.canHistoryForward)
                        readonly property real pageSpan: Math.max(1, width)
                        property real swipeOffset: 0
                        property bool swiping: false
                        property bool finishingSwipe: false
                        property bool teamSwipe: false
                        property string sourceTitle: ""
                        property string previousTitle: ""
                        property string nextTitle: ""
                        function beginSwipe() {
                            if (swipeSettle.running || !window.historyGestureAvailable)
                                return
                            sourceTitle = text
                            teamSwipe = window.teamTitleVisible
                            previousTitle = teamSwipe ? window.controller.sidebarTeamSwipeTitle(false)
                                : window.controller.historySwipeTitle(false)
                            nextTitle = teamSwipe ? window.controller.sidebarTeamSwipeTitle(true)
                                : window.controller.historySwipeTitle(true)
                            swiping = true
                        }
                        function updateSwipe(distance) {
                            if (!swiping || swipeSettle.running)
                                return
                            const available = distance > 0 ? previousTitle.length > 0 : nextTitle.length > 0
                            swipeOffset = Math.max(-pageSpan, Math.min(pageSpan, available ? distance : distance * 0.16))
                        }
                        function finishSwipe(accept) {
                            if (!swiping || finishingSwipe)
                                return
                            finishingSwipe = true
                            const forward = swipeOffset < 0
                            const neighbor = forward ? nextTitle : previousTitle
                            let moved = false
                            if (accept && neighbor.length > 0 && window.historyGestureAvailable
                                    && Math.abs(swipeOffset) >= Math.min(64, pageSpan * 0.4)) {
                                moved = teamSwipe ? window.controller.switchSidebarTeam(forward)
                                    : window.moveHistory(forward)
                            }
                            swipeSettle.to = moved ? (forward ? -pageSpan : pageSpan) : 0
                            swipeSettle.start()
                        }
                        NumberAnimation {
                            id: swipeSettle
                            target: navigationTitle
                            property: "swipeOffset"
                            duration: 180
                            easing.type: Easing.OutCubic
                            onFinished: {
                                navigationTitle.swipeOffset = 0
                                navigationTitle.swiping = false
                                navigationTitle.finishingSwipe = false
                            }
                        }
                        component TitlePage: Label {
                            width: navigationTitle.pageSpan
                            height: navigationTitle.height
                            leftPadding: 2
                            rightPadding: 2
                            font.pixelSize: 20
                            font.bold: true
                            color: MobileTheme.headerText
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                            Accessible.ignored: true
                        }
                        TitlePage {
                            x: navigationTitle.swipeOffset
                            text: navigationTitle.swiping ? navigationTitle.sourceTitle : navigationTitle.text
                            font.underline: navigationTitle.threadLink && !navigationTitle.swiping
                            opacity: titleTap.pressed && navigationTitle.threadLink ? 0.65 : 1
                        }
                        TitlePage {
                            objectName: "previousNavigationTitle"
                            x: navigationTitle.swipeOffset - navigationTitle.pageSpan
                            visible: navigationTitle.swiping && navigationTitle.previousTitle.length > 0
                            text: navigationTitle.previousTitle
                        }
                        TitlePage {
                            objectName: "nextNavigationTitle"
                            x: navigationTitle.swipeOffset + navigationTitle.pageSpan
                            visible: navigationTitle.swiping && navigationTitle.nextTitle.length > 0
                            text: navigationTitle.nextTitle
                        }
                        // Separate moving titles without reserving space in the resting header.
                        Rectangle {
                            x: navigationTitle.swipeOffset
                            anchors.verticalCenter: parent.verticalCenter
                            width: 1
                            height: 24
                            color: MobileTheme.secondaryText
                            opacity: 0.55
                            visible: navigationTitle.swiping && navigationTitle.previousTitle.length > 0
                        }
                        Rectangle {
                            x: navigationTitle.pageSpan + navigationTitle.swipeOffset
                            anchors.verticalCenter: parent.verticalCenter
                            width: 1
                            height: 24
                            color: MobileTheme.secondaryText
                            opacity: 0.55
                            visible: navigationTitle.swiping && navigationTitle.nextTitle.length > 0
                        }
                        // Keep the gesture in the header: the Android screen edges
                        // and the conversation timeline retain their own gestures.
                        DragHandler {
                            id: historySwipe
                            objectName: "historySwipe"
                            enabled: !navigationTitle.finishingSwipe && (navigationTitle.previousAvailable || navigationTitle.nextAvailable)
                            target: null
                            xAxis.enabled: true
                            yAxis.enabled: false
                            onActiveChanged: if (active) {
                                navigationTitle.beginSwipe()
                                navigationTitle.updateSwipe(activeTranslation.x)
                            }
                            onActiveTranslationChanged: if (active)
                                navigationTitle.updateSwipe(activeTranslation.x)
                            onGrabChanged: function(transition, point) {
                                if (transition === PointerDevice.UngrabExclusive)
                                    navigationTitle.finishSwipe(true)
                                else if (transition === PointerDevice.CancelGrabExclusive)
                                    navigationTitle.finishSwipe(false)
                            }
                        }
                        TapHandler {
                            id: titleTap
                            enabled: !navigationTitle.swiping && (navigationTitle.threadLink
                                ? window.headerInteractionAvailable : window.teamTitleVisible && window.historyGestureAvailable)
                            gesturePolicy: TapHandler.DragThreshold
                            onTapped: navigationTitle.activateTitle()
                            onLongPressed: {
                                if (!window.teamTitleVisible)
                                    return
                                const target = window.controller.sidebarTeamTarget()
                                if (target.account)
                                    categoryPopup.showTarget(target)
                            }
                        }
                        Menu {
                            id: teamMenu
                            objectName: "sidebarTeamMenu"
                            popupType: Popup.Item
                            property BackLayer backLayer: BackLayer { surface: teamMenu }
                            property var choices: []
                            x: Math.max(0, (navigationTitle.width - width) / 2)
                            y: navigationTitle.height
                            function openChoices() {
                                choices = window.controller.sidebarTeamChoices()
                                if (choices.length > 1) open()
                            }
                            Instantiator {
                                model: teamMenu.choices
                                onObjectAdded: function(index, object) { teamMenu.insertItem(index, object) }
                                onObjectRemoved: function(index, object) { teamMenu.removeItem(object) }
                                delegate: MenuItem {
                                    required property var modelData
                                    text: modelData.title
                                    checkable: true
                                    checked: modelData.selected
                                    onTriggered: window.controller.selectSidebarTeam(modelData.account, modelData.team)
                                }
                            }
                        }
                        TapHandler {
                            enabled: !navigationTitle.swiping && window.chatVisible && window.controller.channelProfileId.length > 0
                            onTapped: profilePopup.showProfile(window.controller.accountId, window.controller.channelProfileId)
                        }
                    }
                }
            }
            Rectangle {
                id: callBanner
                anchors.top: mobileHeader.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                visible: !!window.mobileCalls && (window.mobileCalls.incoming || window.mobileCalls.active || window.mobileCalls.pending)
                height: visible ? 42 : 0
                color: MobileTheme.headerBackground
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 8
                    Label {
                        Layout.fillWidth: true
                        text: !window.mobileCalls ? "" : window.mobileCalls.incoming
                            ? qsTr("Incoming call · %1").arg(window.mobileCalls.title)
                            : qsTr("Call · %1").arg(window.mobileCalls.title)
                        elide: Text.ElideRight
                        color: MobileTheme.dark ? "#75d6a4" : "#17644e"
                        TapHandler { onTapped: callPopup.open() }
                    }
                    ToolButton {
                        icon.source: "qrc:/sidebar-icons/call-start.svg"
                        Accessible.name: qsTr("Return to call")
                        onClicked: callPopup.open()
                    }
                    ToolButton {
                        icon.source: "qrc:/sidebar-icons/call-end.svg"
                        icon.color: MobileTheme.dark ? "#ef7777" : "#a52d35"
                        Accessible.name: qsTr("Leave call")
                        onClicked: if (window.mobileCalls) window.mobileCalls.leave()
                    }
                }
            }
            Item {
                id: pageLoader
                objectName: "mobilePageLoader"
                anchors.top: callBanner.bottom
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                // Keep one bounded sidebar presentation while navigating within a
                // workspace. Recreating TreeView loses its scroll and expansion
                // geometry even when the underlying sidebar model is unchanged.
                readonly property bool showSidebar: sidebarLoader.active && !window.loginVisible
                    && !window.chatVisible && !window.collectionVisible
                readonly property var item: showSidebar ? sidebarLoader.item : contentLoader.item
                // The ApplicationWindow content already excludes its safe-area
                // margins and may have been resized by Android. Subtract only the
                // residual intersection, never the keyboard's entire height.
                readonly property real keyboardInset: window.detailPageVisible || window.keyboardTop < 0 ? 0
                    : Math.max(0, Math.min(height, window.detailKeyboardInset))
                Loader {
                    id: sidebarLoader
                    anchors.fill: parent
                    // The hidden sidebar must not be resized by the chat composer IME.
                    anchors.bottomMargin: visible ? pageLoader.keyboardInset : 0
                    active: window.catalogReady && window.controller.accountId.length > 0
                    visible: pageLoader.showSidebar
                    enabled: visible
                    sourceComponent: channelPage
                }
                Loader {
                    id: contentLoader
                    anchors.fill: parent
                    anchors.bottomMargin: pageLoader.keyboardInset
                    active: window.catalogReady && !pageLoader.showSidebar
                    visible: active
                    onLoaded: if (window.pendingScopedSearchFocus) Qt.callLater(window.focusPendingScopedSearch)
                    sourceComponent: window.loginVisible ? loginPage
                                   : window.chatVisible ? conversationPage
                                   : window.collectionVisible ? collectionPage
                                   : accountsPage
                }
            }

            Rectangle {
                id: notice
                readonly property var notificationData: window.controller.notification
                anchors.top: callBanner.bottom
                anchors.topMargin: 6
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: 8
                z: 20
                radius: 10
                color: MobileTheme.surface
                border.color: MobileTheme.divider
                height: noticeContent.implicitHeight + 16
                visible: !!notificationData.token && window.catalogReady && !window.loginVisible && window.active
                    && window.activeBackPopup === null
                RowLayout {
                    id: noticeContent
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 3
                        Label {
                            Layout.fillWidth: true
                            text: String(notice.notificationData.account || "")
                            visible: text.length > 0
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.pixelSize: 12
                            color: MobileTheme.secondaryText
                        }
                        Label {
                            Layout.fillWidth: true
                            text: String(notice.notificationData.title || "")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.bold: true
                        }
                        Label {
                            Layout.fillWidth: true
                            text: String(notice.notificationData.body || "")
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                        TapHandler {
                            enabled: !!notice.notificationData.actionable
                            onTapped: window.controller.activateNotification(String(notice.notificationData.token))
                        }
                    }
                    ToolButton {
                        text: "×"
                        Accessible.name: qsTr("Dismiss notification")
                        onClicked: window.controller.dismissNotification(String(notice.notificationData.token))
                    }
                }
            }

        }
    }

    Component {
        id: accountsPage
        Item {
            objectName: "serversPage"
            TreeView {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: serversTree
                anchors.fill: parent
                anchors.topMargin: 6
                clip: true
                model: window.controller.workspace
                columnWidthProvider: function(column) { return width }
                property bool expansionPending: false
                function expandBranches() {
                    if (expansionPending)
                        return
                    expansionPending = true
                    Qt.callLater(function() {
                        expansionPending = false
                        serversTree.expandRecursively(-1)
                    })
                }
                Component.onCompleted: expandBranches()
                Connections {
                    target: window.controller.workspace
                    function onRowsInserted() { serversTree.expandBranches() }
                    function onModelReset() { serversTree.expandBranches() }
                }
                delegate: Item {
                    id: serverRow
                    required property int row
                    required property int depth
                    required property bool expanded
                    required property bool hasChildren
                    required property var display
                    required property int nodeKind
                    required property string accountId
                    required property string viewId
                    required property var connectionState
                    required property var status
                    required property bool active
                    readonly property bool isAccount: nodeKind === 2
                    readonly property bool isProfile: nodeKind === 0
                    readonly property int connectionStateValue: isAccount ? Number(connectionState) : 0
                    readonly property color stateColor: connectionStateValue === 2 ? "#26a566"
                        : connectionStateValue === 1 || connectionStateValue === 5 ? "#d99621"
                        : connectionStateValue === 3 || connectionStateValue === 4 ? "#c74f44" : MobileTheme.secondaryText
                    implicitWidth: serversTree.width
                    implicitHeight: 56
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 4
                        radius: 6
                        color: serverRow.active ? MobileTheme.headerBackground
                             : serverRow.isProfile ? MobileTheme.surface : "transparent"
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12 + Math.min(2, serverRow.depth) * 14
                        anchors.rightMargin: 8
                        spacing: 4
                        ItemDelegate {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumWidth: 0
                            leftPadding: 4
                            rightPadding: 4
                            contentItem: RowLayout {
                                spacing: 10
                                Item {
                                    visible: serverRow.isAccount
                                    Layout.preferredWidth: 22
                                    Layout.preferredHeight: 22
                                    Rectangle {
                                        anchors.centerIn: parent
                                        width: 15
                                        height: 15
                                        radius: width / 2
                                        border.width: 1.5
                                        border.color: serverRow.stateColor
                                        color: serverRow.connectionStateValue === 0 ? "transparent" : serverRow.stateColor
                                        Image {
                                            anchors.centerIn: parent
                                            width: 12
                                            height: 12
                                            source: Qt.resolvedUrl("icons/check.svg")
                                            visible: serverRow.connectionStateValue === 2
                                        }
                                    }
                                }
                                Column {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    Layout.preferredWidth: 0
                                    Label {
                                        width: parent.width
                                        text: String(serverRow.display || "")
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        font.pixelSize: 16
                                        font.bold: !serverRow.isAccount || serverRow.active
                                        color: MobileTheme.primaryText
                                    }
                                    Label {
                                        width: parent.width
                                        visible: serverRow.isAccount && (serverRow.connectionStateValue === 3
                                                                         || serverRow.connectionStateValue === 4)
                                        text: String(serverRow.status || "")
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        font.pixelSize: 13
                                        color: MobileTheme.secondaryText
                                    }
                                }
                                Image {
                                    visible: serverRow.isProfile && serverRow.hasChildren
                                    Layout.preferredWidth: 20
                                    Layout.preferredHeight: 20
                                    source: Qt.resolvedUrl("icons/chevron-right.svg")
                                    rotation: serverRow.expanded ? 90 : 0
                                    Behavior on rotation { NumberAnimation { duration: 120 } }
                                }
                            }
                            Accessible.description: String(serverRow.status || "")
                            onClicked: {
                                if (serverRow.isProfile) {
                                    serversTree.toggleExpanded(serverRow.row)
                                } else if (serverRow.isAccount && window.controller.requiresLogin(serverRow.accountId)) {
                                    window.openLogin(serverRow.accountId)
                                } else {
                                    window.controller.openWorkspace(serverRow.viewId,
                                        serverRow.isAccount ? serverRow.accountId : "")
                                }
                            }
                        }
                        ToolButton {
                            visible: serverRow.nodeKind === 1 && serverRow.hasChildren
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 48
                            icon.source: Qt.resolvedUrl("icons/chevron-right.svg")
                            icon.width: 20
                            icon.height: 20
                            icon.color: MobileTheme.secondaryText
                            rotation: serverRow.expanded ? 90 : 0
                            Behavior on rotation { NumberAnimation { duration: 120 } }
                            Accessible.name: serverRow.expanded ? qsTr("Collapse") : qsTr("Expand")
                            onClicked: serversTree.toggleExpanded(serverRow.row)
                        }
                        ToolButton {
                            visible: serverRow.isAccount
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 48
                            enabled: serverRow.connectionStateValue === 0 || serverRow.connectionStateValue === 2
                                     || serverRow.connectionStateValue === 3 || serverRow.connectionStateValue === 4
                            icon.source: "qrc:/sidebar-icons/menu-power.svg"
                            icon.width: 22
                            icon.height: 22
                            icon.color: enabled ? MobileTheme.secondaryText : MobileTheme.divider
                            Accessible.name: serverRow.connectionStateValue === 2 ? qsTr("Disconnect") : qsTr("Connect")
                            onClicked: {
                                if (window.controller.requiresLogin(serverRow.accountId))
                                    window.openLogin(serverRow.accountId)
                                else
                                    window.controller.toggleServerConnection(serverRow.viewId, serverRow.accountId)
                            }
                        }
                        ToolButton {
                            visible: serverRow.isAccount
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 48
                            icon.source: "qrc:/sidebar-icons/menu-settings.svg"
                            icon.width: 22
                            icon.height: 22
                            icon.color: MobileTheme.secondaryText
                            Accessible.name: qsTr("Server settings")
                            onClicked: serverSettings.edit(serverRow.accountId)
                        }
                    }
                }
                ScrollBar.vertical: ScrollBar {}
            }

        }
    }
    Component {
        id: loginPage
        // One-way geometry: the viewport fixes the column width, and the
        // children determine its height. No layout negotiation on text edits.
        MobileScrollView {
            id: loginScroll
            property bool suggestSso: false
            Component.onCompleted: {
                const fields = window.controller.beginLogin(window.loginAccountId)
                serverField.text = String(fields.server || "")
                userField.text = String(fields.login || "")
                loginAlias.text = String(fields.alias || "")
                loginMirrors.text = String(fields.mirrors || "")
                window.controller.requestSignInOptions(serverField.text)
            }
            Component.onDestruction: {
                if (window.controller) window.controller.clearLoginHint()
            }
            function beginSso(index) {
                suggestSso = false
                window.showLogin = true
                window.controller.startSso(index, loginMirrors.text, loginAlias.text)
            }
            Connections {
                target: window.controller
                function onStatusChanged() {
                    if (!window.controller.busy && window.controller.status.length)
                        loginScroll.contentItem.contentY = 0
                }
                function onSsoSuggested() {
                    if (loginScroll.suggestSso && window.active && window.loginVisible
                            && !tokenMode.checked && !passwordField.text.length
                            && !window.controller.ssoPending && !window.controller.busy)
                        loginScroll.beginSso(0)
                }
            }
            contentWidth: availableWidth
            contentHeight: loginForm.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            Column {
                id: loginForm
                width: loginScroll.availableWidth
                padding: 20
                spacing: 14
                Label {
                    visible: !window.controller.hasAccounts
                    width: serverField.width
                    text: qsTr("Connect to your Mattermost server")
                    font.pixelSize: 26
                    font.bold: true
                    wrapMode: Text.WordWrap
                }
                LoginFeedback {
                    width: serverField.width
                    summary: window.controller.status
                    details: window.controller.statusDetails
                }
                Label {
                    text: qsTr("Server URL")
                    font.pixelSize: 16
                }
                TextField {
                    id: serverField
                    objectName: "loginServerField"
                    width: loginForm.width - 2 * loginForm.padding
                    height: 52
                    font.pixelSize: 17
                    onTextChanged: if (passwordField) passwordField.discardSecret()
                    onTextEdited: {
                        loginScroll.suggestSso = true
                        window.controller.clearLoginHint()
                    }
                    onEditingFinished: window.controller.requestSignInOptions(text)
                    placeholderText: "https://"
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
                                      | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                Repeater {
                    model: window.controller.ssoProviders
                    delegate: Button {
                        required property int index
                        required property string modelData
                        objectName: "loginSsoProvider" + index
                        width: serverField.width
                        height: 48
                        visible: !window.controller.ssoPending
                        enabled: !window.controller.busy
                        text: window.controller.ssoProviders.length === 1
                              ? qsTr("Sign in with SSO") : qsTr("Sign in with %1").arg(modelData)
                        onClicked: loginScroll.beginSso(index)
                    }
                }
                Label {
                    objectName: "loginSsoWaiting"
                    visible: window.controller.ssoPending
                    width: serverField.width
                    wrapMode: Text.WordWrap
                    text: window.controller.awaitingSsoReturn
                          ? qsTr("Complete sign-in in your browser. If the app does not reopen, copy the final page URL and paste it here.")
                          : qsTr("Signing in…")
                }
                Button {
                    visible: window.controller.awaitingSsoReturn
                    width: serverField.width
                    height: 48
                    text: qsTr("Paste return URL")
                    onClicked: window.controller.pasteSsoReturn()
                }
                Button {
                    objectName: "loginCancelSso"
                    visible: window.controller.ssoPending
                    width: serverField.width
                    height: 48
                    text: qsTr("Cancel SSO")
                    onClicked: window.controller.cancelSso()
                }
                TextField {
                    id: loginAlias
                    objectName: "loginAlias"
                    width: serverField.width
                    height: 52
                    font.pixelSize: 17
                    placeholderText: qsTr("Display name (optional)")
                    enabled: !window.controller.busy && !window.controller.ssoPending
                }
                Label { text: qsTr("Mirrors") }
                TextArea {
                    id: loginMirrors
                    objectName: "loginMirrors"
                    onTextChanged: if (window.controller.ssoPending) window.controller.cancelSso()
                    width: loginForm.width - 2 * loginForm.padding
                    enabled: !window.controller.busy
                    placeholderText: qsTr("One server URL per line")
                    wrapMode: TextEdit.Wrap
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                }
                Label {
                    text: window.controller.loginHint
                    textFormat: Text.PlainText
                    font.pixelSize: 16
                }
                TextField {
                    id: userField
                    objectName: "loginUserField"
                    onTextChanged: if (passwordField) passwordField.discardSecret()
                    onTextEdited: {
                        loginScroll.suggestSso = false
                        window.controller.cancelSso()
                    }
                    width: serverField.width
                    height: 52
                    font.pixelSize: 17
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                                      | Qt.ImhNoPredictiveText
                    enabled: !window.controller.busy
                }
                CheckBox {
                    id: tokenMode
                    objectName: "loginPersonalAccessTokenCheck"
                    width: serverField.width
                    text: qsTr("Use personal access token")
                    enabled: !window.controller.busy
                    onCheckedChanged: {
                        loginScroll.suggestSso = false
                        window.controller.cancelSso()
                        if (passwordField) passwordField.discardSecret()
                    }
                }
                Label {
                    text: tokenMode.checked ? qsTr("Personal access token") : qsTr("Password")
                    font.pixelSize: 16
                }
                PasswordField {
                    id: passwordField
                    objectName: "loginSecretField"
                    onTextChanged: if (text.length) {
                        loginScroll.suggestSso = false
                        window.controller.cancelSso()
                    }
                    personalAccessToken: tokenMode.checked
                    width: serverField.width
                    height: 52
                    font.pixelSize: 17
                    enabled: !window.controller.busy
                }
                Button {
                    objectName: "loginSignInButton"
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(220, serverField.width)
                    height: 48
                    font.pixelSize: 17
                    text: qsTr("Sign in")
                    enabled: !window.controller.busy && serverField.length > 0
                             && userField.length > 0 && passwordField.length > 0
                    onClicked: {
                        // Keep the form mounted until the login callback completes.
                        window.showLogin = true
                        window.controller.login(serverField.text, userField.text,
                                                passwordField.text, tokenMode.checked, loginMirrors.text,
                                                loginAlias.text, false)
                    }
                }
                BusyIndicator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    running: window.controller.busy
                    visible: running
                }
                Button {
                    objectName: "loginSave"
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: serverField.width
                    height: 48
                    text: qsTr("Save without signing in")
                    visible: !passwordField.length && !window.controller.ssoPending
                    enabled: !window.controller.busy && serverField.length > 0 && userField.length > 0
                    onClicked: {
                        window.showLogin = true
                        window.controller.login(serverField.text, userField.text, "", false,
                                                loginMirrors.text, loginAlias.text, true)
                    }
                }
            }
        }
    }
    Component {
        id: channelPage
        ColumnLayout {
            readonly property bool sidebarDragActive: !!tree.dragSource.account
            HorizontalSwipeHandler {
                objectName: "sidebarTabSwipe"
                enabled: !parent.sidebarDragActive
                verticalScrollActive: tree.visible ? tree.draggingVertically : activityPage.verticalScrollActive
                property real lastTranslation: 0
                onActiveChanged: if (active) lastTranslation = activeTranslation.x
                onActiveTranslationChanged: if (active) lastTranslation = activeTranslation.x
                onSwipeFinished: function(committed) {
                    if (committed && Math.abs(lastTranslation) >= 70)
                        window.controller.setQueueMode(lastTranslation < 0 ? 1 : 0)
                    lastTranslation = 0
                }
            }
            function cancelSidebarDrag() {
                if (!sidebarDragActive)
                    return false
                tree.clearDrag()
                return true
            }
            Rectangle {
                objectName: "sidebarModePanel"
                Layout.fillWidth: true
                Layout.margins: 6
                implicitHeight: 44
                radius: 10
                color: MobileTheme.surface
                Row {
                    id: sidebarModeRow
                    anchors.fill: parent
                    anchors.margins: 1
                    Repeater {
                        id: sidebarModeRepeater
                        model: [qsTr("Channels"), qsTr("Activity")]
                        delegate: Button {
                            id: modeButton
                            required property int index
                            required property string modelData
                            width: sidebarModeRow.width / Math.max(1, sidebarModeRepeater.count)
                            height: parent.height
                            text: modelData
                            readonly property int entryCount: index === 1
                                ? window.controller.unreadQueueCount : 0
                            Accessible.name: entryCount > 0
                                ? qsTr("%1 (%2)").arg(text).arg(entryCount) : text
                            highlighted: window.controller.queueMode === index
                            leftPadding: 4
                            rightPadding: 4
                            contentItem: Item {
                                RowLayout {
                                    anchors.centerIn: parent
                                    width: Math.min(parent.width, implicitWidth)
                                    spacing: 4
                                    Text {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: modeButton.text
                                        font: modeButton.font
                                        color: MobileTheme.primaryText
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }
                                    Rectangle {
                                        objectName: modeButton.index === 1 ? "unreadQueueBadge" : ""
                                        visible: modeButton.entryCount > 0
                                        Layout.preferredHeight: 20
                                        Layout.preferredWidth: Math.max(20, countLabel.implicitWidth + 10)
                                        radius: 10
                                        color: MobileTheme.accent
                                        Text {
                                            id: countLabel
                                            anchors.centerIn: parent
                                            text: modeButton.entryCount > 999 ? "999+" : String(modeButton.entryCount)
                                            font.pixelSize: 12
                                            font.bold: true
                                            color: MobileTheme.accentText
                                        }
                                    }
                                }
                            }
                            background: Rectangle {
                                color: modeButton.highlighted || modeButton.down
                                    ? MobileTheme.sidebarSelected : "transparent"
                                radius: 9
                                topLeftRadius: modeButton.index === 0 ? radius : 0
                                bottomLeftRadius: modeButton.index === 0 ? radius : 0
                                topRightRadius: modeButton.index === sidebarModeRepeater.count - 1 ? radius : 0
                                bottomRightRadius: modeButton.index === sidebarModeRepeater.count - 1 ? radius : 0
                            }
                            onClicked: window.controller.setQueueMode(index)
                        }
                    }
                }
                // Draw the continuous frame and dividers above every segment,
                // including the selected/pressed fill. No duplicate borders.
                Rectangle {
                    objectName: "sidebarModeFrame"
                    anchors.fill: parent
                    z: 1
                    radius: parent.radius
                    color: "transparent"
                    border.width: 1
                    border.color: MobileTheme.divider
                    Repeater {
                        model: Math.max(0, sidebarModeRepeater.count - 1)
                        Rectangle {
                            required property int index
                            objectName: "sidebarModeDivider"
                            x: Math.round(sidebarModeRow.x + sidebarModeRow.width * (index + 1)
                                          / Math.max(1, sidebarModeRepeater.count))
                            y: 1
                            width: 1
                            height: parent.height - 2
                            color: MobileTheme.divider
                        }
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                Layout.margins: 12
                visible: !window.activityTab && window.controller.sidebarEmpty
                text: qsTr("Waiting for conversations. If needed, sign in again.")
                wrapMode: Text.WordWrap
            }
            Button {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Sign in again")
                visible: !window.activityTab && window.controller.sidebarEmpty
                onClicked: window.openLogin(window.controller.accountId)
            }
            Label {
                Layout.fillWidth: true
                Layout.margins: 8
                visible: text.length > 0
                text: window.controller.status
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
            }
            TreeView {
                id: tree
                objectName: "mobileChannelTree"
                // Keep touch scrolling responsive in long conversation lists.
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                flickableDirection: Flickable.VerticalFlick
                synchronousDrag: true
                visible: !window.activityTab
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: window.controller.sidebar
                interactive: !dragSource.account
                columnWidthProvider: function(column) { return width }
                property var dragSource: ({})
                property int dragRow: -1
                property bool dragAfter: false
                property int dragFirst: -1
                property int dragEnd: -1
                property int dragGap: -1
                property real dragExtent: 0
                readonly property bool dragVisualActive: !!dragSource.account && dragPreview.ready
                function subtreeEnd(row) {
                    const level = depth(row)
                    let end = row + 1
                    while (end < rows && depth(end) > level)
                        ++end
                    return end
                }
                function isDraggedRow(row) {
                    return dragVisualActive && row >= dragFirst && row < dragEnd
                }
                function rowDisplacement(row) {
                    if (!dragVisualActive || isDraggedRow(row))
                        return 0
                    const gap = dragGap < 0 ? dragFirst : dragGap
                    // Fixed TreeView layout: close the original block and open
                    // a same-size space at the selected logical boundary.
                    return (row >= gap ? dragExtent : 0) - (row >= dragEnd ? dragExtent : 0)
                }
                property string dragError: ""
                property string dragRequest: ""
                property int dragSerial: 0
                property point dragPoint: Qt.point(0, 0)
                property point dragStart: Qt.point(0, 0)
                property bool dragging: false
                // Only a completed tap arms feedback, never a press or flick.
                property Item pendingTap: null
                FrameAnimation {
                    running: tree.pendingTap !== null
                    property bool feedbackFrame: false
                    onRunningChanged: feedbackFrame = false
                    onTriggered: {
                        // Let one frame paint the accepted row before synchronous
                        // conversation setup can block or hide the sidebar.
                        if (!feedbackFrame) {
                            feedbackFrame = true
                            return
                        }
                        const item = tree.pendingTap
                        tree.pendingTap = null
                        if (item && !item.pooled && tree.visible && !tree.dragSource.account)
                            item.activate()
                    }
                }
                function rowAtPoint(point) {
                    if (point.x < 0 || point.x >= width || point.y < 0 || point.y >= height)
                        return null
                    const cell = cellAtPosition(mapToItem(contentItem, point.x, point.y), true)
                    return cell.y >= 0 ? itemAtCell(cell) : null
                }
                function beginDrag(point) {
                    const item = rowAtPoint(point)
                    if (window.channelSearchActive || moving || !item || !item.canDrag
                        || item.isActionPoint(point) || dragRequest.length)
                        return
                    const source = window.controller.sidebarCategoryTarget(index(item.row, 0))
                    if (!source.dragCategory)
                        return
                    dragError = ""
                    cancelFlick()
                    dragStart = point
                    dragPoint = point
                    dragFirst = item.row
                    dragEnd = source.channel ? item.row + 1 : subtreeEnd(item.row)
                    dragGap = dragFirst
                    // All category descendants use the ordinary sidebar row
                    // height, including those outside the materialized viewport.
                    dragExtent = item.height * (dragEnd - dragFirst)
                    const previewRows = []
                    for (let row = Math.max(dragFirst, topRow); row < Math.min(dragEnd, bottomRow + 1); ++row) {
                        const delegate = itemAtCell(Qt.point(0, row))
                        if (delegate)
                            previewRows.push(delegate)
                    }
                    // Arm the highlighted surface before the asynchronous
                    // snapshot. Feedback starts at the hold, not at movement.
                    dragSource = source
                    dragPreview.capture(previewRows)
                }
                function moveDrag(point) {
                    if (!dragSource.account)
                        return
                    if (!dragging && Math.abs(point.x - dragStart.x) + Math.abs(point.y - dragStart.y) >= 8) {
                        dragging = true
                        edgeScroll.start()
                    }
                    if (dragging)
                        updateDrag(point)
                }
                function releaseDrag(point) {
                    if (dragging)
                        finishDrag(point)
                    else
                        clearDrag()
                }
                function clearDrag() {
                    dragSource = ({})
                    dragRow = -1
                    dragFirst = -1
                    dragEnd = -1
                    dragGap = -1
                    dragExtent = 0
                    dragging = false
                    edgeScroll.stop()
                    dragPreview.clear()
                }
                function updateDrag(point) {
                    dragPoint = point
                    dragRow = -1
                    dragGap = dragFirst
                    if (!dragSource.account)
                        return
                    const item = rowAtPoint(point)
                    if (!item || (item.row >= dragFirst && item.row < dragEnd))
                        return
                    let row = item.row
                    // Category drags operate on complete branches, not on
                    // individual children of the target branch.
                    if (!dragSource.channel) {
                        const sourceDepth = depth(dragFirst)
                        while (row > 0 && depth(row) > sourceDepth)
                            --row
                        if (depth(row) !== sourceDepth)
                            return
                    }
                    const target = window.controller.sidebarCategoryTarget(index(row, 0))
                    if (!target.dragCategory || target.account !== dragSource.account
                        || target.team !== dragSource.team
                        || (!dragSource.channel && target.channel)
                        || (dragSource.channel && dragSource.channel === target.channel)
                        || (!dragSource.channel && dragSource.dragCategory === target.dragCategory))
                        return
                    if (dragSource.channel &&
                        ((target.dragCategoryType === "channels" && dragSource.direct)
                         || (target.dragCategoryType === "direct_messages" && !dragSource.direct)
                         || (target.channel && !target.dragManualAllowed)))
                        return
                    dragRow = row
                    // Displacement is paint-only. Recover the unshifted row
                    // coordinate so a stationary finger cannot oscillate targets.
                    dragAfter = item.row !== row
                        || item.mapFromItem(tree, point.x, point.y).y + item.reorderOffset >= item.height / 2
                    if (dragSource.channel && !target.channel) {
                        // Highlight a category header for a direct move.
                        // Expanded categories also open a gap below the header.
                        if (isExpanded(row))
                            dragGap = row + 1
                    } else {
                        dragGap = dragAfter ? (target.channel ? row + 1 : subtreeEnd(row)) : row
                    }
                }
                function finishDrag(point) {
                    updateDrag(point)
                    const source = dragSource
                    const target = dragRow < 0 ? ({}) :
                        window.controller.sidebarCategoryTarget(index(dragRow, 0))
                    const action = source.channel && !target.channel ? "dropInto"
                        : dragAfter ? "dropAfter" : "dropBefore"
                    clearDrag()
                    if (!target.dragCategory || !source.dragCategory
                        || window.channelSearchActive)
                        return
                    dragError = ""
                    dragRequest = "drag:" + String(++dragSerial)
                    window.controller.performSidebarCategoryAction(source.account, source.team,
                        source.dragCategory, source.channel || "", action,
                        target.channel || target.dragCategory, dragRequest)
                }
                // Passive handlers on the viewport keep the gesture independent
                // of recycled delegates. Before the hold, Flickable owns scrolling.
                Item {
                    parent: tree
                    anchors.fill: parent
                    z: 4
                    TapHandler {
                        gesturePolicy: TapHandler.DragThreshold
                        onLongPressed: {
                            if (dragPointer.active && dragPointer.point.id === point.id)
                                tree.beginDrag(point.position)
                        }
                        onTapped: function(eventPoint, button) {
                            const pos = tree.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                            const item = tree.rowAtPoint(pos)
                            if (!item || tree.pendingTap || tree.dragSource.account
                                || tree.moving || item.isActionPoint(pos) || categoryPopup.visible)
                                return
                            if (item.section)
                                item.activate()
                            else
                                tree.pendingTap = item
                        }
                    }
                    PointHandler {
                        id: dragPointer
                        target: null
                        onPointChanged: {
                            if (active && tree.dragSource.account)
                                tree.moveDrag(point.position)
                        }
                        onGrabChanged: function(transition, eventPoint) {
                            if (!tree.dragSource.account)
                                return
                            if (transition === PointerDevice.UngrabPassive) {
                                tree.releaseDrag(tree.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y))
                            } else if (transition === PointerDevice.CancelGrabPassive) {
                                tree.clearDrag()
                            }
                        }
                    }
                }
                DragRowPreview {
                    id: dragPreview
                    parent: tree
                    anchors.fill: parent
                    z: 5
                    offsetY: tree.dragPoint.y - tree.dragStart.y
                }
                Timer {
                    id: edgeScroll
                    interval: 16
                    repeat: true
                    onTriggered: {
                        if (!tree.dragSource.account) {
                            stop()
                            return
                        }
                        const edge = Math.min(64, tree.height / 3)
                        if (edge <= 0)
                            return
                        const y = tree.dragPoint.y
                        const x = tree.dragPoint.x
                        if (x < 0 || x >= tree.width || y < -edge || y > tree.height + edge)
                            return
                        const speed = y < edge ? -Math.min(1, (edge - y) / edge)
                            : y > tree.height - edge ? Math.min(1, (y - tree.height + edge) / edge) : 0
                        if (!speed)
                            return
                        const minimum = tree.originY
                        const maximum = minimum + Math.max(0, tree.contentHeight - tree.height)
                        const next = Math.max(minimum, Math.min(maximum, tree.contentY + speed * 14))
                        if (next !== tree.contentY) {
                            tree.contentY = next
                            tree.updateDrag(tree.dragPoint)
                        }
                    }
                }
                onVisibleChanged: if (!visible) {
                    pendingTap = null
                    cancelFlick()
                    clearDrag()
                }
                onMovementStarted: pendingTap = null
                function cancelRowInteractions() {
                    pendingTap = null
                    if (dragSource.account)
                        clearDrag()
                }
                onRowsChanged: cancelRowInteractions()
                Connections {
                    target: tree.model
                    // Do not activate a row whose delegate could have been
                    // reassigned while waiting for the feedback frame.
                    function onRowsAboutToBeInserted() { tree.cancelRowInteractions() }
                    function onRowsAboutToBeRemoved() { tree.cancelRowInteractions() }
                    function onRowsAboutToBeMoved() { tree.cancelRowInteractions() }
                    function onLayoutAboutToBeChanged() { tree.cancelRowInteractions() }
                    function onModelAboutToBeReset() { tree.cancelRowInteractions() }
                }
                // A filtered-out root is invalidated by TreeView during proxy
                // row removals. Reapply the actual index after those signals,
                // but never assign an unchanged root: Qt scrolls to row zero
                // on every setRootIndex(), including a redundant assignment.
                function synchronizeTeamRoot() {
                    const target = window.controller.sidebarTeamRootIndex
                    if (rootIndex != target)
                        rootIndex = target
                }
                Component.onCompleted: Qt.callLater(synchronizeTeamRoot)
                Connections {
                    target: window.controller
                    function onSidebarTeamChanged() {
                        tree.pendingTap = null
                        tree.clearDrag()
                        Qt.callLater(tree.synchronizeTeamRoot)
                    }
                    function onAccountChanged() {
                        tree.pendingTap = null
                        tree.clearDrag()
                        tree.dragRequest = ""
                    }
                    function onSidebarCategoryActionFinished(request, success, error) {
                        if (request === tree.dragRequest) {
                            tree.dragRequest = ""
                            tree.dragError = success ? "" : error
                        }
                    }
                }
                Connections {
                    target: window
                    function onChannelSearchActiveChanged() {
                        tree.pendingTap = null
                        tree.clearDrag()
                        tree.dragError = ""
                    }
                    function onActiveChanged() {
                        if (!window.active) {
                            tree.pendingTap = null
                            tree.clearDrag()
                        }
                    }
                }
                property string teamPage: window.controller.activeViewId + "/" + window.controller.sidebarTeamIdentity
                onTeamPageChanged: {
                    pendingTap = null
                    clearDrag()
                    dragRequest = ""
                    dragError = ""
                    contentY = originY
                }
                delegate: Item {
                    id: entry
                    required property int row
                    required property int depth
                    required property bool expanded
                    required property bool hasChildren
                    required property var display
                    required property int kind
                    required property var destination
                    required property var categoryCollapsed
                    required property var teamId
                    required property var accountId
                    required property var unread
                    required property var mentioned
                    required property var draftCount
                    required property var muted
                    required property var userId
                    required property var presence
                    required property var customStatusName
                    required property var customStatusText
                    required property var categoryType
                    required property var channelType
                    readonly property bool section: kind === 1 || kind === 2 || kind === 6 || kind === 7
                    readonly property bool favorite: kind === 2 && categoryType === "favorites"
                    readonly property bool contextActionVisible: kind === 2 || kind === 3 || kind === 7
                    readonly property bool canDrag: !!teamId && (kind === 2 || kind === 3)
                    function isActionPoint(point) {
                        return contextActionVisible && point.x >= tree.width - rowAction.width
                    }
                    function activate() {
                        if (categoryPopup.visible)
                            return
                        if (section) {
                            const partial = kind === 2 && MobileAppearance.showUnreadInCollapsed
                                && !channelSearchField.treeFilter.length
                            const next = partial ? !!categoryCollapsed : !expanded
                            if (!channelSearchField.treeFilter.length)
                                window.controller.setCategoryCollapsed(tree.index(row, 0), !next)
                            if (next || partial)
                                tree.expand(row)
                            else
                                tree.collapse(row)
                        } else {
                            window.controller.activateSidebar(tree.index(row, 0))
                        }
                    }
                    function showContext() {
                        const target = window.controller.sidebarCategoryTarget(tree.index(entry.row, 0))
                        if (target.account)
                            categoryPopup.showTarget(target, rowAction)
                    }
                    readonly property string symbol: {
                        if (section)
                            return favorite ? "favorite" : ""
                        if (kind === 5) {
                            switch (destination) {
                            case 1: return "member"
                            case 2: return "saved"
                            case 3: return "drafts"
                            case 4: return "mentions"
                            case 5: return "search"
                            }
                        }
                        if (kind === 4)
                            return "thread"
                        switch (channelType) {
                        case 1:
                        case 4: return "group"
                        case 2: return "private"
                        case 3: return "member"
                        default: return ""
                        }
                    }
                    implicitWidth: tree.width
                    implicitHeight: section && kind === 1 ? 56 : 48
                    property bool pooled: false
                    readonly property real reorderOffset: rowShift.y
                    readonly property bool dragArmed: !pooled && !!tree.dragSource.account
                        && row >= tree.dragFirst && row < tree.dragEnd
                    readonly property bool tapArmed: !pooled && tree.pendingTap === entry
                    opacity: tree.isDraggedRow(row) ? 0 : 1
                    transform: Translate {
                        id: rowShift
                        y: entry.pooled ? 0 : tree.rowDisplacement(entry.row)
                        Behavior on y {
                            enabled: tree.dragVisualActive && !entry.pooled
                            NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
                        }
                    }
                    // The row surface spans both independent hit targets.
                    Rectangle {
                        objectName: "sidebarRowSurface"
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        anchors.topMargin: 3
                        anchors.bottomMargin: 3
                        visible: entry.section || entry.dragArmed || entry.tapArmed
                        radius: 10
                        color: entry.dragArmed ? MobileTheme.sidebarDragBackground
                            : entry.tapArmed ? MobileTheme.sidebarSelected : MobileTheme.sidebarSection
                        border.width: entry.dragArmed
                            || (tree.dragRow === entry.row && !!tree.dragSource.channel) ? 1 : 0
                        border.color: MobileTheme.accent
                    }
                    // Model roles belong to an Item, not to the control:
                    // AbstractButton has its own FINAL display property.
                    Control {
                        id: sectionControl
                        anchors.fill: parent
                        // Align the content with the shared section surface.
                        anchors.topMargin: entry.section ? 3 : 0
                        anchors.bottomMargin: entry.section ? 3 : 0
                        anchors.leftMargin: entry.section ? 8 : 0
                        anchors.rightMargin: entry.contextActionVisible ? 56 : entry.section ? 8 : 0
                        leftPadding: entry.section ? 12 : 20
                        rightPadding: entry.section ? 12 : 16
                        topPadding: 6
                        bottomPadding: 6
                        enabled: true
                        background: null
                        contentItem: RowLayout {
                            spacing: 12
                            Item {
                                visible: entry.section && entry.hasChildren
                                Layout.preferredWidth: 32
                                Layout.preferredHeight: 24
                                Image {
                                    objectName: "sidebarSectionChevron"
                                    anchors.centerIn: parent
                                    width: 20
                                    height: 20
                                    source: Qt.resolvedUrl("icons/chevron-right.svg")
                                    sourceSize: Qt.size(60, 60)
                                    rotation: entry.expanded && !(entry.kind === 2 && entry.categoryCollapsed && MobileAppearance.showUnreadInCollapsed) ? 90 : 0
                                    Behavior on rotation { NumberAnimation { duration: 120 } }
                                }
                            }
                            Item {
                                visible: !entry.section || entry.favorite
                                Layout.preferredWidth: entry.section ? 24 : 32
                                Layout.minimumWidth: Layout.preferredWidth
                                Layout.preferredHeight: Layout.preferredWidth
                                Rectangle {
                                    anchors.fill: parent
                                    visible: !!entry.userId && !entry.section
                                    radius: width / 2
                                    color: MobileTheme.avatarPlaceholder
                                    Text {
                                        anchors.centerIn: parent
                                        text: String(entry.display || "?").charAt(0).toUpperCase()
                                        color: MobileTheme.primaryText
                                        visible: sidebarAvatar.status !== Image.Ready
                                    }
                                    Image {
                                        id: sidebarAvatar
                                        anchors.fill: parent
                                        asynchronous: false
                                        sourceSize: Qt.size(96, 96)
                                        source: entry.userId && entry.visible
                                            ? window.controller.accountAvatarSource(String(entry.accountId), String(entry.userId),
                                                                            window.controller.avatarRevision) : ""
                                    }
                                }
                                Image {
                                    anchors.centerIn: parent
                                    width: entry.section || entry.symbol === "search" ? 20 : 24
                                    height: width
                                    sourceSize: Qt.size(72, 72)
                                    visible: !entry.userId && entry.symbol.length > 0
                                    source: visible ? "image://sidebar-icons/" + entry.symbol + "/"
                                                     + String(entry.favorite ? MobileTheme.senderText
                                                                             : MobileTheme.secondaryText).substring(1)
                                                    : ""
                                }
                                Rectangle {
                                    visible: !!entry.userId && !entry.section
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    // Match the desktop sidebar: overlap the
                                    // lower-right corner, not the avatar center.
                                    anchors.rightMargin: -3
                                    anchors.bottomMargin: -3
                                    width: 15
                                    height: width
                                    radius: width / 2
                                    border.width: 2
                                    border.color: MobileTheme.windowBackground
                                    color: entry.presence === "online" ? "#57c987"
                                         : entry.presence === "away" ? "#dfb55b"
                                         : entry.presence === "dnd" ? "#dc6b70" : "#8497a3"
                                }
                            }
                            Item {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.alignment: Qt.AlignVCenter
                                // Do not allow a pathological fallback glyph to
                                // displace the other contents of the fixed-height row.
                                implicitHeight: Math.max(24,
                                    sidebarStatus.visible ? sidebarStatus.height : 0)
                                Label {
                                    id: sidebarName
                                    objectName: "sidebarEntryLabel"
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: parent.height
                                    clip: true
                                    width: Math.min(implicitWidth, Math.max(0, parent.width
                                        - (sidebarStatus.visible ? sidebarStatus.width + 4 : 0)))
                                    font.pixelSize: entry.kind === 2 ? 15 : 16
                                    verticalAlignment: Text.AlignVCenter
                                    readonly property string plainName: String(entry.display || "")
                                        + (entry.destination === 3 && Number(entry.draftCount) > 0
                                            ? " (" + String(entry.draftCount) + ")" : "")
                                    text: MobileMarkdown.displayLabel(plainName, font)
                                    textFormat: Text.StyledText
                                    Accessible.name: plainName
                                    elide: Text.ElideRight
                                    font.bold: entry.section || !!entry.unread || !!entry.mentioned
                                        || (entry.destination === 3 && Number(entry.draftCount) > 0)
                                    color: MobileTheme.sidebarTextColor(!enabled || !!entry.muted,
                                        entry.kind !== 3 || !!entry.unread || !!entry.mentioned)
                                }
                                CustomStatusEmoji {
                                    id: sidebarStatus
                                    objectName: "sidebarCustomStatus"
                                    anchors.verticalCenter: parent.verticalCenter
                                    x: sidebarName.width + 4
                                    controller: window.controller
                                    accountId: String(entry.accountId || "")
                                    emojiName: !entry.section && entry.userId && !entry.pooled
                                        ? String(entry.customStatusName || "") : ""
                                    statusText: String(entry.customStatusText || "")
                                    fits: parent.width >= width + 4 + Math.min(24, sidebarName.implicitWidth)
                                }
                            }
                            Rectangle {
                                visible: !!entry.mentioned
                                Layout.preferredWidth: 9
                                Layout.preferredHeight: 9
                                radius: 4.5
                                color: MobileTheme.senderText
                            }
                        }
                    }
                    ToolButton {
                        id: rowAction
                        objectName: "sidebarRowAction"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: 56
                        height: entry.section ? parent.height - 6 : parent.height
                        visible: entry.contextActionVisible
                        enabled: !tree.dragSource.account
                        text: "⋮"
                        Accessible.name: qsTr("Conversation actions")
                        font.pixelSize: 24
                        opacity: 1
                        contentItem: Label {
                            text: parent.text
                            font: parent.font
                            color: MobileTheme.secondaryText
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        // Keep the background flat even during the initial press
                        // of a scrolling gesture.
                        background: null
                        onClicked: entry.showContext()
                    }
                    function synchronizeBranch() {
                        // A queued delegate can outlive the search field or
                        // its tree when the view is torn down.
                        if (!tree || !channelSearchField || !section || !hasChildren
                                || pooled || row < 0 || row >= tree.rows)
                            return
                        const shouldExpand = channelSearchField.treeFilter.length > 0
                                             || !categoryCollapsed
                                             || (kind === 2 && MobileAppearance.showUnreadInCollapsed)
                        if (shouldExpand !== expanded) {
                            if (shouldExpand)
                                tree.expand(row)
                            else
                                tree.collapse(row)
                        }
                    }
                    function scheduleBranchSynchronization() {
                        // Only expandable branches need deferred tree work.
                        if (section && hasChildren)
                            Qt.callLater(synchronizeBranch)
                    }
                    onHasChildrenChanged: scheduleBranchSynchronization()
                    onRowChanged: {
                        if (tree.pendingTap === entry)
                            tree.pendingTap = null
                        scheduleBranchSynchronization()
                    }
                    onCategoryCollapsedChanged: scheduleBranchSynchronization()
                    Connections {
                        target: MobileAppearance
                        function onRevisionChanged() { entry.scheduleBranchSynchronization() }
                    }
                    Component.onCompleted: scheduleBranchSynchronization()
                    TableView.onPooled: {
                        if (tree.pendingTap === entry)
                            tree.pendingTap = null
                        pooled = true
                    }
                    TableView.onReused: {
                        // Reset the transform while animation is disabled, so
                        // a newly visible delegate never inherits the old offset.
                        pooled = false
                        scheduleBranchSynchronization()
                    }
                    Connections {
                        target: channelSearchField
                        enabled: entry.section && entry.hasChildren
                        function onTreeFilterChanged() { entry.scheduleBranchSynchronization() }
                    }
                }
                ScrollBar.vertical: ScrollBar {}
                Label {
                    parent: tree
                    z: 5
                    anchors.bottom: parent.bottom
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: parent.width - 16
                    padding: 6
                    visible: tree.dragError.length > 0
                    text: tree.dragError
                    textFormat: Text.PlainText
                    wrapMode: Text.WordWrap
                    color: MobileTheme.primaryText
                    background: Rectangle { color: MobileTheme.surface; radius: 8 }
                }
            }
            QueuePage {
                id: activityPage
                objectName: "mobileQueuePage"
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: window.activityTab
                controller: window.controller
            }
        }
    }
    Component {
        id: collectionPage
        CollectionPage {
            objectName: "mobileCollectionPage"
            controller: window.controller
            audioSession: inlineAudioSession
            onFileRequested: function(file) {
                filePopup.showFile(window.controller.attachmentService, file)
            }
            onMediaRequested: function(media, index) {
                gallery.showMedia(window.controller.attachmentService, media, index)
            }
        }
    }
    Component {
        id: conversationPage
        ColumnLayout {
            id: conversation
            readonly property var draftState: window.controller.composerDraft
            property bool previewVisible: false
            function handlePageBack() {
                if (window.postSelectionMode) {
                    window.controller.clearPostSelection()
                    return true
                }
                if (window.controller.cancelPostEdit() || window.controller.cancelScheduledEdit()) return true
                if (previewVisible) {
                    previewVisible = false
                    return true
                }
                // Do not discard a draft or leave the chat to dismiss
                // autocomplete; the IME has already been handled.
                if (completionList.visible) {
                    editor.dismissCompletion()
                    return true
                }
                return false
            }
            spacing: 0
            RowLayout {
                objectName: "channelBookmarkBar"
                Layout.fillWidth: true
                Layout.minimumHeight: 44
                Layout.maximumHeight: 44
                spacing: 0
                visible: window.controller.bookmarks.rows.length > 0 && !window.controller.rootId.length
                ListView {
                    objectName: "channelBookmarkList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    orientation: ListView.Horizontal
                    boundsBehavior: Flickable.StopAtBounds
                    model: window.controller.bookmarks.rows
                    delegate: ToolButton {
                        required property var modelData
                        height: 44
                        width: Math.min(implicitWidth, 200, ListView.view.width)
                        id: bookmarkButton
                        objectName: "channelBookmarkButton"
                        horizontalPadding: 10
                        background: Rectangle { color: "transparent" }
                        opacity: down ? 0.6 : 1
                        Accessible.name: modelData.display_name
                        contentItem: RowLayout {
                            spacing: 6
                            Image {
                                objectName: "channelBookmarkIcon"
                                visible: !bookmarkButton.modelData.emoji
                                Layout.preferredWidth: 18
                                Layout.preferredHeight: 18
                                sourceSize: Qt.size(54, 54)
                                source: visible ? "image://sidebar-icons/"
                                    + (bookmarkButton.modelData.type === "file" ? "file" : "link")
                                    + "/" + String(MobileTheme.primaryText).substring(1) : ""
                            }
                            EmojiGlyph {
                                visible: !!bookmarkButton.modelData.emoji
                                Layout.preferredWidth: 18
                                Layout.preferredHeight: 18
                                glyphExtent: 18
                                presentation: visible ? window.controller.emojiPresentation(
                                    bookmarkButton.modelData.emoji, window.controller.emojiRevision) : ({})
                            }
                            Label {
                                text: bookmarkButton.modelData.display_name
                                textFormat: Text.PlainText
                                color: MobileTheme.primaryText
                                elide: Text.ElideRight
                                Layout.minimumWidth: 0
                                Layout.fillWidth: true
                            }
                        }
                        onClicked: window.controller.bookmarks.open(modelData.id)
                        onPressAndHold: bookmarkDialog.manage(modelData)
                    }
                }
                ToolButton {
                    Layout.preferredWidth: 44
                    Layout.fillHeight: true
                    objectName: "channelBookmarkAdd"
                    background: Rectangle { color: "transparent" }
                    opacity: down ? 0.6 : 1
                    icon.source: "qrc:/sidebar-icons/add.svg"
                    icon.color: enabled ? MobileTheme.primaryText : MobileTheme.secondaryText
                    icon.width: 20
                    icon.height: 20
                    Accessible.name: qsTr("Add bookmark…")
                    enabled: !window.controller.bookmarks.busy && window.controller.bookmarks.rows.length < 50
                    onClicked: bookmarkDialog.edit({})
                }
            }
            Item {
                id: timelineArea
                LoggingCategory {
                    id: scrollLog
                    name: "mattermost.timeline.mobile.frames"
                    defaultLogLevel: LoggingCategory.Warning
                }
                property var channelViewport: null
                property var threadViewport: null
                readonly property var history: window.controller.rootId.length > 0
                    ? threadViewport : channelViewport
                Layout.fillWidth: true
                Layout.fillHeight: true
                ChatBackground { anchors.fill: parent }
                Repeater {
                    model: 2
                    onItemAdded: function(index, item) {
                        if (index === 0) timelineArea.channelViewport = item
                        else timelineArea.threadViewport = item
                    }
                    QuickLongList {
                        id: viewport
                        required property int index
                        readonly property bool threadView: index === 1
                        readonly property bool activeView: listModel === window.controller.timeline
                        objectName: activeView ? "mobileTimelineViewport" : "mobileParkedTimelineViewport"
                        anchors.fill: parent
                        listModel: threadView ? window.controller.threadTimeline : window.controller.channelTimeline
                        visible: activeView
                        enabled: activeView
                        viewportActive: activeView
                        earlyTouchDrag: !window.textSelectionMode
                        FontMetrics {
                            id: chatMetrics
                            font: MobileTheme.chatFont
                        }
                        // A conservative first-pass estimate of a multiline bubble
                        // including author, actions, and padding. Actual delegate
                        // measurements replace this value as they become available.
                        Binding {
                            target: viewport.listModel
                            property: "estimatedItemHeight"
                            value: Math.max(128, Math.ceil(5 * chatMetrics.lineSpacing + 40))
                        }
                        readonly property bool observeReads: activeView && visible && window.chatVisible && window.active && window.controller.canSend
                                      && !window.detailPageVisible && Qt.application.state === Qt.ApplicationActive
                                      && window.activeBackPopup === null
                        observeViewport: observeReads
                        onViewportSettled: listModel.observeVisibleEdges(observeReads)
                        readonly property real previewLead: moving && !listModel.thumbDragging
                            ? Math.sign(verticalVelocity) * height : 0
                        onMotionSample: function(velocity, deceleration) {
                            leadScreens = listModel.updateMotion(velocity, deceleration)
                        }
                        function prefetchEarlier() {
                            if (activeView && initialized && !listModel.thumbDragging && listModel.canLoadEarlier
                                    && (logicalOffset <= 0.5 || (scrolling && nearBeginning)))
                                listModel.loadEarlier()
                        }
                        // Start before a fling reaches the currently known top,
                        // but do not retry a failed request on every scroll frame.
                        // Defer until any synchronous geometry commit is finished.
                        onNearBeginningChanged: if (nearBeginning && scrolling)
                            Qt.callLater(prefetchEarlier)
                        onAtYBeginningChanged: if (atYBeginning)
                            Qt.callLater(prefetchEarlier)
                        onThumbDragFinished: if (atYBeginning)
                            Qt.callLater(prefetchEarlier)
                        onUserScrollStarted: {
                            if (!activeView)
                                return
                            window.controller.cancelViewportRestore()
                            if (nearBeginning && scrolling)
                                Qt.callLater(prefetchEarlier)
                        }
                        // Sample the GUI animation loop without requesting frames.
                        // Native contentY excludes passive geometry corrections.
                        onScrollingChanged: frameStats.track(scrolling)
                        Connections {
                            id: frameStats
                            target: viewport.scrolling && viewport.activeView ? window : null
                            property double previous: 0
                            property real previousY: 0
                            property int frames: 0
                            property int maxGap: 0
                            property int stalled: 0
                            property int backwards: 0
                            property real lastStep: 0
                            function track(active) {
                                if (active) {
                                    lastStep = 0
                                    previous = Date.now()
                                    previousY = viewport.contentY
                                    frames = maxGap = stalled = backwards = 0
                                } else if (frames) {
                                    console.debug(scrollLog, "SCROLL frames=", frames, "maxGapMs=", maxGap,
                                                  "over20ms=", stalled, "flickReversals=", backwards)
                                }
                            }
                            function onAfterAnimating() {
                                const now = Date.now()
                                const gap = now - previous
                                ++frames
                                maxGap = Math.max(maxGap, gap)
                                if (gap > 20) ++stalled
                                const dy = viewport.contentY - previousY
                                if (!viewport.flickingVertically)
                                    lastStep = 0
                                else if (Math.abs(dy) > 1) {
                                    if (dy * lastStep < 0) ++backwards
                                    lastStep = dy
                                }
                                previousY = viewport.contentY
                                previous = now
                            }
                        }
                        // Quantize only the paint buffer. Row positions and the
                        // actual clip still follow every native scroll sample.
                        readonly property real paintBand: Math.floor(logicalOffset / Math.max(1, height)) * height
                        rowDelegate: Loader {
                            id: slot
                            required property string rowKey
                            required property real rowTop
                            required property var rowData
                            required property string rowRevision
                            width: viewport.width
                            y: rowTop
                            // Keep distant layouts measured without submitting their
                            // scene graph or evaluating per-move preview bindings.
                            readonly property bool nearViewport: rowTop < viewport.paintBand + 3 * viewport.height
                                && rowTop + height > viewport.paintBand - viewport.height
                            opacity: nearViewport ? 1 : 0
                            // Incubate offscreen arrivals during motion. If the view
                            // catches up, finish the item synchronously before paint.
                            asynchronous: !item && viewport.scrolling
                                && (rowTop >= viewport.logicalOffset + viewport.height
                                    || rowTop + viewport.listModel.rowHeight(rowKey) <= viewport.logicalOffset)
                            function reportHeight() {
                                // An incubating bubble can have partial geometry. Only
                                // submit completed layouts under the current revision.
                                if (item && viewport.activeView && visible && rowRevision.length)
                                    viewport.listModel.queueMeasurement(rowKey, rowRevision, item.implicitHeight, width)
                            }
                            onLoaded: reportHeight()
                            onVisibleChanged: if (visible) Qt.callLater(reportHeight)
                            onHeightChanged: reportHeight()
                            onWidthChanged: reportHeight()
                            onRowKeyChanged: reportHeight()
                            onRowDataChanged: reportHeight()
                            onRowRevisionChanged: reportHeight()
                            sourceComponent: MessageBubble {
                                id: messageBubble
                                readonly property string rowKey: slot.rowKey
                                readonly property real rowTop: slot.rowTop
                                readonly property var rowData: slot.rowData
                                previewLoadingEnabled: slot.nearViewport && viewport.activeView && viewport.visible && window.chatVisible
                                    && !window.detailPageVisible && Qt.application.state === Qt.ApplicationActive
                                    && rowTop + height > viewport.logicalOffset + Math.min(0, viewport.previewLead)
                                    && rowTop < viewport.logicalOffset + viewport.height + Math.max(0, viewport.previewLead)
                                verticalScrollActive: slot.nearViewport && viewport.verticalDrag
                                postId: rowKey
                                channelId: String(rowData.channel || "")
                                outgoing: rowData.outgoing
                                unreadBoundary: !!rowData.unreadBoundary
                                message: rowData.message
                                media: rowData.media || []
                                attachments: rowData.attachments || []
                                quote: rowData.quote || ({})
                                previews: rowData.previews || []
                                structured: rowData.structured || []
                                poll: rowData.poll || ({})
                                ktalk: rowData.ktalk || ({})
                                onKtalkMeetingRequested: function(link) { window.controller.openKTalkMeeting(link) }
                                callAction: window.mobileCalls && window.mobileCalls.available && window.controller.callsSupported && rowData.call && rowData.call.ended !== undefined
                                    && window.controller.canSend && !window.mobileCalls.active && !window.mobileCalls.pending
                                    ? window.mobileCalls.cardAction(window.controller.accountId,
                                        window.controller.channelId, rowKey, rowData.call.ended) : ""
                                onCallActionRequested: function(action) {
                                    if (window.mobileCalls)
                                        window.mobileCalls.activateCard(window.controller.accountId,
                                            window.controller.channelId, window.controller.channelTitle, rowKey, action)
                                }
                                onPollRequested: pollPopup.showPoll(rowKey)
                                structuredInteractive: window.controller.canSend && !rowData.delivery
                                    && !window.controller.postActionPending(rowKey, window.controller.postActionRevision)
                                onStructuredActionRequested: function(action) {
                                    window.controller.invokeStructuredAction(rowKey, action)
                                }
                                forwarded: rowData.forwarded || ""
                                onReferenceActivated: function(id) { window.controller.openPostReference(rowKey, id) }
                                onHashtagActivated: function(link) { window.controller.openHashtagSearch(link) }
                                attachmentService: window.controller.attachmentService
                                audioSession: inlineAudioSession
                                onFileActivated: function(file) {
                                    filePopup.showFile(window.controller.attachmentService, file)
                                }
                                reactions: rowData.reactions || []
                                emojiController: window.controller
                                reactionInteractive: window.controller.canSend && !!rowData.reactionAvailable
                                onReactionActivated: function(name) { window.controller.toggleReaction(rowKey, name) }
                                onReactionDetailsRequested: function(name) { window.controller.requestReactionDetails(rowKey, name) }
                                onAddReactionRequested: postActions.openFor(rowKey, "react")
                                onMediaActivated: function(index) { gallery.showMedia(window.controller.attachmentService, media, index) }
                                onAudioActivated: function(file) { gallery.showMedia(window.controller.attachmentService, [file], 0) }
                                threadAvailable: !viewport.threadView && rowData.threadAvailable
                                replyCount: rowData.replyCount || 0
                                onThreadRequested: window.controller.openThread(rowKey)
                                selectionEnabled: !!rowData.reactionAvailable && !rowData.delivery
                                selectionMode: viewport.activeView && window.postSelectionMode
                                selected: viewport.activeView && window.controller.selectedPostIds.indexOf(rowKey) >= 0
                                selectingText: postActions.selectionTarget === messageBubble
                                onActivated: postActions.openFor(rowKey, "actions", messageBubble)
                                onActionsRequested: postActions.openFor(rowKey, "actions", messageBubble)
                                onSelectionRequested: window.controller.setPostsSelected([rowKey], !selected)
                                rightSwipeAction: viewport.activeView && !window.postSelectionMode && window.controller.personalConversation && window.controller.canSend
                                    && !!rowData.outgoing && !rowData.delivery ? "delete" : ""
                                rightSwipeScope: window.controller.accountId + "/" + window.controller.channelId + "/" + (viewport.threadView ? window.controller.rootId : "")
                                onRightSwipeRequested: postActions.openFor(rowKey, "delete")
                                author: rowData.author
                                authorAccountId: window.controller.accountId
                                authorStatusName: String(rowData.authorStatusName || "")
                                authorStatusText: String(rowData.authorStatusText || "")
                                profileInteractive: !!rowData.authorId
                                onProfileRequested: profilePopup.showProfile(window.controller.accountId, rowData.authorId)
                                avatarSource: window.controller.avatarSource(rowData.authorId, rowData.avatarDigest,
                                                                             window.controller.avatarRevision)
                                timestamp: rowData.timestamp
                                fullTimestamp: rowData.fullTimestamp || ""
                                edited: !!rowData.edited
                                priority: String(rowData.priority || "")
                                receipt: Number(rowData.receipt || 0)
                                receiptReaders: rowData.receiptReaders || []
                                delivery: rowData.delivery
                                uploadLabels: rowData.uploadLabels || ({})
                                uploadProgress: rowData.uploadProgress || ({})
                                failed: rowData.failed
                                onRetryRequested: window.controller.retryPost(rowKey)
                                onRowKeyChanged: {
                                    if (selectingText && rowKey !== postActions.key)
                                        postActions.selectionTarget = null
                                }
                            }
                        }
                    }
                }
                // The gutter is the only area that captures a vertical
                // selection sweep; the rest of the viewport scrolls normally.
                MouseArea {
                    id: selectionRail
                    objectName: "postSelectionRail"
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 38
                    z: 3
                    visible: timelineArea.history !== null && window.postSelectionMode
                    preventStealing: true
                    property bool selecting: true
                    property real lastPosition: 0
                    property real fingerY: 0
                    function sweep(y) {
                        fingerY = y
                        const position = timelineArea.history.logicalOffset + Math.max(0, Math.min(timelineArea.history.height - 1, y))
                        const keys = timelineArea.history.listModel.residentPostKeysBetween(lastPosition, position)
                        lastPosition = position
                        window.controller.setPostsSelected(keys, selecting)
                    }
                    onPressed: function(mouse) {
                        timelineArea.history.cancelFlick()
                        lastPosition = timelineArea.history.logicalOffset + mouse.y
                        const keys = timelineArea.history.listModel.residentPostKeysBetween(lastPosition, lastPosition)
                        if (!keys.length) {
                            mouse.accepted = false
                            return
                        }
                        selecting = window.controller.selectedPostIds.indexOf(keys[0]) < 0
                        sweep(mouse.y)
                    }
                    onPositionChanged: function(mouse) { if (pressed) sweep(mouse.y) }
                    // Continue the same sweep when holding at an edge, using
                    // the existing logical offset rather than a second scroll model.
                    Timer {
                        interval: 40
                        repeat: true
                        running: selectionRail.pressed && selectionRail.visible
                            && (selectionRail.fingerY < 32 || selectionRail.fingerY > timelineArea.history.height - 32)
                        onTriggered: {
                            const delta = selectionRail.fingerY < 32 ? -16 : 16
                            const maxOffset = Math.max(0, timelineArea.history.listModel.extent - timelineArea.history.height)
                            const offset = Math.max(0, Math.min(maxOffset, timelineArea.history.logicalOffset + delta))
                            if (offset !== timelineArea.history.logicalOffset) {
                                timelineArea.history.contentY = offset - timelineArea.history.coordinateShift
                                selectionRail.sweep(selectionRail.fingerY)
                            }
                        }
                    }
                }
                Rectangle {
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.margins: 10
                    z: 2
                    width: Math.min(parent.width - 20, typingLabel.implicitWidth + 24)
                    height: 32
                    radius: 16
                    color: MobileTheme.headerBackground
                    opacity: timelineArea.history && timelineArea.history.listModel.atTail && window.controller.typingText.length > 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity { NumberAnimation { duration: 160 } }
                    Label {
                        id: typingLabel
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: window.controller.typingText
                        color: MobileTheme.secondaryText
                    }
                }
                ToolButton {
                    id: latestButton
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 12
                    width: 48
                    height: 48
                    z: 2
                    visible: !!timelineArea.history && (timelineArea.history.listModel.restoringViewport
                        || !timelineArea.history.listModel.atTail || timelineArea.history.listModel.unreadCount > 0)
                    icon.source: Qt.resolvedUrl("icons/down.svg")
                    icon.width: 24
                    icon.height: 24
                    icon.color: latestButton.down ? MobileTheme.accentText : MobileTheme.primaryText
                    Accessible.name: qsTr("Go to unread or latest message")
                    background: Rectangle {
                        radius: width / 2
                        color: latestButton.down ? MobileTheme.accent : MobileTheme.headerBackground
                        border.color: MobileTheme.divider
                        border.width: 1
                    }
                    onClicked: {
                        window.controller.cancelViewportRestore()
                        timelineArea.history.listModel.jumpToUnreadOrEnd()
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.top
                        anchors.bottomMargin: -4
                        height: 20
                        width: Math.max(height, badgeText.implicitWidth + 12)
                        radius: height / 2
                        visible: !!timelineArea.history && timelineArea.history.listModel.unreadCount > 0
                        color: MobileTheme.accent
                        Text {
                            id: badgeText
                            anchors.centerIn: parent
                            text: !timelineArea.history ? "" : timelineArea.history.listModel.unreadCount > 999 ? "999+" : String(timelineArea.history.listModel.unreadCount)
                            font.pixelSize: 12
                            font.bold: true
                            color: MobileTheme.accentText
                        }
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                Layout.margins: 8
                visible: window.controller.status.length > 0
                wrapMode: Text.WordWrap
                text: window.controller.status
                textFormat: Text.PlainText
            }
            Label {
                Layout.fillWidth: true
                Layout.margins: 8
                visible: window.controller.conversationNotice.length > 0
                text: window.controller.conversationNotice
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                visible: window.controller.scheduledCount > 0 || !!conversation.draftState.scheduledEdit
                spacing: 4
                Button {
                    objectName: "conversationScheduledIndicator"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: 36
                    Layout.maximumHeight: 36
                    visible: window.controller.scheduledCount > 0
                    focusPolicy: Qt.NoFocus
                    icon.source: Qt.resolvedUrl("icons/clock.svg")
                    icon.width: 18
                    icon.height: 18
                    icon.color: MobileTheme.senderText
                    text: qsTr("%n scheduled message(s)", "", window.controller.scheduledCount)
                    palette.buttonText: MobileTheme.senderText
                    background: Rectangle { color: MobileTheme.headerBackground; radius: 6 }
                    onClicked: window.controller.openConversationScheduled()
                }
                Label {
                    Layout.fillWidth: true
                    visible: !!conversation.draftState.scheduledEdit
                    text: visible ? Qt.formatDateTime(new Date(Number(conversation.draftState.scheduledTime)), Qt.locale().dateTimeFormat(Locale.ShortFormat)) : ""
                    horizontalAlignment: Text.AlignRight
                    elide: Text.ElideRight
                    color: MobileTheme.senderText
                }
                ComposerActionButton {
                    visible: !!conversation.draftState.scheduledEdit
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 36
                    icon.source: Qt.resolvedUrl("icons/close.svg")
                    Accessible.name: qsTr("Cancel editing")
                    enabled: !window.controller.scheduling
                    onClicked: window.controller.cancelScheduledEdit()
                }
            }
            RowLayout {
                objectName: "composerPostEditBanner"
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                visible: !!conversation.draftState.editPost
                spacing: 8
                Image {
                    Layout.preferredWidth: 20
                    Layout.preferredHeight: 20
                    source: "qrc:/sidebar-icons/edit.svg"
                    fillMode: Image.PreserveAspectFit
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Editing message")
                        font.bold: true
                        color: MobileTheme.senderText
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: Number(conversation.draftState.editExistingFiles || 0) > 0
                        text: qsTr("%n existing attachment(s) retained", "", Number(conversation.draftState.editExistingFiles || 0))
                        color: MobileTheme.secondaryText
                        elide: Text.ElideRight
                    }
                }
                ComposerActionButton {
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    icon.source: Qt.resolvedUrl("icons/close.svg")
                    Accessible.name: qsTr("Cancel editing")
                    enabled: !window.controller.scheduling
                    onClicked: window.controller.cancelPostEdit()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                visible: !!conversation.draftState.recovered
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Recovered draft")
                    color: MobileTheme.senderText
                }
                ToolButton {
                    text: qsTr("Done")
                    onClicked: window.controller.finishRecoveredDraft(conversation.draftState.context)
                }
            }
            Item {
                id: quotePreview
                objectName: "composerQuotePreview"
                readonly property string quoteId: String(conversation.draftState.quote || "")
                readonly property string context: String(conversation.draftState.context || "")
                property bool expanded: false
                onQuoteIdChanged: expanded = false
                onContextChanged: expanded = false
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                Layout.fillHeight: false
                implicitHeight: quoteRow.implicitHeight
                Layout.preferredHeight: implicitHeight
                Layout.maximumHeight: implicitHeight
                // The decorative bar must not participate in layout sizing.
                visible: quoteId.length > 0
                Rectangle {
                    width: 3
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    radius: 1
                    color: MobileTheme.senderText
                }
                RowLayout {
                    id: quoteRow
                    anchors.fill: parent
                    anchors.leftMargin: 9
                    spacing: 4
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 0
                        Label {
                            Layout.fillWidth: true
                            text: conversation.draftState.quoteAuthor || qsTr("Quoted reply")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: MobileTheme.senderText
                        }
                        Flickable {
                            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                            flickDeceleration: MobileTheme.flickDeceleration
                            id: quoteScroll
                            objectName: "composerQuoteScroll"
                            Layout.fillWidth: true
                            Layout.fillHeight: false
                            Layout.preferredHeight: quotePreview.expanded
                                ? Math.min(quoteText.implicitHeight, Math.max(100, Math.min(160, conversation.height / 3)))
                                : quoteText.implicitHeight
                            Layout.minimumHeight: Layout.preferredHeight
                            Layout.maximumHeight: Layout.preferredHeight
                            contentWidth: width
                            contentHeight: quoteText.implicitHeight
                            clip: true
                            interactive: quotePreview.expanded && contentHeight > height
                            flickableDirection: Flickable.VerticalFlick
                            onInteractiveChanged: if (!interactive) contentY = 0
                            Label {
                                id: quoteText
                                objectName: "composerQuoteText"
                                width: quoteScroll.width
                                color: MobileTheme.primaryText
                                text: conversation.draftState.quoteText || qsTr("Message reference")
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                maximumLineCount: quotePreview.expanded ? 2147483647 : 3
                                elide: quotePreview.expanded ? Text.ElideNone : Text.ElideRight
                            }
                            ScrollBar.vertical: ScrollBar {
                                policy: quoteScroll.interactive ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                            }
                        }
                        ToolButton {
                            objectName: "composerQuoteMore"
                            visible: quotePreview.expanded || quoteText.truncated
                            text: quotePreview.expanded ? qsTr("Show less") : qsTr("Show more…")
                            palette.buttonText: MobileTheme.senderText
                            Layout.preferredHeight: 32
                            focusPolicy: Qt.NoFocus
                            background: Item {}
                            onClicked: quotePreview.expanded = !quotePreview.expanded
                        }
                    }
                    ComposerActionButton {
                        objectName: "composerQuoteRemove"
                        Layout.preferredWidth: 44
                        Layout.preferredHeight: 44
                        Layout.alignment: Qt.AlignTop
                        icon.source: Qt.resolvedUrl("icons/close.svg")
                        Accessible.name: qsTr("Remove quote")
                        onClicked: window.controller.clearDraftQuote(conversation.draftState.context)
                    }
                }
            }
            ListView {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(count, 3) * 40
                visible: count > 0
                clip: true
                model: conversation.draftState.attachments || []
                delegate: RowLayout {
                    required property string modelData
                    required property int index
                    width: ListView.view.width
                    height: 40
                    Label {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        text: modelData.split("/").pop()
                        elide: Text.ElideMiddle
                    }
                    ToolButton {
                        text: qsTr("Inline")
                        Accessible.name: qsTr("Insert image into message")
                        visible: !!(conversation.draftState.inlineImages || [])[index]
                        enabled: !editor.inputMethodComposing && !window.controller.importingFiles
                        focusPolicy: Qt.NoFocus
                        onClicked: editor.applyEdit(window.controller.makeInlineAttachment(editor.text,
                            editor.selectionStart, editor.selectionEnd, index, modelData, editor.loadedDestination))
                    }
                    ToolButton { text: "×"; Accessible.name: qsTr("Remove attachment"); onClicked: window.controller.removeDraftFile(index, modelData, conversation.draftState.context) }
                }
            }
            Label {
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                visible: window.controller.importingFiles
                text: qsTr("Importing files…")
                color: MobileTheme.secondaryText
            }
            ListView {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: completionList
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(count, 4) * 44
                visible: count > 0 && editor.activeFocus && !editor.inputMethodComposing
                clip: true
                model: editor.completionState.rows || []
                delegate: ItemDelegate {
                    required property var modelData
                    width: completionList.width
                    height: 44
                    text: String(modelData.label) + (modelData.detail && modelData.detail !== modelData.label
                          ? " — " + modelData.detail : "")
                    focusPolicy: Qt.NoFocus
                    onClicked: editor.acceptCompletion(String(modelData.token))
                }
                ScrollBar.vertical: ScrollBar {}
            }
            MobileDraftPreview {
                id: markdownPreview
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(160, implicitHeight)
                visible: conversation.previewVisible
                controller: window.controller
                sourceText: editor.text
                context: editor.loadedDestination
                draft: conversation.draftState
            }
            Popup {
                id: composerLinkPopup
                popupType: Popup.Item
                objectName: "composerLinkPopup"
                property BackLayer backLayer: BackLayer { surface: composerLinkPopup }
                parent: Overlay.overlay
                anchors.centerIn: parent
                width: Math.min(parent.width - 24, 440)
                modal: true
                padding: 12
                property string context: ""
                property string originalText: ""
                property var range: ({})
                function showForEditor() {
                    if (editor.inputMethodComposing) return
                    context = editor.loadedDestination
                    originalText = editor.text
                    range = window.controller.composerLink(originalText, editor.selectionStart, editor.selectionEnd, context)
                    if (range.start === undefined) return
                    linkLabel.text = range.label || ""
                    linkUrl.text = range.url || ""
                    linkError.text = ""
                    open()
                    linkUrl.forceActiveFocus()
                }
                contentItem: ColumnLayout {
                    Label { text: qsTr("Link"); font.bold: true }
                    TextField { id: linkLabel; Layout.fillWidth: true; placeholderText: qsTr("Text") }
                    TextField { id: linkUrl; Layout.fillWidth: true; placeholderText: "https://"; inputMethodHints: Qt.ImhUrlCharactersOnly }
                    Label { id: linkError; Layout.fillWidth: true; visible: text.length > 0; wrapMode: Text.Wrap }
                    RowLayout {
                        Layout.fillWidth: true
                        Button { text: qsTr("Cancel"); onClicked: composerLinkPopup.close() }
                        Item { Layout.fillWidth: true }
                        Button {
                            text: qsTr("Apply")
                            onClicked: {
                                if (editor.loadedDestination !== composerLinkPopup.context || editor.text !== composerLinkPopup.originalText) {
                                    composerLinkPopup.close()
                                    return
                                }
                                const edit = window.controller.makeComposerLink(editor.text, composerLinkPopup.range.start,
                                    composerLinkPopup.range.end, linkLabel.text, linkUrl.text, composerLinkPopup.context)
                                if (edit.start === undefined) {
                                    linkError.text = qsTr("Enter a valid HTTP or HTTPS URL.")
                                    return
                                }
                                composerLinkPopup.close()
                                editor.applyEdit(edit)
                            }
                        }
                    }
                }
            }
            Popup {
                id: composerEmojiPopup
                popupType: Popup.Item
                objectName: "composerEmojiPopup"
                property BackLayer backLayer: BackLayer { surface: composerEmojiPopup }
                parent: Overlay.overlay
                anchors.centerIn: parent
                width: Math.min(parent.width - 24, 440)
                modal: true
                padding: 12
                property string context: ""
                property string originalText: ""
                property int start: 0
                property int end: 0
                function showForEditor() {
                    if (editor.inputMethodComposing) return
                    context = editor.loadedDestination
                    originalText = editor.text
                    start = editor.selectionStart
                    end = editor.selectionEnd
                    open()
                }
                contentItem: MobileEmojiPicker {
                    controller: window.controller
                    active: composerEmojiPopup.opened
                    onCancelled: composerEmojiPopup.close()
                    onPicked: function(name) {
                        if (editor.loadedDestination !== composerEmojiPopup.context || editor.text !== composerEmojiPopup.originalText) {
                            composerEmojiPopup.close()
                            return
                        }
                        const value = window.controller.composerEmoji(name, composerEmojiPopup.context)
                        if (!value.length) return
                        const cursor = composerEmojiPopup.start + value.length
                        composerEmojiPopup.close()
                        editor.applyEdit({start: composerEmojiPopup.start, end: composerEmojiPopup.end,
                            replacement: value, selectionStart: cursor, selectionEnd: cursor})
                    }
                }
            }
            Item {
                id: formattingToolbar
                objectName: "composerFormattingToolbar"
                property bool keyboardVisible: Qt.inputMethod.visible
                visible: keyboardVisible && (editor.activeFocus || formattingMenu.visible)
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: implicitHeight
                Layout.preferredHeight: implicitHeight
                Layout.maximumHeight: implicitHeight
                implicitHeight: 40
                enabled: !window.controller.voiceBusy && !window.controller.scheduling

                // The scroll strip and its menu share the command list and dispatch.
                readonly property var commands: [
                    {label: "B", command: "bold", name: qsTr("Bold")},
                    {label: "I", command: "italic", name: qsTr("Italic")},
                    {label: "S", command: "strike", name: qsTr("Strikethrough")},
                    {label: "</>", command: "code", name: qsTr("Inline code")},
                    {label: "```", command: "block", name: qsTr("Code block")},
                    {label: "❝", command: "quote", name: qsTr("Quote")},
                    {glyph: "format-bullet-list.svg", command: "bullet", name: qsTr("Bulleted list")},
                    {glyph: "format-numbered-list.svg", command: "number", name: qsTr("Numbered list")},
                    {glyph: "link.svg", command: "link", name: qsTr("Link")},
                    {glyph: "eye.svg", command: "preview", name: qsTr("Preview")},
                    {glyph: "message-priority.svg", command: "priority", name: qsTr("Message priority")},
                    {command: "schedule", name: qsTr("Schedule message")}
                ]
                function available(command) {
                    if (command === "priority") return !window.controller.rootId.length && !conversation.draftState.scheduledEdit && !conversation.draftState.editPost
                    if (command === "schedule") return window.controller.scheduledPostsAvailable && !conversation.draftState.editPost
                    return true
                }
                function canInvoke(command) {
                    if (!enabled || !available(command)) return false
                    if (command === "priority" || command === "schedule") {
                        if (!window.controller.canSend || window.controller.importingFiles)
                            return false
                        if (command === "schedule")
                            return sendButton.hasContent && !editor.text.trim().startsWith("/")
                    }
                    return true
                }
                function selected(command) {
                    if (command === "preview") return conversation.previewVisible
                    if (command === "priority")
                        return String(window.controller.composerPriority.value || "").length > 0
                    return false
                }
                function glyphSource(entry) {
                    if (entry.command === "schedule") return Qt.resolvedUrl("icons/clock.svg")
                    return entry.glyph ? "qrc:/sidebar-icons/" + entry.glyph : ""
                }
                function invoke(command) {
                    if (!canInvoke(command)) return
                    switch (command) {
                    case "link":
                        composerLinkPopup.showForEditor()
                        break
                    case "preview":
                        conversation.previewVisible = !conversation.previewVisible
                        break
                    case "priority":
                        priorityPopup.showEditor()
                        break
                    case "schedule":
                        if (!editor.prepareSubmission(editor.loadedDestination)
                            || !canInvoke(command)) return
                        schedulePopup.destination = editor.loadedDestination
                        schedulePopup.confirmNow = false
                        if (conversation.draftState.scheduledEdit)
                            schedulePanel.reset(Number(conversation.draftState.scheduledTime))
                        else schedulePanel.reset()
                        schedulePopup.open()
                        break
                    default:
                        editor.formatMarkdown(command)
                    }
                }

                // The viewport and pinned menu cannot stretch the outer layout.
                ScrollableToolbar {
                    id: formatScroll
                    objectName: "composerFormattingScroll"
                    anchors.left: parent.left
                    anchors.right: formattingMenuButton.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    Repeater {
                        model: formattingToolbar.commands
                        delegate: ComposerActionButton {
                            required property var modelData
                            objectName: modelData.command === "priority" ? "messagePriorityAction"
                                : modelData.command === "schedule" ? "scheduleMessageAction"
                                : "composerFormat-" + modelData.command
                            width: 44
                            height: formatScroll.height
                            visible: formattingToolbar.available(modelData.command)
                            enabled: formattingToolbar.canInvoke(modelData.command)
                            text: modelData.label || ""
                            icon.source: formattingToolbar.glyphSource(modelData)
                            icon.width: 22
                            icon.height: 22
                            font.bold: modelData.command === "bold"
                            font.italic: modelData.command === "italic"
                            font.strikeout: modelData.command === "strike"
                            checked: formattingToolbar.selected(modelData.command)
                            Accessible.name: modelData.name
                            onClicked: formattingToolbar.invoke(modelData.command)
                        }
                    }
                }
                ComposerActionButton {
                    id: formattingMenuButton
                    objectName: "composerFormattingMenuButton"
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 44
                    icon.source: "qrc:/sidebar-icons/burger_icon.svg"
                    Accessible.name: qsTr("Formatting and message actions")
                    onClicked: formattingMenu.open()
                    Menu {
                        id: formattingMenu
                        objectName: "composerFormattingMenu"
                        property BackLayer backLayer: BackLayer { surface: formattingMenu }
                        popupType: Popup.Item
                        focus: false
                        width: Math.min(280, window.width - 16)
                        x: formattingMenuButton.width - width
                        y: -height
                        margins: 8
                        padding: 6
                        background: Rectangle {
                            radius: 12
                            color: MobileTheme.surface
                            border.color: MobileTheme.divider
                            border.width: 1
                        }
                        Instantiator {
                            model: formattingToolbar.commands
                            onObjectAdded: function(index, object) { formattingMenu.insertItem(index, object) }
                            onObjectRemoved: function(index, object) { formattingMenu.removeItem(object) }
                            delegate: HeaderActionItem {
                                required property var modelData
                                objectName: "composerMenu-" + modelData.command
                                text: modelData.name
                                icon.source: formattingToolbar.glyphSource(modelData)
                                visible: formattingToolbar.available(modelData.command)
                                enabled: formattingToolbar.canInvoke(modelData.command)
                                checkable: modelData.command === "preview"
                                checked: formattingToolbar.selected(modelData.command)
                                onTriggered: formattingToolbar.invoke(modelData.command)
                            }
                        }
                    }
                }
            }
            Popup {
                id: schedulePopup
                objectName: "scheduleMessagePopup"
                parent: Overlay.overlay
                anchors.centerIn: parent
                width: Math.min(340, parent.width - 24)
                padding: 16
                modal: true
                focus: true
                popupType: Popup.Item
                property BackLayer backLayer: BackLayer { surface: schedulePopup }
                property string destination: ""
                background: Rectangle { color: MobileTheme.surface; radius: 14; border.color: MobileTheme.divider }
                property bool confirmNow: false
                contentItem: ColumnLayout {
                    PostTimePanel {
                        id: schedulePanel
                        Layout.fillWidth: true
                        visible: !schedulePopup.confirmNow
                        schedule: true
                        onCancelled: schedulePopup.close()
                        onChosen: function(value) {
                            if (schedulePopup.destination !== editor.loadedDestination) {
                                schedulePopup.close()
                                return
                            }
                            if (window.controller.scheduleMessage(editor.wireText(), schedulePopup.destination, value))
                                schedulePopup.close()
                            else
                                error = qsTr("Choose a future time for a valid message.")
                        }
                    }
                    Button {
                        Layout.fillWidth: true
                        visible: !!conversation.draftState.scheduledEdit && !schedulePopup.confirmNow
                        text: qsTr("Send now")
                        onClicked: schedulePopup.confirmNow = true
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: schedulePopup.confirmNow
                        text: qsTr("Send this message immediately? The scheduled copy will then be deleted.")
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        visible: schedulePopup.confirmNow
                        Button { text: qsTr("Back"); onClicked: schedulePopup.confirmNow = false }
                        Item { Layout.fillWidth: true }
                        Button {
                            text: qsTr("Send now")
                            onClicked: if (window.controller.sendScheduledNow(editor.wireText(), schedulePopup.destination))
                                schedulePopup.close()
                        }
                    }
                }
            }
            FileDialog {
                id: attachmentPicker
                property BackLayer backLayer: BackLayer { surface: attachmentPicker; visibilityOnly: true }
                title: qsTr("Attach files")
                fileMode: FileDialog.OpenFiles
                property string destination: ""
                onAccepted: window.controller.addDraftFiles(selectedFiles, destination)
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 6
                spacing: 2
                ComposerActionButton {
                    objectName: "composerEmojiButton"
                    Layout.alignment: Qt.AlignBottom
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 48
                    icon.source: "qrc:/sidebar-icons/emoji.svg"
                    Accessible.name: qsTr("Insert emoji")
                    focusPolicy: Qt.NoFocus
                    enabled: !window.controller.voiceBusy
                    onClicked: composerEmojiPopup.showForEditor()
                }
                RowLayout {
                    objectName: "voiceRecordingDisplay"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: 48
                    visible: recordGesture.holding || window.controller.voiceBusy
                    spacing: 4
                    Rectangle {
                        Layout.preferredWidth: 10
                        Layout.preferredHeight: 10
                        radius: 5
                        color: "#e55b54"
                        visible: window.controller.voiceRecording
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 1
                        Label {
                            Layout.fillWidth: true
                            text: window.controller.voiceRecording ? window.controller.voiceElapsed
                                : qsTr("Preparing…")
                            color: MobileTheme.primaryText
                            font.pixelSize: 18
                            elide: Text.ElideRight
                        }
                        Label {
                            Layout.fillWidth: true
                            text: recordGesture.locked ? qsTr("Recording locked")
                                : recordGesture.holding ? qsTr("Slide up to lock") : qsTr("Finalizing…")
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            color: MobileTheme.secondaryText
                        }
                    }
                    ToolButton {
                        text: "×"
                        Accessible.name: qsTr("Cancel recording")
                        onClicked: window.controller.finishVoice(false)
                    }
                }
                MobileScrollView {
                    visible: !recordGesture.holding && !window.controller.voiceBusy
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 0
                    Layout.preferredHeight: Math.max(48, Math.min(140, editor.contentHeight + 24))
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    TextArea {
                        id: editor
                        objectName: "mobileComposerEditor"
                        property bool initialized: false
                        property bool savingDraft: false
                        property string loadedDestination: ""
                        property var completionState: ({})
                        property bool completionDismissed: false
                        // Marks describe only glyphs generated by classic smiley
                        // conversion; native Unicode is never globally rewritten.
                        property var classicMarks: []
                        property string classicPrevious: ""
                        property var classicLast: null
                        property int classicRevision: 0
                        // The keyboard can still own the visible last word. Let the IME
                        // commit it at the real cursor before serializing classic marks.
                        function prepareSubmission(destination) {
                            if (!initialized || readOnly || destination !== loadedDestination)
                                return false
                            if (activeFocus && (inputMethodComposing || preeditText.length))
                                Qt.inputMethod.commit()
                            // A commit may synchronously change text, draft or destination.
                            return initialized && !readOnly && !inputMethodComposing && !preeditText.length
                                && destination === loadedDestination
                                && destination === window.controller.composerDraft.context
                        }
                        function wireText() {
                            return classicMarks.length
                                ? window.controller.composerClassicWireText(text, classicMarks) : text
                        }
                        function saveCurrentDraft() {
                            savingDraft = true
                            window.controller.saveDraft(wireText(), loadedDestination)
                            savingDraft = false
                        }
                        // Remap UTF-16 ranges across one edit. Explicit formatter
                        // operations preserve marks inside their selected text.
                        function remapClassic(start, end, replacement, command, selectionStart) {
                            const delta = replacement.length - (end - start)
                            const old = classicPrevious
                            const next = []
                            for (const mark of classicMarks) {
                                const markEnd = mark.start + mark.glyph.length
                                let position = -1
                                if (markEnd <= start)
                                    position = mark.start
                                else if (mark.start >= end)
                                    position = mark.start + delta
                                else if (mark.start >= start && markEnd <= end) {
                                    if (command === "bold" || command === "italic" || command === "strike"
                                        || command === "code" || command === "block") {
                                        position = selectionStart + mark.start - start
                                    } else if (command === "quote" || command === "bullet" || command === "number") {
                                        const line = old.substring(start, mark.start).split("\n").length - 1
                                        let offset = 0
                                        for (let i = 0; i <= line; ++i)
                                            offset += command === "number" ? String(i + 1).length + 2 : 2
                                        position = mark.start + offset
                                    }
                                }
                                if (position >= 0)
                                    next.push({start: position, glyph: mark.glyph, name: mark.name})
                            }
                            classicMarks = next
                        }
                        function classicReplace(start, end, replacement, cursor, newMark) {
                            ++classicRevision
                            initialized = false
                            remapClassic(start, end, replacement, "", 0)
                            remove(start, end)
                            insert(start, replacement)
                            cursorPosition = cursor
                            if (newMark) {
                                const next = classicMarks.concat([newMark])
                                next.sort((a, b) => a.start - b.start)
                                classicMarks = next
                            }
                            classicPrevious = text
                            initialized = true
                            saveCurrentDraft()
                            scheduleCompletion()
                        }
                        function handleClassicChange() {
                            const before = classicPrevious
                            const after = text
                            if (before === after)
                                return
                            const revision = ++classicRevision
                            let start = 0
                            while (start < before.length && start < after.length
                                   && before.charAt(start) === after.charAt(start))
                                ++start
                            let oldEnd = before.length
                            let newEnd = after.length
                            while (oldEnd > start && newEnd > start
                                   && before.charAt(oldEnd - 1) === after.charAt(newEnd - 1)) {
                                --oldEnd
                                --newEnd
                            }
                            // The native IME/selection menu commits pasted text directly.
                            // Recognize an oversized bulk insertion before storing the changed
                            // editor text. Keep the prior text and selection if it becomes a file.
                            if (activeFocus && !inputMethodComposing && newEnd - start > 1) {
                                const inserted = after.substring(start, newEnd)
                                const selectedMarks = classicMarks.filter(mark => mark.start >= start
                                    && mark.start + mark.glyph.length <= oldEnd)
                                    .map(mark => ({start: mark.start - start, glyph: mark.glyph, name: mark.name}))
                                const existingWire = classicMarks.length
                                    ? window.controller.composerClassicWireText(before, classicMarks) : before
                                const selected = before.substring(start, oldEnd)
                                const selectedWire = selectedMarks.length
                                    ? window.controller.composerClassicWireText(selected, selectedMarks) : selected
                                const destination = loadedDestination
                                savingDraft = true
                                const attached = window.controller.attachOversizedPaste(existingWire, selectedWire,
                                    inserted, destination)
                                savingDraft = false
                                if (attached) {
                                    if (destination !== String(window.controller.composerDraft.context)) {
                                        reloadDraft()
                                        return true
                                    }
                                    initialized = false
                                    classicLast = null
                                    text = before
                                    classicPrevious = before
                                    select(start, oldEnd)
                                    initialized = true
                                    scheduleCompletion()
                                    return true
                                }
                            }
                            const last = classicLast
                            classicLast = null
                            remapClassic(start, oldEnd, after.substring(start, newEnd), "", 0)
                            classicPrevious = after
                            // Software keyboards can send a deletion as an IME
                            // commit rather than a Key_Backspace event.
                            if (last && activeFocus && !inputMethodComposing
                                && newEnd === start && oldEnd === last.end
                                && start >= last.start && start < last.end
                                && before.substring(last.start, last.end) === last.glyph) {
                                Qt.callLater(function() {
                                    if (editor.classicRevision !== revision || editor.text !== after
                                        || editor.inputMethodComposing)
                                        return
                                    editor.classicReplace(last.start, start, last.alias,
                                                          last.start + last.alias.length, null)
                                })
                                return
                            }
                            // Only an individual committed character, not a pasted
                            // string or a selection replacement, starts conversion.
                            if (!activeFocus || oldEnd !== start || newEnd !== start + 1)
                                return
                            Qt.callLater(function() {
                                if (editor.classicRevision !== revision || editor.text !== after
                                    || editor.inputMethodComposing || !editor.activeFocus
                                    || editor.cursorPosition !== newEnd
                                    || editor.selectionStart !== editor.selectionEnd)
                                    return
                                const edit = window.controller.composerClassicSmiley(after, newEnd,
                                                                                      editor.loadedDestination)
                                if (edit.start === undefined)
                                    return
                                const trailing = after.substring(edit.end, newEnd)
                                const glyph = String(edit.glyph)
                                editor.classicReplace(edit.start, edit.end, glyph,
                                    edit.start + glyph.length + trailing.length,
                                    {start: edit.start, glyph: glyph, name: String(edit.name)})
                                editor.classicLast = {start: edit.start,
                                    end: edit.start + glyph.length + trailing.length,
                                    glyph: glyph + trailing, alias: String(edit.alias) + trailing}
                            })
                        }
                        Keys.onPressed: function(event) {
                            const last = classicLast
                            if (event.key === Qt.Key_Backspace && last && !inputMethodComposing
                                && selectionStart === selectionEnd && cursorPosition === last.end
                                && text.substring(last.start, last.end) === last.glyph) {
                                classicLast = null
                                classicReplace(last.start, last.end, last.alias,
                                               last.start + last.alias.length, null)
                                event.accepted = true
                            }
                        }
                        function dismissCompletion() {
                            completionTimer.stop()
                            completionDismissed = true
                            completionState = ({})
                            window.controller.cancelComposerCompletion(loadedDestination)
                        }
                        function refreshCompletion() {
                            if (completionDismissed)
                                return
                            if (!initialized || !activeFocus || inputMethodComposing || selectionStart !== selectionEnd) {
                                completionState = ({})
                                window.controller.cancelComposerCompletion(loadedDestination)
                                return
                            }
                            completionState = window.controller.composerCompletion(text, cursorPosition, loadedDestination)
                        }
                        function scheduleCompletion() { completionTimer.restart() }
                        function acceptCompletion(token) {
                            // Recompute the active range at the actual tap.
                            const state = window.controller.composerCompletion(text, cursorPosition, loadedDestination)
                            if (state.context !== loadedDestination || !state.rows
                                || !state.rows.some(row => row.token === token))
                                return
                            const replacement = token + (state.appendSpace ? " " : "")
                            classicLast = null
                            classicReplace(state.start, state.end, replacement,
                                           state.start + replacement.length, null)
                            completionState = ({})
                            window.controller.cancelComposerCompletion(loadedDestination)
                            forceActiveFocus()
                        }
                        Keys.onEscapePressed: function(event) {
                            if (window.controller.cancelPostEdit() || window.controller.cancelScheduledEdit()) event.accepted = true
                        }
                        Keys.onTabPressed: function(event) {
                            if (inputMethodComposing || selectionStart !== selectionEnd)
                                return
                            const state = window.controller.composerCompletion(text, cursorPosition, loadedDestination)
                            if (state.rows && state.rows.length > 0) {
                                acceptCompletion(String(state.rows[0].token))
                                event.accepted = true
                            }
                        }
                        Timer {
                            id: completionTimer
                            interval: 100
                            onTriggered: editor.refreshCompletion()
                        }
                        onCursorPositionChanged: { completionDismissed = false; scheduleCompletion() }
                        onSelectionStartChanged: scheduleCompletion()
                        onSelectionEndChanged: scheduleCompletion()
                        onActiveFocusChanged: { completionDismissed = false; scheduleCompletion() }
                        onInputMethodComposingChanged: scheduleCompletion()
                        function formatMarkdown(command) {
                            if (!initialized || inputMethodComposing)
                                return
                            const edit = window.controller.formatComposer(text, selectionStart, selectionEnd,
                                                                          command, loadedDestination)
                            applyFormattedEdit(edit, command)
                        }
                        function applyEdit(edit) {
                            applyFormattedEdit(edit, "")
                        }
                        Connections {
                            target: postActions
                            function onQuoteSelected(quote, destination) {
                                // The modal popup may restore focus on close.
                                // Recheck the exact composer destination before
                                // applying the selection in the active editor.
                                Qt.callLater(function() {
                                    if (!editor.initialized || editor.readOnly || editor.inputMethodComposing
                                        || editor.loadedDestination !== destination
                                        || String(window.controller.composerDraft.context) !== destination)
                                        return
                                    const edit = window.controller.insertSelectionQuote(editor.text,
                                        editor.selectionEnd, quote, destination)
                                    editor.applyEdit(edit)
                                })
                            }
                        }
                        function applyFormattedEdit(edit, command) {
                            if (!initialized || inputMethodComposing || edit.start === undefined)
                                return
                            // Suppress intermediate edits from autosave.
                            ++classicRevision
                            classicLast = null
                            initialized = false
                            remapClassic(edit.start, edit.end, edit.replacement, command || "",
                                         edit.selectionStart)
                            remove(edit.start, edit.end)
                            insert(edit.start, edit.replacement)
                            select(edit.selectionStart, edit.selectionEnd)
                            classicPrevious = text
                            initialized = true
                            saveCurrentDraft()
                            forceActiveFocus()
                        }
                        function reloadDraft() {
                            const state = window.controller.composerDraft
                            if (initialized && loadedDestination === state.context
                                && wireText() === state.message)
                                return
                            initialized = false
                            completionDismissed = false
                            completionState = ({})
                            if (loadedDestination !== state.context)
                                conversation.previewVisible = false
                            loadedDestination = state.context
                            ++classicRevision
                            classicLast = null
                            const loaded = window.controller.composerClassicLoad(state.message || "")
                            classicMarks = loaded.marks || []
                            text = String(loaded.text || "")
                            classicPrevious = text
                            initialized = true
                            if (state.scheduledEdit || state.editPost) {
                                const destination = loadedDestination
                                Qt.callLater(function() {
                                    if (editor.loadedDestination === destination) editor.forceActiveFocus()
                                })
                            }
                            scheduleCompletion()
                        }
                        Connections {
                            target: window.controller
                            function onDraftChanged() {
                                if (!editor.savingDraft)
                                    editor.reloadDraft()
                            }
                            function onComposerCompletionsChanged() {
                                editor.scheduleCompletion()
                            }
                        }
                        readOnly: window.controller.voiceBusy || window.controller.scheduling
                        placeholderText: conversation.draftState.editPost ? qsTr("Edit message")
                            : window.controller.rootId.length ? qsTr("Reply") : qsTr("Message")
                        placeholderTextColor: MobileTheme.placeholderText
                        font: MobileTheme.customChatFont ? MobileTheme.chatFont : Qt.font({pixelSize: 16})
                        topPadding: 12
                        bottomPadding: 12
                        leftPadding: 12
                        rightPadding: 12
                        verticalAlignment: TextEdit.AlignVCenter
                        wrapMode: TextEdit.Wrap
                        Component.onCompleted: reloadDraft()
                        onTextChanged: {
                            completionDismissed = false
                            scheduleCompletion()
                            if (initialized && loadedDestination === conversation.draftState.context
                                && window.controller.channelId.length > 0) {
                                if (handleClassicChange())
                                    return
                                saveCurrentDraft()
                                if (activeFocus && text.trim().length > 0 && window.active
                                    && Qt.application.state === Qt.ApplicationActive)
                                    window.controller.publishTyping()
                            }
                        }
                    }
                }
                ComposerActionButton {
                    objectName: "composerAttachButton"
                    Layout.alignment: Qt.AlignBottom
                    Layout.preferredWidth: 48
                    Layout.preferredHeight: 48
                    icon.source: "qrc:/sidebar-icons/paperclip.svg"
                    Accessible.name: qsTr("Attach files")
                    enabled: !window.controller.importingFiles && !window.controller.voiceBusy && !conversation.draftState.scheduledEdit
                    onClicked: {
                        attachmentPicker.destination = conversation.draftState.context
                        attachmentPicker.open()
                    }
                }
                Item {
                    Layout.alignment: Qt.AlignBottom
                    Layout.preferredWidth: 48
                    Layout.preferredHeight: 48
                    ComposerActionButton {
                        id: sendButton
                        objectName: "composerSendButton"
                        anchors.fill: parent
                        readonly property bool hasContent: editor.text.trim().length > 0 || editor.preeditText.trim().length > 0
                            || (conversation.draftState.attachments || []).length > 0 || !!conversation.draftState.scheduledHasFiles
                            || Number(conversation.draftState.editExistingFiles || 0) > 0
                        readonly property bool editing: !!conversation.draftState.editPost
                        icon.source: editing ? Qt.resolvedUrl("icons/check.svg")
                            : hasContent || recordGesture.locked ? Qt.resolvedUrl("icons/send.svg")
                            : "qrc:/sidebar-icons/voice-microphone.svg"
                        readonly property string priority: editing ? "" : String(window.controller.composerPriority.value || "")
                        icon.color: !enabled ? MobileTheme.placeholderText
                            : priority.length ? MobileTheme.accent : MobileTheme.primaryText
                        Accessible.name: (recordGesture.locked ? qsTr("Send recording")
                                        : editing ? qsTr("Save edit") : hasContent ? qsTr("Send") : qsTr("Record voice message"))
                            + (priority === "urgent" ? " · " + qsTr("Urgent")
                                : priority === "important" ? " · " + qsTr("Important") : "")
                        enabled: recordGesture.holding || (recordGesture.locked && window.controller.voiceRecording)
                            || (window.controller.canSend && !window.controller.importingFiles && !window.controller.voiceBusy
                                && !window.controller.scheduling && (!editing || hasContent))
                        down: recordGesture.holding || pressed
                        onClicked: {
                            if (recordGesture.locked && window.controller.voiceRecording)
                                window.controller.finishVoice(true)
                            else {
                                const destination = editor.loadedDestination
                                if (editor.prepareSubmission(destination) && hasContent
                                    && window.controller.send(editor.wireText(), destination))
                                    editor.reloadDraft()
                            }
                        }
                    }
                    VoiceRecordGesture {
                        id: recordGesture
                        anchors.fill: parent
                        z: 1
                        available: window.controller.canSend && !sendButton.hasContent && !conversation.draftState.scheduledEdit && !conversation.draftState.editPost
                            && !window.controller.importingFiles && !window.controller.voiceBusy && !window.controller.scheduling
                        recording: window.controller.voiceRecording
                        onStartRequested: window.controller.startVoice(editor.loadedDestination)
                        onFinishRequested: function(send) { window.controller.finishVoice(send) }
                    }
                }
            }
        }
    }
}
