// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    popupType: Popup.Item
    objectName: "sidebarCategoryPopup"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() {
            if (popup.busy)
                return
            if (popup.mode.length) {
                popup.mode = ""
                popup.error = ""
            } else {
                popup.close()
            }
        }
    }
    required property var controller
    property var target: ({})
    property var conversation: ({})
    signal channelDetailsRequested(var details, string action)
    signal membersRequested(string account, string team, string channel)
    signal invitationsRequested()
    property string pendingAction: ""
    property var pendingDetails: null
    signal profileRequested(string account, string user)
    property var teams: []
    property var categories: []
    readonly property var currentCategory: categories.find(item => item.current) || ({})
    property string team: ""
    property string mode: ""
    property string request: ""
    property int serial: 0
    property bool busy: false
    property string error: ""
    property rect anchorRect: Qt.rect(0, 0, 0, 0)
    readonly property bool menuMode: mode === ""
    readonly property bool anchored: menuMode && anchorRect.height > 0
    function showTarget(row, anchorItem) {
        if (anchorItem) {
            const p = anchorItem.mapToItem(parent, 0, 0)
            anchorRect = Qt.rect(p.x, p.y, anchorItem.width, anchorItem.height)
        } else {
            anchorRect = Qt.rect(0, 0, 0, 0)
        }
        pendingDetails = null
        target = row
        mode = ""
        request = ""
        busy = false
        error = ""
        teams = row.channel ? controller.sidebarCategoryTeams(row.account, row.channel) : []
        team = String(row.team || "")
        if (!team.length && teams.length === 1)
            team = String(teams[0].id)
        teamBox.currentIndex = teams.findIndex(item => item.id === team)
        refreshCategories()
        open()
    }
    function refreshCategories() {
        categories = target.channel && team.length
            ? controller.sidebarCategoryOptions(target.account, team, target.channel) : []
        conversation = target.channel
            ? controller.sidebarConversationState(String(target.account), team, String(target.channel)) : ({})
    }
    function showChannelDetails(action) {
        const details = controller.sidebarConversationState(String(target.account), team, String(target.channel))
        if (!details.teamChannel) {
            error = qsTr("Conversation is no longer available.")
            return
        }
        pendingDetails = { account: String(details.account), team: String(details.team),
            channel: String(details.channel), action: action || "" }
        close()
    }
    function submit(action, value) {
        if (busy)
            return
        if (target.mergedSorting && action === "sort") {
            if (controller.setMergedDirectSorting(String(target.view), value))
                popup.close()
            else
                error = qsTr("Could not save conversation sorting.")
            return
        }
        if (!team.length && ["hide", "copyLink", "copyReference", "toggleMute", "leaveChannel"].indexOf(action) < 0)
            return
        busy = true
        error = ""
        request = String(++serial)
        pendingAction = action
        controller.performSidebarCategoryAction(target.account, team, String(target.category || ""),
            String(target.channel || ""), action, value || "", request)
    }
    Connections {
        target: popup.controller
        function onAccountChanged() {
            popup.pendingDetails = null
            if (popup.visible) popup.close()
        }
        function onSidebarCategoryActionFinished(request, success, error) {
            if (!popup.visible || popup.request !== request)
                return
            popup.busy = false
            if (success) {
                const invite = popup.pendingAction === "inviteMembers"
                popup.close()
                if (invite) popup.invitationsRequested()
            } else
                popup.error = error
        }
    }
    onModeChanged: bodyScroll.contentY = 0
    onAboutToShow: bodyScroll.contentY = 0
    onAboutToHide: request = ""
    onClosed: {
        busy = false
        const next = pendingDetails
        pendingDetails = null
        if (next) {
            const details = controller.sidebarConversationState(next.account, next.team, next.channel)
            if (details.teamChannel) channelDetailsRequested(details, next.action)
        }
    }
    width: Math.min(menuMode ? 312 : 360, parent.width - 16)
    height: Math.min(Math.max(0, parent.height - 16),
        heading.implicitHeight + body.implicitHeight
        + (footer.visible ? footer.implicitHeight + content.spacing : 0)
        + content.spacing + topPadding + bottomPadding)
    x: anchored ? Math.max(8, Math.min(parent.width - width - 8,
        anchorRect.x + anchorRect.width - width)) : (parent.width - width) / 2
    y: anchored ? Math.max(8, Math.min(parent.height - height - 8,
        anchorRect.y + anchorRect.height + height + 12 <= parent.height
            ? anchorRect.y + anchorRect.height + 4 : anchorRect.y - height - 4))
        : (parent.height - height) / 2
    padding: menuMode ? 6 : 12
    modal: true
    dim: !menuMode
    focus: true
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnPressOutside
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    component ActionRow: ItemDelegate {
        Layout.fillWidth: true
        enabled: !popup.busy
        leftPadding: 12
        rightPadding: 12
        topPadding: 9
        bottomPadding: 9
        font.pixelSize: 15
        icon.width: 20
        icon.height: 20
        icon.color: MobileTheme.secondaryText
        implicitHeight: Math.max(44, implicitContentHeight + topPadding + bottomPadding)
        background: Rectangle {
            radius: 8
            color: parent.down ? MobileTheme.headerBackground : "transparent"
        }
    }
    contentItem: ColumnLayout {
        id: content
        spacing: popup.menuMode ? 2 : 8
        Label {
            id: heading
            Layout.fillWidth: true
            text: popup.mode === "move" ? qsTr("Move to category")
                : String(popup.target.label || "")
            textFormat: Text.PlainText
            font.bold: true
            font.pixelSize: popup.menuMode ? 13 : 16
            color: popup.menuMode ? MobileTheme.secondaryText : MobileTheme.primaryText
            leftPadding: popup.menuMode ? 12 : 0
            rightPadding: popup.menuMode ? 12 : 0
            topPadding: popup.menuMode ? 6 : 0
            bottomPadding: popup.menuMode ? 4 : 0
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }
        Flickable {
            id: bodyScroll
            objectName: "sidebarCategoryBodyScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: body.implicitHeight
            clip: true
            contentWidth: width
            contentHeight: body.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: body
                width: bodyScroll.width
                spacing: popup.menuMode ? 0 : 8
                BackComboBox {
                    id: teamBox
                    Layout.fillWidth: true
                    visible: !!popup.target.channel && popup.teams.length > 1
                        && (popup.mode === "" || popup.mode === "move")
                    enabled: !popup.busy
                    model: popup.teams
                    textRole: "label"
                    displayText: currentIndex < 0 ? qsTr("Choose team") : currentText
                    onActivated: {
                        popup.team = String(popup.teams[currentIndex].id)
                        popup.refreshCategories()
                    }
                }
                ActionRow {
                    objectName: "sidebarCopyReferenceAction"
                    visible: popup.menuMode && !!popup.conversation.copyReference
                    text: qsTr("Copy reference")
                    icon.source: "qrc:/sidebar-icons/copy.svg"
                    onClicked: popup.submit("copyReference", "")
                }
                ActionRow {
                    objectName: "sidebarCopyLinkAction"
                    visible: popup.menuMode && !!popup.target.channel
                    enabled: !popup.busy && !!popup.conversation.copyLink
                    text: qsTr("Copy link to chat")
                    icon.source: "qrc:/sidebar-icons/link.svg"
                    onClicked: popup.submit("copyLink", "")
                }
                ActionRow {
                    objectName: "sidebarChannelDetailsAction"
                    visible: popup.menuMode && !!popup.conversation.teamChannel
                    text: qsTr("View channel details")
                    icon.source: "qrc:/sidebar-icons/menu-info.svg"
                    onClicked: popup.showChannelDetails("")
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.canEdit
                    text: qsTr("Edit channel properties…")
                    icon.source: "qrc:/sidebar-icons/edit.svg"
                    onClicked: popup.showChannelDetails("properties")
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.canEdit
                    text: qsTr("View channel members")
                    icon.source: "qrc:/sidebar-icons/members.svg"
                    onClicked: {
                        const account = String(popup.target.account)
                        const team = String(popup.team)
                        const channel = String(popup.target.channel)
                        popup.close()
                        popup.membersRequested(account, team, channel)
                    }
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.canEdit
                    text: qsTr("Add members…")
                    icon.source: "qrc:/sidebar-icons/members.svg"
                    onClicked: popup.submit("inviteMembers", "")
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.profileId
                    text: qsTr("View profile")
                    icon.source: "qrc:/sidebar-icons/members.svg"
                    onClicked: {
                        const account = String(popup.target.account)
                        const user = String(popup.conversation.profileId)
                        popup.close()
                        popup.profileRequested(account, user)
                    }
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.connected
                    text: qsTr("Search in conversation")
                    icon.source: "qrc:/sidebar-icons/search.svg"
                    onClicked: {
                        if (popup.controller.searchSidebarConversation(String(popup.target.account),
                            popup.team, String(popup.target.channel)))
                            popup.close()
                    }
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.canFavorite
                    text: popup.conversation.favorite ? qsTr("Remove from Favorites") : qsTr("Add to Favorites")
                    icon.source: "qrc:/sidebar-icons/heart-filled.svg"
                    onClicked: popup.submit("favorite", "")
                }
                ActionRow {
                    visible: popup.menuMode && !!popup.conversation.connected
                    text: popup.conversation.muted ? qsTr("Unmute conversation") : qsTr("Mute conversation")
                    icon.source: "qrc:/sidebar-icons/bell.svg"
                    onClicked: popup.submit("toggleMute", "")
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: !!popup.target.canHide && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Hide from Direct Messages")
                    icon.source: "qrc:/sidebar-icons/eye.svg"
                    onClicked: popup.mode = "hide"
                }
                ActionRow {
                    objectName: "sidebarLeaveChannelAction"
                    visible: popup.menuMode && !!popup.conversation.canLeave
                    text: qsTr("Leave channel…")
                    icon.source: "qrc:/sidebar-icons/menu-logout.svg"
                    onClicked: popup.mode = "leaveChannel"
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: !!popup.target.canLeaveTeam && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Leave team…")
                    icon.source: "qrc:/sidebar-icons/menu-logout.svg"
                    onClicked: popup.mode = "leaveTeam"
                }
                ActionRow {
                    objectName: "sidebarMoveCategoryAction"
                    Layout.fillWidth: true
                    visible: !!popup.target.channel && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Move to category…")
                    icon.source: "qrc:/sidebar-icons/menu-folder.svg"
                    onClicked: popup.mode = "move"
                }
                Label {
                    Layout.fillWidth: true
                    visible: popup.mode === "move" && !popup.categories.length
                    text: popup.team.length ? qsTr("No categories available") : qsTr("Choose a team")
                    wrapMode: Text.Wrap
                }
                Repeater {
                    model: popup.mode === "move" ? popup.categories : []
                    ItemDelegate {
                        required property var modelData
                        Layout.fillWidth: true
                        contentItem: Label {
                            text: String(modelData.label) + (modelData.current ? " ✓" : "")
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: MobileTheme.primaryText
                        }
                        enabled: !popup.busy && !modelData.current
                        onClicked: popup.submit("move", String(modelData.id))
                    }
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: !!popup.currentCategory.removable && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Return to default category")
                    icon.source: "qrc:/sidebar-icons/refresh.svg"
                    onClicked: popup.submit("removeCategory", "")
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: (!!popup.target.canCreateCategory || !!popup.conversation.canCreateCategory) && popup.mode === ""
                    enabled: !popup.busy
                    text: popup.target.channel ? qsTr("Create category and move…") : qsTr("Create category")
                    icon.source: "qrc:/sidebar-icons/add.svg"
                    onClicked: { nameField.text = ""; popup.mode = "create" }
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: !!popup.target.custom && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Rename category")
                    icon.source: "qrc:/sidebar-icons/edit.svg"
                    onClicked: { nameField.text = String(popup.target.label); popup.mode = "rename" }
                }
                ActionRow {
                    Layout.fillWidth: true
                    icon.source: "qrc:/sidebar-icons/bell.svg"
                    visible: !!popup.target.muteAllowed && popup.mode === ""
                    enabled: !popup.busy
                    text: popup.target.muted ? qsTr("Unmute category") : qsTr("Mute category")
                    onClicked: popup.submit("mute", popup.target.muted ? "false" : "true")
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: !!popup.target.category && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Mark category read")
                    icon.source: "qrc:/sidebar-icons/text-check.svg"
                    onClicked: popup.mode = "read"
                }
                ActionRow {
                    Layout.fillWidth: true
                    icon.source: "qrc:/sidebar-icons/format-numbered-list.svg"
                    visible: (!!popup.target.category || !!popup.target.mergedSorting) && popup.mode === ""
                    enabled: !popup.busy
                    text: popup.target.mergedSorting ? qsTr("Sort direct messages") : qsTr("Sort category")
                    onClicked: popup.mode = "sort"
                }
                ActionRow {
                    Layout.fillWidth: true
                    visible: !!popup.target.custom && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Delete category")
                    icon.source: "qrc:/sidebar-icons/trash.svg"
                    onClicked: popup.mode = "delete"
                }
                Repeater {
                    model: popup.mode === "sort"
                        ? [{value: "alpha", label: qsTr("Alphabetically")},
                           {value: "recent", label: qsTr("Recent activity")}].concat(popup.target.manualAllowed
                            ? [{value: "manual", label: qsTr("Manually")}] : []) : []
                    ItemDelegate {
                        required property var modelData
                        Layout.fillWidth: true
                        enabled: !popup.busy && popup.target.sorting !== modelData.value
                        text: modelData.label + (popup.target.sorting === modelData.value ? " ✓" : "")
                        onClicked: popup.submit("sort", modelData.value)
                    }
                }
                TextField {
                    id: nameField
                    Layout.fillWidth: true
                    visible: popup.mode === "create" || popup.mode === "rename"
                    enabled: !popup.busy
                    placeholderText: qsTr("Category name")
                }
                Label {
                    Layout.fillWidth: true
                    visible: ["delete", "read", "hide", "leaveTeam", "leaveChannel"].indexOf(popup.mode) >= 0
                    text: popup.mode === "delete" ? qsTr("Delete this category? Conversations return to their default categories.")
                        : popup.mode === "hide" ? qsTr("Hide this conversation from Direct Messages? Unread conversations, Favorites and custom categories retain their existing visibility. New messages can bring it back.")
                        : popup.mode === "leaveTeam" ? qsTr("Leave this team and its channels?")
                        : popup.mode === "leaveChannel" ? qsTr("Leave this channel? You will no longer receive its messages.")
                        : qsTr("Mark every conversation in this category as read?")
                    wrapMode: Text.Wrap
                }
                Button {
                    Layout.fillWidth: true
                    visible: popup.mode.length > 0 && popup.mode !== "sort" && popup.mode !== "move"
                    enabled: !popup.busy && (["delete", "read", "hide", "leaveTeam", "leaveChannel"].indexOf(popup.mode) >= 0
                        || nameField.text.trim().length > 0)
                    text: popup.mode === "create" ? qsTr("Create") : popup.mode === "rename" ? qsTr("Save") : qsTr("Confirm")
                    onClicked: popup.submit(popup.mode, nameField.text)
                }
                BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: popup.busy; visible: running }
                Label {
                    Layout.fillWidth: true
                    visible: popup.error.length > 0
                    text: popup.error
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }
            }
        }
        Button {
            id: footer
            objectName: "sidebarCategoryFooter"
            Layout.fillWidth: true
            enabled: !popup.busy
            visible: !popup.menuMode
            text: qsTr("Back")
            onClicked: {
                popup.mode = ""
                popup.error = ""
            }
        }
    }
}
