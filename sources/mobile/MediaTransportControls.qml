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
    property bool requestable: false
    property bool compact: false
    signal playRequested()
    readonly property bool playing: playback !== null
        && playback.playbackState === MediaPlayer.PlayingState
    implicitHeight: controls.implicitHeight + (compact ? 0 : 12)
    color: compact ? "transparent" : "#dd202020"
    function formatTime(ms) {
        const seconds = Math.max(0, Math.floor(ms / 1000))
        return Math.floor(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + seconds % 60
    }
    RowLayout {
        id: controls
        anchors.fill: parent
        anchors.margins: transport.compact ? 0 : 6
        spacing: 4
        ToolButton {
            Layout.preferredWidth: 48
            Layout.preferredHeight: 48
            enabled: !transport.loading && (transport.requestable
                || (transport.playback !== null && String(transport.playback.source).length > 0))
            text: transport.playing ? "Ⅱ" : "▶"
            Accessible.name: transport.playing ? qsTr("Pause") : qsTr("Play")
            onClicked: {
                if (!transport.playback || !String(transport.playback.source).length)
                    transport.playRequested()
                else if (transport.playing)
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
            to: Math.max(1, transport.playback ? transport.playback.duration : 0)
            value: transport.playback ? transport.playback.position : 0
            enabled: !!transport.playback && transport.playback.seekable
            onMoved: if (transport.playback) transport.playback.position = value
        }
        Label {
            text: transport.formatTime(transport.playback ? transport.playback.position : 0) + " / "
                  + transport.formatTime(transport.playback ? transport.playback.duration : 0)
            color: transport.compact ? MobileTheme.primaryText : "white"
        }
    }
}
