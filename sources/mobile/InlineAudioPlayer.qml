// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtMultimedia

ColumnLayout {
    id: root
    objectName: "inlineAudioPlayer"
    required property var file
    property var service: null
    property string uploadLabel: ""
    property var session: null
    property bool localSelected: false
    readonly property bool selected: session ? session.activePlayer === root : localSelected
    readonly property string fileId: String(file.id || "")
    readonly property bool voiceMessage: /^voice-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\.(m4a|mp3|ogg)$/i.test(String(file.name || ""))
    readonly property bool playable: !!service && fileId.length > 0
    property real cachedDuration: 0
    property real resumePosition: 0
    function requestDuration() {
        if (service && fileId.length)
            service.requestMediaMetadata(fileId)
    }
    function rebindDuration() {
        cachedDuration = 0
        requestDuration()
    }
    Connections {
        target: root.service
        function onMediaMetadataChanged(id, fields) {
            if (id === root.fileId && fields.durationMs > 0)
                root.cachedDuration = fields.durationMs
        }
        function onAccountDataCleared() { root.deactivate(); root.cachedDuration = 0; root.resumePosition = 0 }
        function onSessionChanged() {
            if (root.cachedDuration <= 0)
                root.requestDuration()
        }
    }
    signal saveRequested()
    spacing: 0

    function deactivate() {
        if (session && session.activePlayer === root)
            session.activePlayer = null
        localSelected = false
    }
    function requestPlay() {
        if (!playable)
            return
        if (selected) {
            if (playerLoader.item)
                playerLoader.item.transfer.retry()
        } else if (session) {
            session.activePlayer = root
        } else {
            localSelected = true
        }
    }
    onFileIdChanged: { deactivate(); resumePosition = 0; rebindDuration() }
    onServiceChanged: { deactivate(); resumePosition = 0; rebindDuration() }
    Component.onCompleted: requestDuration()
    onVisibleChanged: if (!visible) deactivate()
    Component.onDestruction: deactivate()

    Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        visible: !root.voiceMessage
        text: String(root.file.name || qsTr("Audio"))
        textFormat: Text.PlainText
        elide: Text.ElideMiddle
        color: MobileTheme.primaryText
    }
    RowLayout {
        Layout.fillWidth: true
        MediaTransportControls {
            Layout.fillWidth: true
            compact: true
            knownDuration: root.cachedDuration
            knownPosition: root.resumePosition
            playback: playerLoader.item ? playerLoader.item.playback : null
            loading: root.selected && (!playerLoader.item
                || (!playerLoader.item.transfer.error.length
                    && !String(playerLoader.item.transfer.source).length))
            requestable: root.playable
            saveAvailable: root.playable
            onPlayRequested: root.requestPlay()
            onSaveRequested: root.saveRequested()
        }
        Label {
            visible: text.length > 0
            text: root.uploadLabel
            Layout.maximumWidth: root.width / 3
            elide: Text.ElideRight
            color: MobileTheme.secondaryText
            font.pixelSize: 12
        }
    }
    Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        visible: text.length > 0
        color: MobileTheme.secondaryText
        text: playerLoader.item ? (playerLoader.item.transfer.error
            || playerLoader.item.playback.errorString) : ""
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }
    Loader {
        id: playerLoader
        // The virtual list may contain many voice messages. Only an explicit
        // play request creates a decoder or starts a private file transfer.
        active: root.selected && root.playable
        visible: false
        sourceComponent: QtObject {
            property MobileFileSource transfer: MobileFileSource {
                objectName: "inlineAudioSource"
                service: root.service
                fileId: root.fileId
                fileName: String(root.file.name || "")
                fileSize: root.file.size !== undefined ? root.file.size : -1
            }
            property MediaPlayer playback: MediaPlayer {
                id: decoder
                property real resumeAt: root.resumePosition
                source: transfer.source
                autoPlay: root.selected
                onSeekableChanged: {
                    if (seekable && resumeAt > 0) {
                        position = resumeAt
                        resumeAt = 0
                    }
                }
                onPositionChanged: {
                    if (root.selected && resumeAt <= 0 && String(source).length)
                        root.resumePosition = position
                }
                onMediaStatusChanged: {
                    if (mediaStatus === MediaPlayer.EndOfMedia)
                        root.resumePosition = 0
                }
                onDurationChanged: transfer.updateMetadata(source, { durationMs: duration })
                audioOutput: AudioOutput {}
                Component.onDestruction: stop()
            }
        }
    }
}
