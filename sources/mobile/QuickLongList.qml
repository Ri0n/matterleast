// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

// Delegate model contains only materialized rows near the viewport. It owns
// neither the logical history nor the geometry, both are supplied by C++.
Flickable {
    id: viewport
    required property var timeline
    required property Component rowDelegate
    property bool observeReads: false
    property bool initialized: false
    clip: true
    contentWidth: width
    contentHeight: Math.max(height, timeline.extent)
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick

    function syncViewport() {
        if (!initialized)
            return
        timeline.setViewport(contentY, height, width)
        if (observeReads)
            readTimer.restart()
    }
    onObserveReadsChanged: {
        if (observeReads)
            readTimer.restart()
        else
            readTimer.stop()
    }
    Timer {
        id: readTimer
        interval: 120
        onTriggered: {
            viewport.timeline.observeVisibleEdges(viewport.observeReads && viewport.visible
                                                  && !viewport.moving)
        }
    }
    // Sources with an unknown oldest boundary need the same automatic
    // demand at the head as the desktop list.
    onAtYBeginningChanged: {
        if (initialized && atYBeginning && timeline.canLoadEarlier)
            timeline.loadEarlier()
    }
    onMovementEnded: { if (observeReads) readTimer.restart() }
    onVisibleChanged: { if (visible && observeReads) readTimer.restart() }
    onContentYChanged: syncViewport()
    onHeightChanged: syncViewport()
    onWidthChanged: syncViewport()
    Component.onCompleted: {
        // setSource selects the initial position; the frontend must not
        // overwrite a semantic bookmark when its Loader creates the page.
        timeline.setViewport(timeline.viewportOffset, height, width)
        contentY = timeline.viewportOffset
        initialized = true
        syncViewport()
    }
    Connections {
        target: viewport.timeline
        function onOffsetRequested(offset) {
            viewport.contentY = offset
            if (viewport.observeReads)
                readTimer.restart()
        }
        function onExtentChanged() {
            if (viewport.observeReads)
                readTimer.restart()
        }
        function onRowsInserted() {
            if (viewport.observeReads)
                readTimer.restart()
        }
        function onDataChanged() {
            if (viewport.observeReads)
                readTimer.restart()
        }
        function onResidentMeasurementChanged() {
            if (viewport.observeReads)
                readTimer.restart()
        }
        function onEdgeChanged() {
            if (viewport.observeReads)
                readTimer.restart()
        }
    }
    Repeater {
        model: viewport.timeline
        delegate: viewport.rowDelegate
    }
    ScrollBar.vertical: ScrollBar {}
}
