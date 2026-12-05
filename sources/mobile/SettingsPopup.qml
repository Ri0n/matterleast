// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    objectName: "applicationSettingsPopup"
    required property var controller
    readonly property var options: controller.applicationSettings()
    property BackLayer backLayer: BackLayer { surface: popup }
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
    component Heading: Label {
        Layout.fillWidth: true
        font.bold: true
        color: MobileTheme.senderText
        wrapMode: Text.WordWrap
    }
    component NumericOption: ColumnLayout {
        id: field
        required property var option
        required property string label
        required property int minimum
        required property int maximum
        property var lowerLimitOption: null
        Layout.fillWidth: true
        spacing: 2
        Label {
            Layout.fillWidth: true
            text: field.label
            wrapMode: Text.WordWrap
        }
        SpinBox {
            Layout.fillWidth: true
            from: field.minimum
            to: field.maximum
            value: field.option ? Number(field.option.value) : from
            editable: true
            onValueModified: {
                if (field.lowerLimitOption && Number(field.lowerLimitOption.value) > value)
                    field.lowerLimitOption.value = value
                field.option.value = value
            }
        }
    }
    contentItem: ScrollView {
        contentWidth: availableWidth
        ColumnLayout {
            id: content
            width: popup.availableWidth
            spacing: 10
            Heading { text: qsTr("Settings") }
            Label {
                Layout.fillWidth: true
                text: qsTr("Changes are saved immediately for all accounts.")
                wrapMode: Text.WordWrap
            }
            Switch {
                objectName: "forwardPermalinkSetting"
                Layout.fillWidth: true
                text: qsTr("Forward with permalink")
                checked: !!popup.options.forwardPermalink.value
                onToggled: popup.options.forwardPermalink.value = checked
            }
            Heading { text: qsTr("Notifications") }
            Label {
                Layout.fillWidth: true
                text: qsTr("New messages in channels (in-app notifications)")
                wrapMode: Text.WordWrap
            }
            BackComboBox {
                Layout.fillWidth: true
                model: [qsTr("Mentions only"), qsTr("Mentions or favorites"), qsTr("All unmuted channels")]
                currentIndex: Number(popup.options.notificationMode.value)
                onActivated: popup.options.notificationMode.value = currentIndex
            }
            Heading { text: qsTr("Network fallback") }
            Label {
                Layout.fillWidth: true
                text: qsTr("Used only while real-time WebSocket delivery is unavailable.")
                wrapMode: Text.WordWrap
            }
            NumericOption { option: popup.options.fallbackPosts; label: qsTr("Open conversations (s)"); minimum: 1; maximum: 86400 }
            NumericOption { option: popup.options.fallbackActivity; label: qsTr("Other channels (s)"); minimum: 1; maximum: 86400 }
            Heading { text: qsTr("Attachment cache") }
            NumericOption { option: popup.options.attachmentCache; label: qsTr("Disk limit (MB)"); minimum: 16; maximum: 102400 }
            Heading { text: qsTr("Post cache on disk") }
            NumericOption { option: popup.options.diskIdle; label: qsTr("Channel idle horizon (h)"); minimum: 1; maximum: 720 }
            NumericOption { option: popup.options.diskMB; label: qsTr("Compressed payload limit (MB)"); minimum: 64; maximum: 102400 }
            NumericOption { option: popup.options.diskPosts; label: qsTr("Maximum posts"); minimum: 100; maximum: 1000000 }
            NumericOption { option: popup.options.diskReplies; label: qsTr("Maximum replies per thread"); minimum: 10; maximum: 100000 }
            NumericOption { option: popup.options.diskMaintenance; label: qsTr("Maintenance interval (min)"); minimum: 1; maximum: 1440 }
            Heading { text: qsTr("Post cache in memory") }
            NumericOption { option: popup.options.memoryIdle; label: qsTr("Channel idle horizon (min)"); minimum: 1; maximum: 1440 }
            NumericOption {
                option: popup.options.memoryHard
                lowerLimitOption: popup.options.memoryTarget
                label: qsTr("Hard limit (MB)")
                minimum: 64
                maximum: 32768
            }
            NumericOption {
                option: popup.options.memoryTarget
                label: qsTr("Trim target (MB)")
                minimum: 32
                maximum: Math.max(32, Number(popup.options.memoryHard.value))
            }
            NumericOption { option: popup.options.memoryTTL; label: qsTr("Cold post idle TTL (min)"); minimum: 1; maximum: 1440 }
            NumericOption { option: popup.options.memorySweep; label: qsTr("Sweep interval (s)"); minimum: 5; maximum: 3600 }
            Button {
                Layout.fillWidth: true
                text: qsTr("Done")
                onClicked: popup.close()
            }
        }
    }
}
