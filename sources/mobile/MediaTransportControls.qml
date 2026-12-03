// Adapted from AnyKeep's MediaTransportControls.qml:
// one playback button, seek slider, time label, and 48px touch targets.
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtMultimedia

Rectangle {
    id: transport
    required property MediaPlayer playback
    property bool loading: false
    implicitHeight: controls.implicitHeight + 12
    color: "#dd202020"
    function formatTime(ms) {
        const seconds = Math.max(0, Math.floor(ms / 1000))
        return Math.floor(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + seconds % 60
    }
    RowLayout {
        id: controls
        anchors.fill: parent
        anchors.margins: 6
        spacing: 4
        ToolButton {
            Layout.preferredWidth: 48
            Layout.preferredHeight: 48
            enabled: !transport.loading && String(transport.playback.source).length > 0
            text: transport.playback.playbackState === MediaPlayer.PlayingState ? "Ⅱ" : "▶"
            Accessible.name: transport.playback.playbackState === MediaPlayer.PlayingState ? qsTr("Pause") : qsTr("Play")
            onClicked: {
                if (transport.playback.playbackState === MediaPlayer.PlayingState)
                    transport.playback.pause()
                else
                    transport.playback.play()
            }
        }
        Slider {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 48
            from: 0
            to: Math.max(1, transport.playback.duration)
            value: transport.playback.position
            enabled: transport.playback.seekable
            onMoved: transport.playback.position = value
        }
        Label {
            text: transport.formatTime(transport.playback.position) + " / "
                  + transport.formatTime(transport.playback.duration)
            color: "white"
        }
    }
}
