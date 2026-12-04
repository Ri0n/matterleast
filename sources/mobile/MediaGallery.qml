// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtMultimedia

Popup {
    id: gallery
    objectName: "attachmentMediaGallery"
    property var service: null
    signal saveRequested(var file)
    property var files: []
    readonly property int currentIndex: pages.currentIndex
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
    function previous() { if (pages.currentIndex > 0) pages.decrementCurrentIndex() }
    function next() { if (pages.currentIndex + 1 < files.length) pages.incrementCurrentIndex() }
    onClosed: { files = []; service = null }

    contentItem: Item {
        Keys.onLeftPressed: gallery.previous()
        Keys.onRightPressed: gallery.next()
        SwipeView {
            id: pages
            objectName: "attachmentGalleryPages"
            anchors.fill: parent
            anchors.topMargin: 56
            clip: true
            interactive: gallery.files.length > 1
            Repeater {
                model: gallery.files.length
                delegate: Item {
                    id: page
                    required property int index
                    readonly property var file: gallery.files[index]
                    Loader {
                        anchors.fill: parent
                        // No hidden video player or downloads on other pages.
                        active: gallery.visible && page.SwipeView.isCurrentItem && !!page.file
                        sourceComponent: page.file && (page.file.video || page.file.audio) ? videoPage : imagePage
                    }
                    Component {
                        id: imagePage
                        Item {
                            MobileAttachmentImage {
                                id: fullImage
                                anchors.fill: parent
                                service: gallery.service
                                fileId: page.file ? page.file.id : ""
                                allowOriginal: !!page.file && page.file.allowOriginal
                                fullSize: true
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
                            MobileFileSource {
                                id: videoSource
                                service: gallery.service
                                fileId: page.file ? page.file.id : ""
                                fileName: page.file ? page.file.name : ""
                                fileSize: page.file && page.file.size !== undefined ? page.file.size : -1
                            }
                            MediaPlayer {
                                id: player
                                source: videoSource.source
                                videoOutput: output
                                audioOutput: AudioOutput {}
                                Component.onDestruction: stop()
                            }
                            VideoOutput {
                                id: output
                                visible: !page.file.audio
                                anchors.fill: parent
                                anchors.bottomMargin: transport.height
                                fillMode: VideoOutput.PreserveAspectFit
                            }
                            Label {
                                anchors.centerIn: output
                                visible: !!page.file.audio && !videoSource.loading && !videoSource.error.length
                                text: "♫"
                                font.pixelSize: 64
                                color: "white"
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
                                loading: videoSource.loading
                                height: implicitHeight
                            }
                        }
                    }
                }
            }
        }
        ToolButton {
            anchors.left: parent.left
            anchors.top: parent.top
            width: 56
            height: 56
            icon.source: Qt.resolvedUrl("icons/back.svg")
            icon.color: "white"
            Accessible.name: qsTr("Close gallery")
            onClicked: gallery.close()
        }
        Label {
            anchors.left: parent.left
            anchors.leftMargin: 56
            anchors.right: saveButton.left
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
            anchors.right: previousButton.left
            width: 48
            height: 56
            text: "↓"
            Accessible.name: qsTr("Save attachment")
            enabled: !!gallery.files[pages.currentIndex]
            onClicked: gallery.saveRequested(gallery.files[pages.currentIndex])
        }
        ToolButton {
            id: previousButton
            anchors.right: nextButton.left
            width: 48
            height: 56
            text: "‹"
            enabled: pages.currentIndex > 0
            Accessible.name: qsTr("Previous attachment")
            onClicked: gallery.previous()
        }
        ToolButton {
            id: nextButton
            anchors.right: parent.right
            width: 48
            height: 56
            text: "›"
            enabled: pages.currentIndex + 1 < gallery.files.length
            Accessible.name: qsTr("Next attachment")
            onClicked: gallery.next()
        }
    }
}
