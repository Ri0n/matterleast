// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

// Only resident delegate rows are supplied by the C++ VirtualListModel.
// Domain-specific pagination, read acknowledgements and navigation belong
// to the caller, not the generic viewport.
Flickable {
    id: viewport
    required property var listModel
    required property Component rowDelegate
    signal viewportActivity()
    signal userScrollStarted()
    signal thumbDragFinished()
    property bool initialized: false
    clip: true
    contentWidth: width
    contentHeight: Math.max(height, listModel.extent)
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    function syncViewport() {
        if (!initialized)
            return
        listModel.setViewport(contentY, height, width)
        viewportActivity()
    }
    onMovementStarted: {
        if (!thumb.pressed) {
            listModel.cancelSeek()
            userScrollStarted()
        }
    }
    onMovementEnded: viewportActivity()
    onVisibleChanged: viewportActivity()
    onContentYChanged: syncViewport()
    onHeightChanged: syncViewport()
    onWidthChanged: syncViewport()
    Component.onCompleted: {
        listModel.setViewport(listModel.viewportOffset, height, width)
        contentY = listModel.viewportOffset
        initialized = true
        syncViewport()
    }
    Connections {
        target: viewport.listModel
        function onOffsetRequested(offset) {
            viewport.contentY = offset
            viewport.viewportActivity()
        }
        function onExtentChanged() { viewport.viewportActivity() }
        function onRowsInserted() { viewport.viewportActivity() }
        function onDataChanged() { viewport.viewportActivity() }
        function onResidentMeasurementChanged() { viewport.viewportActivity() }
        function onEdgeChanged() { viewport.viewportActivity() }
    }
    Repeater {
        model: viewport.listModel
        delegate: viewport.rowDelegate
    }
    ScrollBar.vertical: ScrollBar {
        id: thumb
        onPressedChanged: {
            if (pressed) {
                viewport.userScrollStarted()
                viewport.listModel.beginThumbDrag()
            } else {
                viewport.listModel.endThumbDrag(viewport.contentY)
                viewport.thumbDragFinished()
                viewport.viewportActivity()
            }
        }
    }
}
