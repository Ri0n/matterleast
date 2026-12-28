// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    required property var updater
    property BackLayer backLayer: BackLayer { surface: popup }
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.max(0, Math.min(380, parent.width - 24))
    height: Math.max(0, Math.min(parent.height - 32, body.implicitHeight + 32))
    modal: true
    focus: true
    padding: 16
    background: Rectangle {
        radius: 14
        color: MobileTheme.surface
        border.color: MobileTheme.divider
    }
    contentItem: ScrollView {
        id: scroll
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            id: body
            width: scroll.availableWidth
            spacing: 6
            Label {
                text: qsTr("Updates") + " · " + Qt.application.version
                color: MobileTheme.primaryText
                font.bold: true
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: popup.updater ? popup.updater.status : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: MobileTheme.primaryText
            }
            component Option: Switch {
                Layout.fillWidth: true
                enabled: !!popup.updater && !popup.updater.busy
                contentItem: Label {
                    text: parent.text
                    leftPadding: parent.indicator.width + 10
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    color: MobileTheme.primaryText
                }
            }
            Option {
                text: qsTr("Check automatically")
                checked: !!popup.updater && popup.updater.automatic
                onToggled: popup.updater.automatic = checked
            }
            Option {
                text: qsTr("Auto-download on unmetered Wi-Fi")
                visible: !!popup.updater && popup.updater.automatic
                checked: !!popup.updater && popup.updater.wifi
                onToggled: popup.updater.wifi = checked
            }
            Option {
                text: qsTr("Use nightly builds")
                checked: !!popup.updater && popup.updater.nightly
                onToggled: popup.updater.nightly = checked
            }
            Button {
                Layout.fillWidth: true
                enabled: !!popup.updater && !popup.updater.busy
                text: popup.updater && popup.updater.ready ? qsTr("Install")
                    : popup.updater && popup.updater.available ? qsTr("Download")
                    : qsTr("Check for updates")
                onClicked: {
                    if (popup.updater.ready) popup.updater.install()
                    else if (popup.updater.available) popup.updater.download()
                    else popup.updater.checkNow()
                }
            }
            Button {
                Layout.fillWidth: true
                visible: !!popup.updater && popup.updater.available && !popup.updater.busy
                text: qsTr("Skip this version")
                onClicked: { popup.updater.skip(); popup.close() }
            }
            Button {
                Layout.fillWidth: true
                text: qsTr("Close")
                onClicked: popup.close()
            }
        }
    }
}
