// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtMultimedia

Popup {
    id: gallery
    popupType: Popup.Item
    property BackLayer backLayer: BackLayer {
        surface: gallery
    }
    objectName: "attachmentMediaGallery"
    property var service: null
    property var session: null
    signal saveRequested(var file)
    property var files: []
    readonly property int currentIndex: pages.currentIndex
    readonly property bool immersive: visible && !!files[currentIndex]
        && !!files[currentIndex].video && !saveDialog.visible
    readonly property var currentTransfer: pages.currentItem ? pages.currentItem.transfer : null
    property string feedback: ""
    x: 0
    y: 0
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: "#111111" }

    function showMedia(owner, media, index) {
        if (!owner || index < 0 || index >= media.length) return
        service = owner
        files = Array.from(media)
        pages.setCurrentIndex(index)
        open()
    }
    function saveAs() {
        if (!currentTransfer) {
            saveRequested(files[pages.currentIndex])
            return
        }
        saveDialog.transfer = currentTransfer
        saveDialog.originalSource = String(currentTransfer.source)
        saveDialog.selectedFile = currentTransfer.suggestedSaveUrl()
        saveDialog.open()
    }
    function previous() { if (pages.currentIndex > 0) pages.decrementCurrentIndex() }
    function next() { if (pages.currentIndex + 1 < files.length) pages.incrementCurrentIndex() }
    onClosed: { saveMenu.close(); saveDialog.close(); files = []; service = null; feedback = "" }

    contentItem: Item {
        Keys.onLeftPressed: gallery.previous()
        Keys.onRightPressed: gallery.next()
        SwipeView {
            id: pages
            objectName: "attachmentGalleryPages"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.top: toolbar.bottom
            clip: true
            interactive: gallery.files.length > 1 && !(currentItem && currentItem.imageGestureActive)
            Repeater {
                model: gallery.files.length
                delegate: Item {
                    id: page
                    required property int index
                    readonly property var file: gallery.files[index]
                    readonly property var transfer: pageLoader.item ? pageLoader.item.transferSource : null
                    readonly property bool imageGestureActive: !!pageLoader.item && !!pageLoader.item.imageGestureActive
                    Loader {
                        id: pageLoader
                        anchors.fill: parent
                        // No hidden video player or downloads on other pages.
                        active: gallery.visible && page.SwipeView.isCurrentItem && !!page.file
                        sourceComponent: page.file && (page.file.video || page.file.audio) ? videoPage : imagePage
                    }
                    Component {
                        id: imagePage
                        Item {
                            id: imageViewport
                            clip: true
                            property var transferSource: null
                            property real zoom: 1
                            property point offset: Qt.point(0, 0)
                            readonly property bool imageGestureActive: pinch.active || zoom > 1.01
                            function boundOffset(value, factor) {
                                const size = fullImage.imageSize
                                const fit = size.width > 0 && size.height > 0
                                    ? Math.min(width / size.width, height / size.height) : 1
                                const limitX = Math.max(0, (size.width * fit * factor - width) / 2)
                                const limitY = Math.max(0, (size.height * fit * factor - height) / 2)
                                return Qt.point(Math.max(-limitX, Math.min(limitX, value.x)),
                                                Math.max(-limitY, Math.min(limitY, value.y)))
                            }
                            function resetZoom() {
                                zoom = 1
                                offset = Qt.point(0, 0)
                            }
                            onWidthChanged: offset = boundOffset(offset, zoom)
                            onHeightChanged: offset = boundOffset(offset, zoom)
                            MobileAttachmentImage {
                                id: fullImage
                                anchors.fill: parent
                                viewScale: imageViewport.zoom
                                viewOffset: imageViewport.offset
                                service: gallery.service
                                fileId: page.file ? page.file.id : ""
                                allowOriginal: !!page.file && page.file.allowOriginal
                                fullSize: true
                            }
                            PinchHandler {
                                id: pinch
                                target: null
                                enabled: fullImage.ready
                                minimumPointCount: 2
                                maximumPointCount: 2
                                rotationAxis.enabled: false
                                grabPermissions: PointerHandler.CanTakeOverFromAnything
                                    | PointerHandler.ApprovesTakeOverByAnything
                                property real startZoom: 1
                                property point startOffset: Qt.point(0, 0)
                                property point startCenter: Qt.point(0, 0)
                                onActiveChanged: {
                                    if (active) {
                                        startZoom = imageViewport.zoom
                                        startOffset = imageViewport.offset
                                        startCenter = centroid.position
                                    } else if (imageViewport.zoom < 1.01) {
                                        imageViewport.resetZoom()
                                    }
                                }
                                function applyPinch() {
                                    if (!active) return
                                    const next = Math.max(1, Math.min(5, startZoom * activeScale))
                                    const ratio = next / startZoom
                                    const cx = imageViewport.width / 2
                                    const cy = imageViewport.height / 2
                                    imageViewport.zoom = next
                                    imageViewport.offset = imageViewport.boundOffset(Qt.point(
                                        centroid.position.x - cx - (startCenter.x - cx - startOffset.x) * ratio,
                                        centroid.position.y - cy - (startCenter.y - cy - startOffset.y) * ratio), next)
                                }
                                onActiveScaleChanged: applyPinch()
                                onActiveTranslationChanged: applyPinch()
                            }
                            DragHandler {
                                target: null
                                enabled: fullImage.ready && imageViewport.zoom > 1.01 && !pinch.active
                                maximumPointCount: 1
                                property point startOffset
                                onActiveChanged: if (active) startOffset = imageViewport.offset
                                onActiveTranslationChanged: if (active)
                                    imageViewport.offset = imageViewport.boundOffset(Qt.point(
                                        startOffset.x + activeTranslation.x,
                                        startOffset.y + activeTranslation.y), imageViewport.zoom)
                            }
                            TapHandler {
                                enabled: fullImage.ready
                                onDoubleTapped: imageViewport.resetZoom()
                            }
                            Label {
                                anchors.centerIn: parent
                                visible: !fullImage.ready
                                text: fullImage.loading ? qsTr("Loading…") : qsTr("Image unavailable")
                                color: "white"
                            }
                        }
                    }
                    Component {
                        id: videoPage
                        Item {
                            id: videoItem
                            property alias transferSource: videoSource
                            property real knownDuration: 0
                            function requestMetadata() {
                                if (gallery.service && videoSource.fileId.length)
                                    gallery.service.requestMediaMetadata(videoSource.fileId)
                            }
                            Component.onCompleted: requestMetadata()
                            Component.onDestruction: {
                                if (gallery.session && gallery.session.activePlayer === videoItem)
                                    gallery.session.activePlayer = null
                            }
                            Connections {
                                target: gallery.session
                                function onActivePlayerChanged() {
                                    if (gallery.session.activePlayer !== videoItem)
                                        player.pause()
                                }
                            }
                            Connections {
                                target: gallery.service
                                function onMediaMetadataChanged(id, fields) {
                                    if (id === videoSource.fileId && fields.durationMs > 0)
                                        videoItem.knownDuration = fields.durationMs
                                }
                                function onAccountDataCleared() { videoItem.knownDuration = 0 }
                                function onSessionChanged() { videoItem.requestMetadata() }
                            }
                            MobileFileSource {
                                id: videoSource
                                service: gallery.service
                                fileId: page.file ? page.file.id : ""
                                fileName: page.file ? page.file.name : ""
                                fileSize: page.file && page.file.size !== undefined ? page.file.size : -1
                                onSaved: function(error) { gallery.feedback = error || qsTr("Attachment saved") }
                            }
                            MediaPlayer {
                                id: player
                                source: videoSource.source
                                videoOutput: output
                                audioOutput: AudioOutput {}
                                onDurationChanged: videoSource.updateMetadata(source, { durationMs: duration })
                                onPlaybackStateChanged: {
                                    if (playbackState === MediaPlayer.PlayingState && gallery.session
                                        && gallery.session.activePlayer !== videoItem)
                                        pause()
                                }
                                Component.onDestruction: stop()
                            }
                            VideoOutput {
                                id: output
                                anchors.fill: parent
                                anchors.bottomMargin: transport.height
                                fillMode: VideoOutput.PreserveAspectFit
                            }
                            Connections {
                                target: output.videoSink
                                function onVideoSizeChanged() {
                                    const size = output.videoSink.videoSize
                                    if (size.width > 0 && size.height > 0)
                                        videoSource.updateMetadata(player.source,
                                            { videoWidth: size.width, videoHeight: size.height })
                                }
                            }
                            BusyIndicator {
                                anchors.centerIn: output
                                running: videoSource.loading
                                visible: running
                            }
                            Label {
                                anchors.centerIn: output
                                width: Math.max(0, parent.width - 32)
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                text: videoSource.error || player.errorString
                                visible: text.length > 0
                                color: "white"
                            }
                            Button {
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.bottom: transport.top
                                visible: videoSource.error.length > 0
                                text: qsTr("Retry")
                                onClicked: videoSource.retry()
                            }
                            MediaTransportControls {
                                id: transport
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                playback: player
                                knownDuration: videoItem.knownDuration
                                onPlaybackStarting: {
                                    if (gallery.session)
                                        gallery.session.activePlayer = videoItem
                                }
                                loading: videoSource.loading
                                height: implicitHeight
                            }
                        }
                    }
                }
            }
        }
        Rectangle {
            id: toolbar
            objectName: "attachmentGalleryToolbar"
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 56
            color: "#111111"
            z: 1
            Row {
                anchors.fill: parent
                ToolButton {
                    id: closeButton
                    width: 56
                    height: 56
                    icon.source: Qt.resolvedUrl("icons/back.svg")
                    icon.color: "white"
                    background: Rectangle {
                        color: parent.down ? "#33ffffff" : "transparent"
                    }
                    Accessible.name: qsTr("Close gallery")
                    onClicked: gallery.close()
                }
                Label {
                    width: Math.max(0, toolbar.width - closeButton.width - saveButton.width - previousButton.width - nextButton.width)
                    height: 56
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideMiddle
                    textFormat: Text.PlainText
                    text: gallery.files[pages.currentIndex]
                          ? (pages.currentIndex + 1) + "/" + gallery.files.length + " · " + gallery.files[pages.currentIndex].name : ""
                    color: "white"
                }
                ToolButton {
                    id: saveButton
                    width: 48
                    height: 56
                    icon.source: Qt.resolvedUrl("icons/media-download.svg")
                    icon.color: "white"
                    icon.width: 24
                    icon.height: 24
                    background: Rectangle {
                        radius: 24
                        color: saveButton.down ? "#33ffffff" : "transparent"
                    }
                    Accessible.name: qsTr("Save attachment")
                    enabled: !!gallery.files[pages.currentIndex]
                        && (!gallery.currentTransfer || (String(gallery.currentTransfer.source).length > 0
                            && !gallery.currentTransfer.loading && !gallery.currentTransfer.saving))
                    onClicked: {
                        if (gallery.currentTransfer && gallery.currentTransfer.defaultSaveAvailable)
                            saveMenu.open()
                        else
                            gallery.saveAs()
                    }
                    Menu {
                        id: saveMenu
                        popupType: Popup.Item
                        property BackLayer backLayer: BackLayer { surface: saveMenu }
                        x: saveButton.width - width
                        y: saveButton.height
                        MenuItem {
                            text: qsTr("Save to download folder")
                            onTriggered: {
                                if (!gallery.currentTransfer || !gallery.currentTransfer.saveDefault())
                                    gallery.saveAs()
                            }
                        }
                        MenuItem {
                            text: qsTr("Save as…")
                            onTriggered: gallery.saveAs()
                        }
                    }
                }
                ToolButton {
                    id: previousButton
                    width: 48
                    height: 56
                    text: "‹"
                    font.pixelSize: 28
                    contentItem: Text {
                        text: previousButton.text
                        color: previousButton.enabled ? "white" : "#66ffffff"
                        font: previousButton.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    enabled: pages.currentIndex > 0
                    background: Rectangle {
                        color: parent.down ? "#33ffffff" : "transparent"
                    }
                    Accessible.name: qsTr("Previous attachment")
                    onClicked: gallery.previous()
                }
                ToolButton {
                    id: nextButton
                    width: 48
                    height: 56
                    text: "›"
                    font.pixelSize: 28
                    contentItem: Text {
                        text: nextButton.text
                        color: nextButton.enabled ? "white" : "#66ffffff"
                        font: nextButton.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    enabled: pages.currentIndex + 1 < gallery.files.length
                    background: Rectangle {
                        color: parent.down ? "#33ffffff" : "transparent"
                    }
                    Accessible.name: qsTr("Next attachment")
                    onClicked: gallery.next()
                }
        
            }
        }
        FileDialog {
            id: saveDialog
            property BackLayer backLayer: BackLayer { surface: saveDialog; visibilityOnly: true }
            title: qsTr("Save attachment")
            fileMode: FileDialog.SaveFile
            property var transfer: null
            property string originalSource: ""
            onAccepted: {
                if (gallery.opened && transfer && gallery.currentTransfer === transfer
                    && String(transfer.source) === originalSource) {
                    if (!transfer.saveAs(selectedFile))
                        gallery.feedback = qsTr("Cannot save to this destination.")
                }
                transfer = null
            }
            onRejected: transfer = null
        }
        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: 62
            width: Math.max(0, parent.width - 32)
            text: gallery.feedback
            visible: text.length > 0
            color: "white"
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }

    }
}
