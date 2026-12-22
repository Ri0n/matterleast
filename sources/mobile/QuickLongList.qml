// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

// Only resident delegate rows are supplied by the C++ VirtualListModel.
// Domain-specific pagination, read acknowledgements and navigation belong
// to the caller, not the generic viewport.
Flickable {
    maximumFlickVelocity: MobileTheme.maximumFlickVelocity
    flickDeceleration: MobileTheme.flickDeceleration
    id: viewport
    required property var listModel
    required property Component rowDelegate
    signal motionSample(real velocity, real deceleration)
    property int leadScreens: 1
    signal viewportSettled()
    property bool observeViewport: false
    property bool earlyTouchDrag: false
    readonly property bool verticalDrag: draggingVertically || firstMove.applied
    readonly property bool scrolling: moving || verticalDrag
    readonly property bool canObserve: observeViewport && viewportActive && visible
        && !scrolling && !listModel.thumbDragging && !viewportSync.running
    onCanObserveChanged: {
        if (canObserve) settleTimer.start()
        else settleTimer.stop()
    }
    function viewportActivity() {
        // Model updates must not keep postponing a stationary viewport sample.
        if (canObserve && !settleTimer.running)
            settleTimer.start()
    }
    Timer {
        id: settleTimer
        interval: 120
        onTriggered: if (viewport.canObserve) viewport.viewportSettled()
    }
    signal userScrollStarted()
    signal thumbDragFinished()
    property bool initialized: false
    // A parked viewport retains its last applied logical geometry even if a
    // different page's composer or keyboard resizes the shared host.
    property bool viewportActive: true
    // A passive geometry correction translates the content coordinate
    // system, not the native Flickable animation. The opposing margins
    // translate both scroll bounds without changing the scrollable length.
    property real coordinateShift: 0
    readonly property real logicalOffset: contentY + coordinateShift
    readonly property bool nearBeginning: height > 0 && logicalOffset <= height * leadScreens
    topMargin: coordinateShift
    bottomMargin: -coordinateShift
    clip: true
    contentWidth: width
    contentHeight: Math.max(height, listModel.extent)
    synchronousDrag: true
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    function syncViewport() {
        if (!initialized || !viewportActive)
            return
        // contentYChanged can run before the derived QML binding updates.
        // Read the underlying coordinates in the synchronous model callback.
        motionSample(moving && !thumb.pressed ? verticalVelocity : 0, flickDeceleration)
        listModel.setViewport(contentY + coordinateShift, height, width)
        viewportActivity()
    }
    // With synchronousDrag Qt skips the threshold-crossing sample, then
    // applies both moves from the press position. Supply only that first
    // sample. A passive handler leaves the grab and velocity history to Qt.
    PointHandler {
        id: firstMove
        enabled: viewport.earlyTouchDrag && viewport.viewportActive && viewport.interactive && !thumb.pressed
        acceptedDevices: PointerDevice.TouchScreen
        property bool pending: false
        property bool applied: false
        onActiveChanged: {
            pending = active && !viewport.moving
            applied = false
        }
        onPointChanged: {
            if (!pending || !active || viewport.moving)
                return
            const dy = point.scenePosition.y - point.scenePressPosition.y
            const dx = point.scenePosition.x - point.scenePressPosition.x
            if (Math.max(Math.abs(dx), Math.abs(dy)) <= Qt.styleHints.startDragDistance)
                return
            pending = false
            if (Math.abs(dx) >= Math.abs(dy))
                return
            const targetY = Math.max(-viewport.topMargin, Math.min(viewport.contentY - dy,
                viewport.contentHeight - viewport.height + viewport.bottomMargin))
            if (targetY === viewport.contentY)
                return
            applied = true
            viewport.contentY = targetY
            viewport.startUserScroll()
        }
    }
    function startUserScroll() {
        listModel.cancelSeek()
        userScrollStarted()
    }
    onMovementStarted: {
        if (viewportActive && !thumb.pressed && !firstMove.applied)
            startUserScroll()
    }
    onMovementEnded: { viewportSync.stop(); syncViewport() }
    Timer {
        id: viewportSync
        interval: 16
        onTriggered: viewport.syncViewport()
    }
    onContentYChanged: if (viewportActive && !viewportSync.running) viewportSync.start()
    onHeightChanged: syncViewport()
    onWidthChanged: syncViewport()
    function activateViewport() {
        // The model may have received live changes while hidden. Apply its
        // current logical offset after adopting the actual viewport size.
        coordinateShift = 0
        listModel.setViewport(listModel.viewportOffset, height, width)
        contentY = listModel.viewportOffset
        syncViewport()
    }
    onViewportActiveChanged: {
        if (!initialized)
            return
        if (viewportActive)
            activateViewport()
        else {
            motionSample(0, flickDeceleration)
            viewportSync.stop()
            cancelFlick()
        }
    }
    Component.onCompleted: {
        if (viewportActive) {
            listModel.setViewport(listModel.viewportOffset, height, width)
            contentY = listModel.viewportOffset
        }
        initialized = true
        syncViewport()
    }
    Connections {
        target: viewport.listModel
        function onOffsetRequested(offset, preserveMotion, geometryDelta) {
            if (!viewport.viewportActive)
                return
            if (preserveMotion && (viewport.scrolling || viewport.flicking) && !thumb.pressed) {
                // contentY can be a frame ahead of setViewport(). Comparing
                // it with the model's absolute offset would undo that travel.
                if (geometryDelta !== 0)
                    viewport.coordinateShift += geometryDelta
            } else {
                if (!preserveMotion) {
                    // Explicit navigation is allowed to interrupt motion.
                    if (viewport.moving)
                        viewport.cancelFlick()
                    viewport.coordinateShift = 0
                }
                const target = offset - viewport.coordinateShift
                // Even assigning the same contentY resets Qt's timeline.
                if (viewport.contentY !== target)
                    viewport.contentY = target
            }
            viewport.viewportActivity()
        }
        function onExtentChanged() { viewport.viewportActivity() }
        function onRowsInserted() { viewport.viewportActivity() }
        function onDataChanged() { viewport.viewportActivity() }
        function onResidentMeasurementChanged() { viewport.viewportActivity() }
        function onEdgeChanged() { viewport.viewportActivity() }
    }
    Item {
        y: -viewport.coordinateShift
        width: viewport.width
        height: viewport.contentHeight
        Repeater {
            model: viewport.listModel
            delegate: viewport.rowDelegate
        }
    }
    ScrollBar.vertical: ScrollBar {
        id: thumb
        onPressedChanged: {
            if (pressed) {
                viewport.userScrollStarted()
                viewport.listModel.beginThumbDrag()
            } else {
                viewport.listModel.endThumbDrag(viewport.contentY + viewport.coordinateShift)
                viewport.thumbDragFinished()
                viewport.viewportActivity()
            }
        }
    }
}
