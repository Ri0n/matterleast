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
    property bool saveAvailable: false
    property real knownDuration: 0
    property bool cached: false
    property real downloadProgress: 0
    readonly property real duration: playback && playback.duration > 0 ? playback.duration : knownDuration
    signal playRequested()
    signal saveRequested()
    readonly property color foreground: compact ? MobileTheme.primaryText : "white"
    readonly property color trackColor: compact
        ? Qt.rgba(0.84, 0.92, 0.97, cached ? 0.48 : 0.26) : "#626262"
    readonly property color progressColor: compact ? "#b4edff" : "#ffffff"

    component TransportButton: ToolButton {
        id: action
        icon.width: 22
        icon.height: 22
        icon.color: transport.foreground
        focusPolicy: Qt.NoFocus
        background: Rectangle {
            radius: width / 2
            color: action.down ? Qt.rgba(1, 1, 1, 0.15) : "transparent"
        }
    }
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
        TransportButton {
            objectName: "mediaPlayButton"
            Layout.preferredWidth: transport.compact ? 40 : 48
            Layout.preferredHeight: 48
            enabled: !transport.loading && (transport.requestable
                || (transport.playback !== null && String(transport.playback.source).length > 0))
            icon.source: Qt.resolvedUrl(transport.playing ? "icons/media-pause.svg" : "icons/media-play.svg")
            Accessible.name: transport.playing ? qsTr("Pause") : qsTr("Play")
            Accessible.description: transport.cached ? qsTr("Available offline") : ""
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
            id: seek
            objectName: "mediaSeekSlider"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 48
            from: 0
            to: Math.max(1, transport.duration)
            value: transport.playback ? transport.playback.position : 0
            enabled: !!transport.playback && transport.playback.seekable
            onMoved: if (transport.playback) transport.playback.position = value
            background: Rectangle {
                x: seek.leftPadding
                y: seek.topPadding + (seek.availableHeight - height) / 2
                width: seek.availableWidth
                height: 4
                radius: 2
                color: transport.trackColor
                Rectangle {
                    width: parent.width * seek.visualPosition
                    height: parent.height
                    radius: parent.radius
                    color: transport.progressColor
                }
            }
            handle: Rectangle {
                x: seek.leftPadding + seek.visualPosition * Math.max(0, seek.availableWidth - width)
                y: seek.topPadding + (seek.availableHeight - height) / 2
                width: seek.pressed ? 14 : 10
                height: width
                radius: width / 2
                visible: seek.enabled
                color: transport.progressColor
            }
        }
        Label {
            text: transport.loading && transport.downloadProgress > 0
                ? Math.floor(transport.downloadProgress * 100) + "%"
                : transport.duration > 0
                ? transport.formatTime(transport.playback ? transport.playback.position : 0)
                    + " / " + transport.formatTime(transport.duration)
                : "–:––"
            color: transport.foreground
            font.pixelSize: transport.compact ? 12 : 14
        }
        TransportButton {
            objectName: "mediaSaveButton"
            visible: transport.saveAvailable
            Layout.preferredWidth: 40
            Layout.preferredHeight: 48
            icon.source: Qt.resolvedUrl("icons/media-download.svg")
            Accessible.name: qsTr("Save attachment")
            onClicked: transport.saveRequested()
        }
    }
}
