// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Row {
    id: controls
    required property var calls
    signal closeRequested()
    spacing: 0
    readonly property bool finished: !!calls && calls.finished === true
    readonly property bool screenControl: !!calls && (calls.screenAvailable === true
        || calls.screenPending === true || calls.screenActive === true)
    readonly property int slotCount: calls && calls.incoming ? 2
        : calls && calls.active && !finished ? (screenControl ? 5 : 4) : 1
    readonly property real slotWidth: width / slotCount
    readonly property real buttonSize: Math.max(0, Math.min(62, slotWidth - 12))
    CallControl {
        width: controls.slotWidth
        diameter: controls.buttonSize
        visible: !!controls.calls && controls.calls.incoming
        buttonName: "acceptCallControl"
        caption: qsTr("Accept")
        glyph: "qrc:/sidebar-icons/call-start.svg"
        tint: "white"
        fill: "#24995d"
        enabled: !!controls.calls && !controls.calls.pending
        onActivated: controls.calls.answerIncoming(true)
    }
    CallControl {
        width: controls.slotWidth
        diameter: controls.buttonSize
        visible: !!controls.calls && controls.calls.active && !controls.calls.incoming && !controls.finished
        buttonName: "muteCallControl"
        caption: controls.calls && controls.calls.muted ? qsTr("Unmute") : qsTr("Mute")
        glyph: "qrc:/sidebar-icons/voice-microphone.svg"
        tint: controls.calls && controls.calls.muted ? MobileTheme.accentText : MobileTheme.primaryText
        fill: controls.calls && controls.calls.muted ? MobileTheme.accent : MobileTheme.surface
        enabled: !!controls.calls && controls.calls.connected
        onActivated: controls.calls.toggleMute()
    }
    CallControl {
        width: controls.slotWidth
        diameter: controls.buttonSize
        visible: !!controls.calls && controls.calls.active && !controls.calls.incoming && !controls.finished
        buttonName: "cameraCallControl"
        caption: qsTr("Camera")
        glyph: Qt.resolvedUrl("icons/call-video.svg")
        tint: controls.calls && controls.calls.cameraEnabled ? MobileTheme.accentText : MobileTheme.primaryText
        fill: controls.calls && controls.calls.cameraEnabled ? MobileTheme.accent : MobileTheme.surface
        enabled: !!controls.calls && controls.calls.connected && controls.calls.cameraAvailable && !controls.calls.cameraBusy
        onActivated: controls.calls.toggleCamera()
    }
    CallControl {
        width: controls.slotWidth
        diameter: controls.buttonSize
        visible: !!controls.calls && controls.calls.active && !controls.calls.incoming && !controls.finished
        buttonName: "audioRouteCallControl"
        caption: qsTr("Output")
        glyph: Qt.resolvedUrl("icons/call-audio.svg")
        enabled: !!controls.calls && controls.calls.connected
        onActivated: controls.calls.showAudioRoutes()
    }
    CallControl {
        width: controls.slotWidth
        diameter: controls.buttonSize
        visible: !!controls.calls && controls.calls.active && !controls.calls.incoming
            && !controls.finished && controls.screenControl
        buttonName: "screenCallControl"
        caption: controls.calls && controls.calls.screenActive ? qsTr("Stop sharing")
            : controls.calls && controls.calls.screenPending ? qsTr("Cancel") : qsTr("Screen")
        glyph: Qt.resolvedUrl("icons/call-screen.svg")
        tint: controls.calls && (controls.calls.screenActive || controls.calls.screenPending)
            ? MobileTheme.accentText : MobileTheme.primaryText
        fill: controls.calls && (controls.calls.screenActive || controls.calls.screenPending)
            ? MobileTheme.accent : MobileTheme.surface
        enabled: !!controls.calls && controls.calls.connected && controls.screenControl
        onActivated: controls.calls.toggleScreen()
    }
    CallControl {
        width: controls.slotWidth
        diameter: controls.buttonSize
        buttonName: "endCallControl"
        caption: controls.calls && controls.calls.incoming ? qsTr("Decline")
            : controls.calls && controls.calls.active && !controls.finished ? qsTr("Leave") : qsTr("Close")
        glyph: "qrc:/sidebar-icons/call-end.svg"
        tint: "white"
        fill: "#cf464a"
        onActivated: {
            if (controls.calls) controls.calls.leave()
            controls.closeRequested()
        }
    }
    component CallControl: Item {
        id: control
        required property real diameter
        required property string buttonName
        property string caption
        property url glyph
        property color tint: MobileTheme.primaryText
        property color fill: MobileTheme.surface
        signal activated()
        height: implicitHeight
        implicitHeight: diameter + 6 + captionLabel.implicitHeight

        ToolButton {
            id: button
            objectName: control.buttonName
            anchors.top: parent.top
            anchors.horizontalCenter: parent.horizontalCenter
            width: control.diameter
            height: control.diameter
            topInset: 0
            bottomInset: 0
            leftInset: 0
            rightInset: 0
            icon.source: control.glyph
            icon.width: 28
            icon.height: 28
            icon.color: control.tint
            Accessible.name: control.caption
            background: Rectangle {
                anchors.fill: parent
                radius: width / 2
                color: control.fill
            }
            onClicked: control.activated()
        }
        Label {
            id: captionLabel
            anchors.top: button.bottom
            anchors.topMargin: 6
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: control.caption
        }
    }
}
