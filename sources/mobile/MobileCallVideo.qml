// SPDX-License-Identifier: MIT
import QtQuick
import QtMultimedia

VideoOutput {
    id: output
    property alias frame: frameSource.frame
    readonly property alias ready: frameSource.ready
    fillMode: VideoOutput.PreserveAspectFit

    MobileVideoFrameSource {
        id: frameSource
        sink: output.videoSink
    }
}
