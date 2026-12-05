// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    objectName: "applicationSettingsPopup"
    required property var form
    property BackLayer backLayer: BackLayer { surface: popup }
    property string error: ""
    property string currentPage: ""
    onAboutToShow: {
        form.reload()
        error = ""
        currentPage = form.pages.length ? String(form.pages[0].id) : ""
    }
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 440)
    height: Math.min(parent.height - 24, content.implicitHeight + 24)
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
            text: qsTr("Settings")
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            text: qsTr("Notification policy currently applies to in-app notifications only.")
            wrapMode: Text.WordWrap
        }
        BackComboBox {
            Layout.fillWidth: true
            model: popup.form.pages
            textRole: "title"
            valueRole: "id"
            currentIndex: popup.form.pages.findIndex(page => page.id === popup.currentPage)
            onActivated: {
                popup.currentPage = String(currentValue)
                settingsScroll.contentItem.contentY = 0
            }
        }
        ScrollView {
            id: settingsScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: settingsView.implicitHeight
            contentWidth: availableWidth
            SettingsFormView {
                id: settingsView
                width: parent.width
                form: popup.form
                page: popup.currentPage
            }
        }
        Label {
            Layout.fillWidth: true
            visible: popup.error.length > 0
            text: popup.error
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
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
