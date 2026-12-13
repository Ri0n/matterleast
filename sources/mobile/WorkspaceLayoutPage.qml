// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Page {
    id: page
    objectName: "workspaceLayoutPage"
    required property var controller
    property real keyboardInset: 0
    property var draft: ({ accounts: [], profiles: [], views: [] })
    property string profileId: ""
    property string viewId: ""
    property string error: ""
    readonly property var profile: draft.profiles.find(p => p.id === profileId)
    readonly property var views: draft.views.filter(v => v.profile === profileId)
    readonly property var view: views.find(v => v.id === viewId)
    readonly property var profileAccounts: profile ? profile.members : []
    readonly property var visibleAccounts: view ? view.members : []
    readonly property var orderedAccounts: {
        const result = Array.from(visibleAccounts)
        for (const id of profileAccounts)
            if (result.indexOf(id) < 0) result.push(id)
        return result
    }
    signal closeRequested()

    function prepare() {
        const initial = controller.beginWorkspaceEdit()
        if (!initial.profiles || !initial.profiles.length)
            return false
        draft = initial
        const active = draft.views.find(v => v.id === draft.activeView)
        refresh(active ? active.profile : "", active ? active.id : "")
        error = ""
        scroll.contentY = 0
        return true
    }
    function refresh(p, v) {
        draft = controller.workspaceEditSnapshot()
        profileId = draft.profiles.some(item => item.id === p) ? p : draft.profiles[0].id
        viewId = views.some(item => item.id === v) ? v : views.length ? views[0].id : ""
        profileName.text = profile ? profile.name : ""
        viewName.text = view ? view.name : ""
        profilePicker.currentIndex = draft.profiles.findIndex(item => item.id === profileId)
        viewPicker.currentIndex = views.findIndex(item => item.id === viewId)
    }
    function flushNames() {
        if (profileId) controller.editWorkspace("renameProfile", profileId, profileName.text, 0)
        if (viewId) controller.editWorkspace("renameView", viewId, viewName.text, 0)
    }
    function change(action, id, value, number) {
        flushNames()
        const result = controller.editWorkspace(action, id, value, number)
        refresh(action === "addProfile" && result ? result : profileId,
                action === "addView" && result ? result : viewId)
        error = ""
    }
    function accountName(id) {
        const account = draft.accounts.find(a => a.id === id)
        return account ? account.name : id
    }
    function requestBack() {
        controller.cancelWorkspaceEdit()
        closeRequested()
        return true
    }
    StackView.onDeactivating: controller.cancelWorkspaceEdit()
    function save() {
        flushNames()
        error = controller.saveWorkspaceEdit()
        if (!error.length) closeRequested()
    }
    function revealFocusedField() {
        const field = profileName.activeFocus ? profileName : viewName.activeFocus ? viewName : null
        if (!field || scroll.height <= 0) return
        const y = field.mapToItem(scroll.contentItem, 0, 0).y
        if (y + field.height + 12 > scroll.contentY + scroll.height)
            scroll.contentY = Math.min(Math.max(0, scroll.contentHeight - scroll.height),
                                       y + field.height + 12 - scroll.height)
        else if (y < scroll.contentY) scroll.contentY = Math.max(0, y - 12)
    }
    onKeyboardInsetChanged: Qt.callLater(revealFocusedField)
    padding: 0
    background: Rectangle { color: MobileTheme.windowBackground }

    component ActionIcon: ToolButton {
        Layout.preferredWidth: 40
        Layout.preferredHeight: 44
        icon.width: 20
        icon.height: 20
        icon.color: enabled ? MobileTheme.primaryText : MobileTheme.divider
        background: Rectangle {
            radius: 8
            color: parent.down ? MobileTheme.surface : "transparent"
        }
    }
    component Section: Label {
        Layout.fillWidth: true
        font.pixelSize: 18
        font.bold: true
        color: MobileTheme.primaryText
        wrapMode: Text.WordWrap
    }
    component Hint: Label {
        Layout.fillWidth: true
        color: MobileTheme.secondaryText
        wrapMode: Text.WordWrap
    }
    component NameField: TextField {
        Layout.fillWidth: true
        Layout.preferredHeight: 44
        color: MobileTheme.primaryText
        placeholderTextColor: MobileTheme.placeholderText
        selectByMouse: true
        onActiveFocusChanged: if (activeFocus) Qt.callLater(page.revealFocusedField)
        background: Rectangle {
            radius: 8
            color: MobileTheme.surface
            border.width: parent.activeFocus ? 2 : 1
            border.color: parent.activeFocus ? MobileTheme.accent : MobileTheme.divider
        }
    }
    contentItem: Item {
        ColumnLayout {
            anchors.fill: parent
            anchors.bottomMargin: Math.min(parent.height, page.keyboardInset)
            spacing: 0
            ToolBar {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                padding: 4
                background: Rectangle { color: MobileTheme.headerBackground }
                contentItem: RowLayout {
                    ToolButton {
                        Layout.preferredWidth: 48
                        Layout.preferredHeight: 48
                        icon.source: Qt.resolvedUrl("icons/back.svg")
                        icon.width: 24
                        icon.height: 24
                        icon.color: MobileTheme.headerText
                        Accessible.name: qsTr("Back")
                        onClicked: page.requestBack()
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Server layout")
                        color: MobileTheme.headerText
                        font.pixelSize: 20
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Item { Layout.preferredWidth: 48 }
                }
            }
            Flickable {
                maximumFlickVelocity: MobileTheme.maximumFlickVelocity
                flickDeceleration: MobileTheme.flickDeceleration
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                clip: true
                contentWidth: width
                contentHeight: form.implicitHeight + 32
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: form
                    width: Math.max(0, Math.min(scroll.width - 32, 640))
                    x: Math.round((scroll.width - width) / 2)
                    y: 16
                    spacing: 8
                    Hint { text: qsTr("Profiles define which servers stay connected together. Views choose the visible subset and preserve their own tabs.") }
                    Section { text: qsTr("Connection profile") }
                    BackComboBox {
                        id: profilePicker
                        objectName: "workspaceProfilePicker"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 44
                        model: page.draft.profiles
                        textRole: "name"
                        onActivated: index => {
                            page.flushNames()
                            page.refresh(page.draft.profiles[index].id, "")
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Item { Layout.fillWidth: true }
                        ActionIcon {
                            icon.source: Qt.resolvedUrl("icons/up.svg")
                            Accessible.name: qsTr("Move profile up")
                            enabled: profilePicker.currentIndex > 0
                            onClicked: page.change("moveProfile", page.profileId, "", -1)
                        }
                        ActionIcon {
                            icon.source: Qt.resolvedUrl("icons/down.svg")
                            Accessible.name: qsTr("Move profile down")
                            enabled: profilePicker.currentIndex >= 0 && profilePicker.currentIndex + 1 < page.draft.profiles.length
                            onClicked: page.change("moveProfile", page.profileId, "", 1)
                        }
                        ActionIcon {
                            icon.source: "qrc:/sidebar-icons/add.svg"
                            Accessible.name: qsTr("New profile")
                            onClicked: page.change("addProfile", page.profileId, "", 0)
                        }
                        ActionIcon {
                            icon.source: "qrc:/sidebar-icons/trash.svg"
                            Accessible.name: qsTr("Delete profile")
                            enabled: page.draft.profiles.length > 1
                            onClicked: page.change("removeProfile", page.profileId, "", 0)
                        }
                    }
                    NameField {
                        id: profileName
                        objectName: "workspaceProfileName"
                        placeholderText: qsTr("Profile name")
                        Accessible.name: placeholderText
                    }
                    Hint { text: qsTr("Servers connected together when this profile is active") }
                    Repeater {
                        model: page.draft.accounts
                        delegate: CheckBox {
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.minimumHeight: 44
                            text: modelData.name
                            checked: page.profileAccounts.indexOf(modelData.id) >= 0
                            onToggled: page.change("profileMember", page.profileId, modelData.id, checked ? 1 : 0)
                            contentItem: Label {
                                text: parent.text
                                color: MobileTheme.primaryText
                                leftPadding: parent.indicator.width + parent.spacing
                                verticalAlignment: Text.AlignVCenter
                                wrapMode: Text.WrapAnywhere
                                textFormat: Text.PlainText
                            }
                        }
                    }
                    Rectangle { Layout.fillWidth: true; height: 1; color: MobileTheme.divider }
                    Section { text: qsTr("View") }
                    BackComboBox {
                        id: viewPicker
                        objectName: "workspaceViewPicker"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 44
                        model: page.views
                        textRole: "name"
                        onActivated: index => {
                            page.flushNames()
                            page.refresh(page.profileId, page.views[index].id)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Item { Layout.fillWidth: true }
                        ActionIcon {
                            icon.source: Qt.resolvedUrl("icons/up.svg")
                            Accessible.name: qsTr("Move view up")
                            enabled: viewPicker.currentIndex > 0
                            onClicked: page.change("moveView", page.viewId, "", -1)
                        }
                        ActionIcon {
                            icon.source: Qt.resolvedUrl("icons/down.svg")
                            Accessible.name: qsTr("Move view down")
                            enabled: viewPicker.currentIndex >= 0 && viewPicker.currentIndex + 1 < page.views.length
                            onClicked: page.change("moveView", page.viewId, "", 1)
                        }
                        ActionIcon {
                            icon.source: "qrc:/sidebar-icons/add.svg"
                            Accessible.name: qsTr("New view")
                            enabled: page.profileAccounts.length > 0
                            onClicked: page.change("addView", page.profileId, "", 0)
                        }
                        ActionIcon {
                            icon.source: "qrc:/sidebar-icons/trash.svg"
                            Accessible.name: qsTr("Delete view")
                            enabled: page.views.length > 1
                            onClicked: page.change("removeView", page.viewId, "", 0)
                        }
                    }
                    NameField {
                        id: viewName
                        objectName: "workspaceViewName"
                        placeholderText: qsTr("View name")
                        Accessible.name: placeholderText
                    }
                    Hint { text: qsTr("Servers visible in this view, in sidebar order") }
                    Repeater {
                        model: page.orderedAccounts
                        delegate: RowLayout {
                            id: memberRow
                            required property string modelData
                            readonly property string accountId: modelData
                            readonly property int memberIndex: page.visibleAccounts.indexOf(accountId)
                            Layout.fillWidth: true
                            CheckBox {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.minimumHeight: 44
                                text: page.accountName(memberRow.accountId)
                                checked: memberRow.memberIndex >= 0
                                onToggled: page.change("viewMember", page.viewId, memberRow.accountId, checked ? 1 : 0)
                                contentItem: Label {
                                    text: parent.text
                                    color: MobileTheme.primaryText
                                    leftPadding: parent.indicator.width + parent.spacing
                                    verticalAlignment: Text.AlignVCenter
                                    wrapMode: Text.WrapAnywhere
                                    textFormat: Text.PlainText
                                }
                            }
                            ActionIcon {
                                icon.source: Qt.resolvedUrl("icons/up.svg")
                                Accessible.name: qsTr("Move server up")
                                enabled: memberRow.memberIndex > 0
                                onClicked: page.change("moveMember", page.viewId, memberRow.accountId, -1)
                            }
                            ActionIcon {
                                icon.source: Qt.resolvedUrl("icons/down.svg")
                                Accessible.name: qsTr("Move server down")
                                enabled: memberRow.memberIndex >= 0 && memberRow.memberIndex + 1 < page.visibleAccounts.length
                                onClicked: page.change("moveMember", page.viewId, memberRow.accountId, 1)
                            }
                        }
                    }
                }
            }
            Label {
                visible: page.error.length > 0
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                text: page.error
                color: MobileTheme.primaryText
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 12
                Button {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 44
                    text: qsTr("Cancel")
                    onClicked: page.requestBack()
                }
                Button {
                    objectName: "workspaceLayoutSave"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 44
                    text: qsTr("Save")
                    onClicked: page.save()
                }
            }
        }
    }
}
