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
    readonly property bool notificationPage: currentPage === "notifications"
    property BackLayer backLayer: BackLayer { surface: popup }
    property string error: ""
    property string currentPage: ""
    onClosed: form.discard()
    onAboutToShow: {
        form.reload()
        error = ""
        currentPage = form.pages.length ? String(form.pages[0].id) : ""
    }
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 440)
    height: Math.min(Math.max(0, parent.height - 24),
        heading.implicitHeight + pageSelector.implicitHeight + settingsView.implicitHeight
        + footer.implicitHeight + 3 * content.spacing + topPadding + bottomPadding
        + (notificationHint.visible ? notificationHint.implicitHeight + content.spacing : 0)
        + (notificationPermission.visible ? notificationPermission.implicitHeight + content.spacing : 0)
        + (errorLabel.visible ? errorLabel.implicitHeight + content.spacing : 0))
    modal: true
    focus: true
    padding: 12
    popupType: Popup.Item
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
    }
    contentItem: ColumnLayout {
        id: content
        Label {
            id: heading
            text: qsTr("Settings")
            font.bold: true
        }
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
        BackComboBox {
            id: pageSelector
            objectName: "settingsPageSelector"
            Layout.fillWidth: true
            model: popup.form.pages
            textRole: "title"
            valueRole: "id"
            currentIndex: popup.form.pages.findIndex(page => page.id === popup.currentPage)
            onActivated: {
                popup.currentPage = String(currentValue)
                settingsScroll.contentY = 0
            }
        }
        Flickable {
            id: settingsScroll
            objectName: "settingsBodyScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: settingsView.implicitHeight
            clip: true
            contentWidth: width
            contentHeight: settingsView.implicitHeight
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            SettingsFormView {
                id: settingsView
                width: settingsScroll.width
                form: popup.form
                fontCodec: popup.fontCodec
                page: popup.currentPage
            }
        }
        Label {
            id: errorLabel
            Layout.fillWidth: true
            visible: popup.error.length > 0
            text: popup.error
            wrapMode: Text.WordWrap
        }
        RowLayout {
            id: footer
            Layout.fillWidth: true
            Button {
                objectName: "settingsCancel"
                Layout.fillWidth: true
                text: qsTr("Cancel")
                onClicked: popup.close()
            }
            Button {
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
