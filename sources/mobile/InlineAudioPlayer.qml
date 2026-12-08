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
    property var session: null
    property bool localSelected: false
    readonly property bool selected: session ? session.activePlayer === root : localSelected
    readonly property string fileId: String(file.id || "")
    readonly property bool voiceMessage: /^voice-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\.(m4a|mp3|ogg)$/i.test(String(file.name || ""))
    readonly property bool playable: !!service && fileId.length > 0
    property int durationRevision: 0
    property int availabilityRevision: 0
    readonly property bool cached: {
        const revision = availabilityRevision
        return service && fileId.length ? service.mediaCached(fileId, String(file.name || ""),
            file.size !== undefined ? file.size : -1) : false
    }
    readonly property real cachedDuration: {
        const revision = durationRevision
        return service && fileId.length ? service.mediaDuration(fileId) : 0
    }
    Connections {
        target: root.service
        function onMediaDurationChanged(id) {
            if (id === root.fileId)
                ++root.durationRevision
        }
        function onMediaAvailabilityChanged(id) {
            if (!id.length || id === root.fileId)
                ++root.availabilityRevision
        }
        function onAccountDataCleared() {
            ++root.durationRevision
            ++root.availabilityRevision
            root.requestMetadata()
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
    function requestMetadata() {
        if (service && fileId.length)
            service.requestMediaMetadata(fileId)
    }
    onFileIdChanged: { deactivate(); requestMetadata() }
    onServiceChanged: { deactivate(); requestMetadata() }
    Component.onCompleted: requestMetadata()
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
    MediaTransportControls {
        Layout.fillWidth: true
        compact: true
        knownDuration: root.cachedDuration
        cached: root.cached
        downloadProgress: playerLoader.item ? playerLoader.item.transfer.progress : 0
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
                source: transfer.source
                autoPlay: true
                onDurationChanged: transfer.rememberDuration(source, duration)
                audioOutput: AudioOutput {}
                Component.onDestruction: stop()
            }
        }
    }
}
