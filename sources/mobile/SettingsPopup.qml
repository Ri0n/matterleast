// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    objectName: "applicationSettingsPopup"
    required property var form
    required property var fontCodec
    property var nativeNotifications: null
    property var nativeDownloads: null
    readonly property bool downloadPage: currentPage === "attachments" && !!nativeDownloads
    readonly property bool notificationPage: currentPage === "notifications"
    property BackLayer backLayer: BackLayer {
        surface: popup
        dismiss: function() { popup.navigateBack() }
    }
    property string error: ""
    property string currentPage: ""
    readonly property var selectedPage: form.pages.find(page => page.id === currentPage) || ({})
    function navigateBack() {
        if (currentPage.length)
            currentPage = ""
        else
            close()
    }
    onCurrentPageChanged: {
        settingsScroll.contentY = 0
        if (downloadPage) nativeDownloads.refreshUsage()
    }
    onClosed: form.discard()
    onAboutToShow: {
        form.reload()
        error = ""
        currentPage = ""
        sectionList.contentY = 0
    }
    anchors.centerIn: parent
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    modal: true
    dim: false
    focus: true
    padding: 0
    popupType: Popup.Item
    closePolicy: Popup.NoAutoClose
    background: Rectangle { color: MobileTheme.windowBackground }
    contentItem: ColumnLayout {
        spacing: 0
        ToolBar {
            Layout.fillWidth: true
            implicitHeight: 56
            background: Rectangle { color: MobileTheme.headerBackground }
            contentItem: RowLayout {
                spacing: 4
                ToolButton {
                    objectName: "settingsBack"
                    Layout.preferredWidth: 48
                    Layout.preferredHeight: 48
                    icon.source: Qt.resolvedUrl("icons/back.svg")
                    icon.width: 24
                    icon.height: 24
                    icon.color: MobileTheme.headerText
                    Accessible.name: qsTr("Back")
                    onClicked: popup.navigateBack()
                }
                Label {
                    Layout.fillWidth: true
                    text: String(popup.selectedPage.title || qsTr("Settings"))
                    textFormat: Text.PlainText
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    color: MobileTheme.headerText
                }
                Item { Layout.preferredWidth: 48 }
            }
        }
        ListView {
            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
            flickDeceleration: MobileTheme.flickDeceleration
            id: sectionList
            objectName: "settingsSectionList"
            visible: !popup.currentPage.length
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: popup.form.pages
            boundsBehavior: Flickable.StopAtBounds
            delegate: ItemDelegate {
                id: sectionRow
                required property var modelData
                objectName: "settingsSection_" + modelData.id
                width: ListView.view.width
                height: 56
                leftPadding: 20
                rightPadding: 16
                contentItem: RowLayout {
                    Label {
                        Layout.fillWidth: true
                        text: String(sectionRow.modelData.title)
                        textFormat: Text.PlainText
                        font.pixelSize: 17
                        elide: Text.ElideRight
                    }
                    Image {
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 20
                        source: Qt.resolvedUrl("icons/chevron-right.svg")
                    }
                }
                background: Rectangle {
                    color: parent.down ? MobileTheme.headerBackground : "transparent"
                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 20
                        height: 1
                        color: MobileTheme.divider
                    }
                }
                onClicked: popup.currentPage = String(modelData.id)
            }
        }
        Flickable {
            maximumFlickVelocity: MobileTheme.maximumFlickVelocity
            flickDeceleration: MobileTheme.flickDeceleration
            id: settingsScroll
            objectName: "settingsBodyScroll"
            visible: !!popup.currentPage.length
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            Layout.topMargin: 12
            clip: true
            contentWidth: width
            contentHeight: settingsBody.implicitHeight
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: settingsBody
                width: settingsScroll.width
                spacing: 12
                Label {
                    id: notificationHint
                    Layout.fillWidth: true
                    visible: popup.notificationPage
                    text: popup.nativeNotifications
                        ? qsTr("System notifications can arrive while the app is running in the background. Delivery after Android suspends or stops the app is not guaranteed.")
                        : qsTr("Notification policy currently applies to in-app notifications only.")
                    wrapMode: Text.WordWrap
                }
                Button {
                    id: notificationPermission
                    Layout.fillWidth: true
                    visible: popup.notificationPage && !!popup.nativeNotifications
                    text: qsTr("Android notification settings")
                    onClicked: popup.nativeNotifications.requestPermission()
                }
                Button {
                    Layout.fillWidth: true
                    visible: popup.notificationPage && !!popup.nativeNotifications
                    text: qsTr("Full-screen incoming calls")
                    onClicked: popup.nativeNotifications.requestFullScreenPermission()
                }
                ColumnLayout {
                    id: downloadFolder
                    Layout.fillWidth: true
                    visible: popup.downloadPage
                    Label {
                        Layout.fillWidth: true
                        text: popup.nativeDownloads && popup.nativeDownloads.label.length
                            ? popup.nativeDownloads.label : qsTr("No download folder selected")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Button {
                            Layout.fillWidth: true
                            text: qsTr("Choose folder…")
                            onClicked: popup.nativeDownloads.choose()
                        }
                        Button {
                            text: qsTr("Use default")
                            enabled: !!popup.nativeDownloads && popup.nativeDownloads.customFolder
                            onClicked: popup.nativeDownloads.clear()
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Downloads use the default folder unless you choose another. Android grants access to the selected folder immediately. Save as remains available.")
                        wrapMode: Text.WordWrap
                        color: MobileTheme.secondaryText
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            Layout.fillWidth: true
                            text: popup.nativeDownloads ? popup.nativeDownloads.storageUsage : ""
                            wrapMode: Text.WordWrap
                        }
                        Button {
                            text: popup.nativeDownloads && popup.nativeDownloads.checking
                                ? qsTr("Checking…") : qsTr("Recheck storage")
                            enabled: !!popup.nativeDownloads && popup.nativeDownloads.label.length > 0
                                && !popup.nativeDownloads.checking
                            onClicked: popup.nativeDownloads.recheckStorage()
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        text: popup.nativeDownloads ? popup.nativeDownloads.storageStatus : ""
                        visible: text.length > 0
                        wrapMode: Text.WordWrap
                        color: MobileTheme.secondaryText
                    }
                }
                Loader {
                    Layout.fillWidth: true
                    active: popup.visible && !!popup.currentPage.length
                    sourceComponent: SettingsFormView {
                        form: popup.form
                        fontCodec: popup.fontCodec
                        page: popup.currentPage
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.margins: 12
            visible: popup.error.length > 0
            text: popup.error
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            Button {
                objectName: "settingsCancel"
                Layout.fillWidth: true
                text: qsTr("Cancel")
                onClicked: popup.close()
            }
            Button {
                objectName: "settingsSave"
                Layout.fillWidth: true
                text: qsTr("Save")
                onClicked: {
                    if (popup.form.apply())
                        popup.close()
                    else
                        popup.error = qsTr("Could not save settings.")
                }
            }
        }
    }
}
