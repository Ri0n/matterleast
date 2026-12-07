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
    onVisibleChanged: {
        if (popup.calls) popup.calls.setPresentationVisible(visible)
    }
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
        Flickable {
            id: participants
            visible: !popup.calls || !popup.calls.incoming
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            readonly property int participantCount: popup.calls ? popup.calls.count : 0
            readonly property bool hasFocusTile: !!popup.calls && popup.calls.featuredSessionId.length > 0
            readonly property bool pair: participantCount === 2 && hasFocusTile
            readonly property int columns: width >= 700 ? 3 : 2
            readonly property real featuredHeight: pair ? height : Math.max(180, height * 0.62)
            readonly property real cellWidth: width / Math.min(columns, Math.max(1, participantCount - (hasFocusTile ? 1 : 0)))
            readonly property real cellHeight: participantCount === 1 ? height : Math.min(220, Math.max(132, cellWidth * 0.9))
            contentWidth: width
            contentHeight: pair ? height : Math.max(height, (hasFocusTile ? featuredHeight : 0)
                + Math.ceil(Math.max(0, participantCount - (hasFocusTile ? 1 : 0)) / columns) * cellHeight)
            interactive: contentHeight > height
            Repeater {
                model: popup.calls
                delegate: Item {
                    id: tile
                    required property string sessionId
                    required property bool localParticipant
                    required property bool screenSharing
                    required property int tileIndex
                    required property string userId
                    required property string displayName
                    required property bool microphoneMuted
                    required property bool speaking
                    required property var videoFrame
                    readonly property bool featured: participants.hasFocusTile && sessionId === popup.calls.featuredSessionId
                    readonly property bool pictureInPicture: participants.pair && !featured
                    readonly property int gridIndex: tileIndex - (participants.hasFocusTile ? 1 : 0)
                    width: featured ? participants.width : pictureInPicture
                        ? Math.min(144, participants.width * 0.32) : participants.cellWidth
                    height: featured ? participants.featuredHeight : pictureInPicture
                        ? Math.min(116, participants.height * 0.30) : participants.cellHeight
                    x: featured ? 0 : pictureInPicture ? participants.width - width - 8
                        : (gridIndex % participants.columns) * participants.cellWidth
                    y: featured ? 0 : pictureInPicture ? 8
                        : (participants.hasFocusTile ? participants.featuredHeight : 0)
                            + Math.floor(gridIndex / participants.columns) * participants.cellHeight
                    z: pictureInPicture ? 1 : 0
                    visible: y + height > participants.contentY
                        && y < participants.contentY + participants.height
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
                        ToolButton {
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: 3
                            width: 36
                            height: 36
                            visible: localParticipant && !!popup.calls && popup.calls.cameraEnabled
                            enabled: visible && !popup.calls.cameraBusy
                            icon.source: "qrc:/sidebar-icons/refresh.svg"
                            icon.width: 18
                            icon.height: 18
                            icon.color: "white"
                            Accessible.name: qsTr("Switch camera")
                            background: Rectangle { radius: width / 2; color: "#99000000" }
                            onClicked: popup.calls.switchCamera()
                            z: 3
                        }
                        Label {
                            visible: video.ready
                            anchors.bottom: parent.bottom
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.width - 16
                            text: localParticipant ? qsTr("You") : displayName
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            color: "white"
                            background: Rectangle { color: "#99000000"; radius: 4 }
                        }
                        Label {
                            visible: screenSharing
                            anchors.top: parent.top
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.width - 12
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: qsTr("Sharing screen (screen video not yet supported)")
                            color: "white"
                            background: Rectangle { color: "#aa000000"; radius: 4 }
                            z: 2
                        }
                        Column {
                            visible: !video.ready
                            anchors.centerIn: parent
                            width: parent.width - 16
                            spacing: 10
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: pictureInPicture ? 32 : 72
                                height: width
                                radius: width / 2
                                color: MobileTheme.avatarPlaceholder
                                Label {
                                    anchors.centerIn: parent
                                    text: displayName.slice(0, 2).toUpperCase()
                                    font.pixelSize: pictureInPicture ? 14 : 24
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
                                text: localParticipant ? qsTr("You") : displayName
                                font.bold: true
                                horizontalAlignment: Text.AlignHCenter
                                elide: Text.ElideRight
                            }
                            Label {
                                width: parent.width
                                visible: !pictureInPicture
                                text: speaking ? qsTr("Speaking") : microphoneMuted ? qsTr("Muted") : ""
                                color: speaking ? "#75d6a4" : MobileTheme.secondaryText
                                horizontalAlignment: Text.AlignHCenter
                            }
                        }
                    }
                }
            }
            ScrollBar.vertical: ScrollBar {}
        }
        RowLayout {
            id: controls
            Layout.fillWidth: true
            Layout.maximumWidth: popup.calls && popup.calls.incoming ? 340 : 480
            Layout.alignment: Qt.AlignHCenter
            spacing: 4
            readonly property real buttonSize: Math.min(62, Math.max(44, (width - 16) / 4))
            CallControl {
                diameter: controls.buttonSize
                visible: !!popup.calls && popup.calls.incoming
                objectName: "acceptCallControl"
                caption: qsTr("Accept")
                glyph: "qrc:/sidebar-icons/call-start.svg"
                tint: "white"
                fill: "#24995d"
                enabled: !!popup.calls && !popup.calls.pending
                onActivated: popup.calls.answerIncoming(true)
            }
            CallControl {
                diameter: controls.buttonSize
                visible: !!popup.calls && popup.calls.active && !popup.calls.incoming
                objectName: "muteCallControl"
                caption: popup.calls && popup.calls.muted ? qsTr("Unmute") : qsTr("Mute")
                glyph: "qrc:/sidebar-icons/voice-microphone.svg"
                fill: popup.calls && popup.calls.muted ? MobileTheme.accent : MobileTheme.surface
                enabled: !!popup.calls && popup.calls.connected
                onActivated: popup.calls.toggleMute()
            }
            CallControl {
                diameter: controls.buttonSize
                visible: !!popup.calls && popup.calls.active && !popup.calls.incoming
                objectName: "cameraCallControl"
                caption: qsTr("Camera")
                glyph: Qt.resolvedUrl("icons/call-video.svg")
                fill: popup.calls && popup.calls.cameraEnabled ? MobileTheme.accent : MobileTheme.surface
                enabled: !!popup.calls && popup.calls.connected && popup.calls.cameraAvailable && !popup.calls.cameraBusy
                onActivated: popup.calls.toggleCamera()
            }
            CallControl {
                diameter: controls.buttonSize
                visible: !!popup.calls && popup.calls.active && !popup.calls.incoming
                objectName: "audioRouteCallControl"
                caption: qsTr("Output")
                glyph: Qt.resolvedUrl("icons/call-audio.svg")
                enabled: !!popup.calls && popup.calls.connected
                onActivated: popup.calls.showAudioRoutes()
            }
            CallControl {
                diameter: controls.buttonSize
                objectName: "endCallControl"
                caption: popup.calls && popup.calls.incoming ? qsTr("Decline")
                    : popup.calls && popup.calls.active ? qsTr("Leave") : qsTr("Close")
                glyph: "qrc:/sidebar-icons/call-end.svg"
                tint: "white"
                fill: "#cf464a"
                onActivated: {
                    if (popup.calls) popup.calls.leave()
                    popup.close()
                }
            }
        }
    }
    component CallControl: ColumnLayout {
        id: control
        required property real diameter
        property string caption
        property url glyph
        property color tint: MobileTheme.primaryText
        property color fill: MobileTheme.surface
        signal activated()
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.minimumWidth: 0
        spacing: 6
        ToolButton {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: control.diameter
            Layout.preferredHeight: control.diameter
            Layout.minimumWidth: control.diameter
            Layout.minimumHeight: control.diameter
            icon.source: control.glyph
            icon.width: 28
            icon.height: 28
            icon.color: control.tint
            Accessible.name: control.caption
            background: Rectangle { radius: width / 2; color: control.fill }
            onClicked: control.activated()
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: control.caption
        }
    }
}
