// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: popup
    required property var calls
    required property var controller
    popupType: Popup.Item
    anchors.centerIn: parent
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    padding: 12
    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose
    property BackLayer backLayer: BackLayer { surface: popup }
    background: Rectangle { color: MobileTheme.windowBackground }
    property int elapsed: 0
    function updateElapsed() {
        elapsed = calls ? calls.elapsedSeconds() : 0
    }
    function duration() {
        const h = Math.floor(elapsed / 3600)
        const m = Math.floor(elapsed / 60) % 60
        const s = elapsed % 60
        return (h ? h + ":" : "") + String(m).padStart(2, "0") + ":" + String(s).padStart(2, "0")
    }
    onOpened: updateElapsed()
    Timer {
        interval: 1000
        repeat: true
        running: popup.visible && !!popup.calls && popup.calls.active
        onTriggered: popup.updateElapsed()
    }
    Connections {
        target: popup.calls
        function onShowRequested() { popup.open() }
        function onChanged() {
            popup.updateElapsed()
            if (!popup.calls.incoming && !popup.calls.active && !popup.calls.pending && !popup.calls.error.length)
                popup.close()
        }
    }
    contentItem: ColumnLayout {
        spacing: 14
        RowLayout {
            Layout.fillWidth: true
            ToolButton {
                icon.source: Qt.resolvedUrl("icons/down.svg")
                icon.width: 24
                icon.height: 24
                Accessible.name: qsTr("Minimize call")
                onClicked: popup.close()
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                Label {
                    Layout.fillWidth: true
                    text: popup.calls && popup.calls.title.length ? popup.calls.title : qsTr("Audio call")
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }
                Label {
                    Layout.fillWidth: true
                    text: !popup.calls ? "" : popup.calls.connected
                        ? popup.duration() + " · " + qsTr("%n participant(s)", "", popup.calls.count)
                        : popup.calls.status
                    color: MobileTheme.secondaryText
                    horizontalAlignment: Text.AlignHCenter
                }
            }
            Item { Layout.preferredWidth: 40 }
        }
        Label {
            Layout.fillWidth: true
            visible: !!popup.calls && popup.calls.error.length > 0
            text: popup.calls ? popup.calls.error : ""
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: "#ef9a9a"
        }
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !!popup.calls && popup.calls.incoming
            Label {
                anchors.centerIn: parent
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: qsTr("Accept to join the audio call")
                color: MobileTheme.secondaryText
            }
        }
        GridView {
            id: participants
            visible: !popup.calls || !popup.calls.incoming
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: popup.calls
            cellWidth: width / Math.min(2, Math.max(1, count))
            cellHeight: Math.min(220, Math.max(142, height / Math.max(1, Math.ceil(count / 2))))
            delegate: Item {
                required property string userId
                required property string displayName
                required property bool microphoneMuted
                required property bool speaking
                required property var videoFrame
                width: participants.cellWidth
                height: participants.cellHeight
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 4
                    radius: 14
                    color: MobileTheme.surface
                    border.width: speaking ? 2 : 0
                    border.color: "#75d6a4"
                    MobileCallVideo {
                        id: video
                        anchors.fill: parent
                        anchors.margins: 4
                        frame: videoFrame
                        visible: ready
                    }
                    Label {
                        visible: video.ready
                        anchors.bottom: parent.bottom
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: parent.width - 16
                        text: displayName
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        color: "white"
                        background: Rectangle { color: "#99000000"; radius: 4 }
                    }
                    Column {
                        visible: !video.ready
                        anchors.centerIn: parent
                        width: parent.width - 16
                        spacing: 10
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 72
                            height: 72
                            radius: width / 2
                            color: MobileTheme.avatarPlaceholder
                            Label {
                                anchors.centerIn: parent
                                text: displayName.slice(0, 2).toUpperCase()
                                font.pixelSize: 24
                            }
                            Image {
                                anchors.fill: parent
                                sourceSize: Qt.size(72, 72)
                                fillMode: Image.PreserveAspectFit
                                source: popup.calls && userId
                                    ? popup.controller.accountAvatarSource(popup.calls.accountId, userId, 0) : ""
                                visible: status === Image.Ready
                            }
                        }
                        Label {
                            width: parent.width
                            text: displayName
                            font.bold: true
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                        }
                        Label {
                            width: parent.width
                            text: speaking ? qsTr("Speaking") : microphoneMuted ? qsTr("Muted") : ""
                            color: speaking ? "#75d6a4" : MobileTheme.secondaryText
                            horizontalAlignment: Text.AlignHCenter
                        }
                    }
                }
            }
            ScrollBar.vertical: ScrollBar {}
        }
        Button {
            Layout.alignment: Qt.AlignHCenter
            visible: !!popup.calls && popup.calls.cameraEnabled
            enabled: visible && !popup.calls.cameraBusy
            text: qsTr("Switch camera")
            onClicked: popup.calls.switchCamera()
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 8
            ColumnLayout {
                visible: !!popup.calls && popup.calls.incoming
                spacing: 6
                ToolButton {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 62
                    implicitHeight: 62
                    enabled: !!popup.calls && !popup.calls.pending
                    icon.source: "qrc:/sidebar-icons/call-start.svg"
                    icon.width: 28
                    icon.height: 28
                    icon.color: "white"
                    background: Rectangle { radius: width / 2; color: "#24995d" }
                    onClicked: popup.calls.answerIncoming(true)
                }
                Label { Layout.alignment: Qt.AlignHCenter; text: qsTr("Accept") }
            }
            ColumnLayout {
                visible: !!popup.calls && popup.calls.active && !popup.calls.incoming
                spacing: 6
                ToolButton {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 62
                    implicitHeight: 62
                    enabled: !!popup.calls && popup.calls.connected
                    icon.source: "qrc:/sidebar-icons/voice-microphone.svg"
                    icon.width: 28
                    icon.height: 28
                    icon.color: MobileTheme.primaryText
                    background: Rectangle {
                        radius: width / 2
                        color: popup.calls && popup.calls.muted ? MobileTheme.accent : MobileTheme.surface
                    }
                    onClicked: popup.calls.toggleMute()
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: popup.calls && popup.calls.muted ? qsTr("Unmute") : qsTr("Mute")
                }
            }
            ColumnLayout {
                visible: !!popup.calls && popup.calls.active && !popup.calls.incoming && popup.calls.cameraAvailable
                spacing: 6
                ToolButton {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 52
                    implicitHeight: 52
                    enabled: !!popup.calls && popup.calls.connected && !popup.calls.cameraBusy
                    text: qsTr("Video")
                    background: Rectangle { radius: width / 2; color: popup.calls && popup.calls.cameraEnabled
                        ? MobileTheme.accent : MobileTheme.surface }
                    onClicked: popup.calls.toggleCamera()
                }
                Label { Layout.alignment: Qt.AlignHCenter; text: qsTr("Camera") }
            }
            ColumnLayout {
                visible: !!popup.calls && popup.calls.active && !popup.calls.incoming
                spacing: 6
                ToolButton {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 62
                    implicitHeight: 62
                    enabled: !!popup.calls && popup.calls.connected
                    text: qsTr("Audio")
                    background: Rectangle { radius: width / 2; color: MobileTheme.surface }
                    onClicked: popup.calls.showAudioRoutes()
                }
                Label { Layout.alignment: Qt.AlignHCenter; text: qsTr("Output") }
            }
            ColumnLayout {
                spacing: 6
                ToolButton {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 62
                    implicitHeight: 62
                    icon.source: "qrc:/sidebar-icons/call-end.svg"
                    icon.width: 28
                    icon.height: 28
                    icon.color: "white"
                    background: Rectangle { radius: width / 2; color: "#cf464a" }
                    onClicked: {
                        if (popup.calls) popup.calls.leave()
                        popup.close()
                    }
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: popup.calls && popup.calls.incoming ? qsTr("Decline")
                        : popup.calls && popup.calls.active ? qsTr("Leave") : qsTr("Close")
                }
            }
        }
    }
}
