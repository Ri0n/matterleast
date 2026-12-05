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
    property var teams: []
    property var categories: []
    readonly property var currentCategory: categories.find(item => item.current) || ({})
    property string team: ""
    property string mode: ""
    property string request: ""
    property int serial: 0
    property bool busy: false
    property string error: ""
    signal reorderRequested()
    function showTarget(row) {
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
        if (!team.length && action !== "hide")
            return
        busy = true
        error = ""
        request = String(++serial)
        controller.performSidebarCategoryAction(target.account, team, String(target.category || ""),
            String(target.channel || ""), action, value || "", request)
    }
    Connections {
        target: popup.controller
        function onAccountChanged() { if (popup.visible) popup.close() }
        function onSidebarCategoryActionFinished(request, success, error) {
            if (!popup.visible || popup.request !== request)
                return
            popup.busy = false
            if (success)
                popup.close()
            else
                popup.error = error
        }
    }
    onModeChanged: bodyScroll.contentY = 0
    onAboutToShow: bodyScroll.contentY = 0
    onAboutToHide: request = ""
    onClosed: busy = false
    anchors.centerIn: parent
    width: Math.min(360, parent.width - 24)
    height: Math.min(Math.max(0, parent.height - 24),
        heading.implicitHeight + body.implicitHeight + footer.implicitHeight
        + 2 * content.spacing + topPadding + bottomPadding)
    padding: 12
    modal: true
    focus: true
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
        border.width: 1
    }
    contentItem: ColumnLayout {
        id: content
        spacing: 8
        Label {
            id: heading
            Layout.fillWidth: true
            text: popup.mode === "move" ? qsTr("Move to category")
                : String(popup.target.label || "")
            textFormat: Text.PlainText
            font.bold: true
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
                spacing: 8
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
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.canHide && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Hide from Direct Messages")
                    onClicked: popup.mode = "hide"
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.canLeaveTeam && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Leave team…")
                    onClicked: popup.mode = "leaveTeam"
                }
                Button {
                    objectName: "sidebarMoveCategoryAction"
                    Layout.fillWidth: true
                    visible: !!popup.target.channel && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Move to category…")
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
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.dragCategory && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Reorder sidebar")
                    onClicked: {
                        popup.close()
                        popup.reorderRequested()
                    }
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.currentCategory.removable && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Return to default category")
                    onClicked: popup.submit("removeCategory", "")
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: popup.mode === "" && (!!popup.currentCategory.previous || !!popup.currentCategory.next)
                    Button {
                        Layout.fillWidth: true
                        text: qsTr("Move up")
                        enabled: !popup.busy && !!popup.currentCategory.previous
                        onClicked: popup.submit("channelUp", "")
                    }
                    Button {
                        Layout.fillWidth: true
                        text: qsTr("Move down")
                        enabled: !popup.busy && !!popup.currentCategory.next
                        onClicked: popup.submit("channelDown", "")
                    }
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.canCreateCategory && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Create category")
                    onClicked: { nameField.text = ""; popup.mode = "create" }
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.custom && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Rename category")
                    onClicked: { nameField.text = String(popup.target.label); popup.mode = "rename" }
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.muteAllowed && popup.mode === ""
                    enabled: !popup.busy
                    text: popup.target.muted ? qsTr("Unmute category") : qsTr("Mute category")
                    onClicked: popup.submit("mute", popup.target.muted ? "false" : "true")
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.category && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Mark category read")
                    onClicked: popup.mode = "read"
                }
                Button {
                    Layout.fillWidth: true
                    visible: (!!popup.target.category || !!popup.target.mergedSorting) && popup.mode === ""
                    enabled: !popup.busy
                    text: popup.target.mergedSorting ? qsTr("Sort direct messages") : qsTr("Sort category")
                    onClicked: popup.mode = "sort"
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: !!popup.target.category && popup.mode === ""
                    Button {
                        Layout.fillWidth: true
                        text: qsTr("Move up")
                        enabled: !popup.busy && !!popup.target.canMoveUp
                        onClicked: popup.submit("up", "")
                    }
                    Button {
                        Layout.fillWidth: true
                        text: qsTr("Move down")
                        enabled: !popup.busy && !!popup.target.canMoveDown
                        onClicked: popup.submit("down", "")
                    }
                }
                Button {
                    Layout.fillWidth: true
                    visible: !!popup.target.custom && popup.mode === ""
                    enabled: !popup.busy
                    text: qsTr("Delete category")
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
                    visible: ["delete", "read", "hide", "leaveTeam"].indexOf(popup.mode) >= 0
                    text: popup.mode === "delete" ? qsTr("Delete this category? Conversations return to their default categories.")
                        : popup.mode === "hide" ? qsTr("Hide this conversation from Direct Messages? Unread conversations, Favorites and custom categories retain their existing visibility. New messages can bring it back.")
                        : popup.mode === "leaveTeam" ? qsTr("Leave this team and its channels?")
                        : qsTr("Mark every conversation in this category as read?")
                    wrapMode: Text.Wrap
                }
                Button {
                    Layout.fillWidth: true
                    visible: popup.mode.length > 0 && popup.mode !== "sort" && popup.mode !== "move"
                    enabled: !popup.busy && (["delete", "read", "hide", "leaveTeam"].indexOf(popup.mode) >= 0
                        || nameField.text.trim().length > 0)
                    text: qsTr("Confirm")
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
            text: popup.mode.length ? qsTr("Back") : qsTr("Close")
            onClicked: {
                if (popup.mode.length) {
                    popup.mode = ""
                    popup.error = ""
                } else {
                    popup.close()
                }
            }
        }
    }
}
