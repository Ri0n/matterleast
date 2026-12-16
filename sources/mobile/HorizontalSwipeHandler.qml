// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick

// A swipe in a vertically scrolling surface must not steal a scroll that
// began on a delegate and later acquired some horizontal displacement.
DragHandler {
    id: swipe
    target: null
    xAxis.enabled: true
    yAxis.enabled: false

    property bool allowLeft: true
    property bool allowRight: true
    property bool verticalScrollActive: false
    readonly property real intentSlop: Math.max(8, Qt.styleHints.startDragDistance)
    readonly property int activationDistance: Math.ceil(Math.max(24, intentSlop * 2))
    property bool rejected: false
    dragThreshold: activationDistance

    signal swipeFinished(bool committed)

    // Qt updates the centroid before testing DragHandler's grab threshold,
    // including during the passive grab. Work in scene coordinates so a
    // moving delegate or a viewport rebase cannot alter gesture direction.
    function updateIntent() {
        if (active)
            return
        const dx = centroid.scenePosition.x - centroid.scenePressPosition.x
        const dy = Math.abs(centroid.scenePosition.y - centroid.scenePressPosition.y)
        const distanceX = Math.abs(dx)
        if (verticalScrollActive || (dy >= intentSlop && distanceX < dy * 1.5))
            rejected = true
        const directionAllowed = dx < 0 ? allowLeft : allowRight
        // Once rejected, keep the exclusive grab threshold greater than
        // either displacement for the rest of the touch sequence.
        dragThreshold = Math.ceil(Math.max(activationDistance, dy * 1.5,
            rejected || !directionAllowed ? Math.max(distanceX, dy) + 1 : 0))
    }
    onVerticalScrollActiveChanged: if (verticalScrollActive) updateIntent()
    onCentroidChanged: updateIntent()
    onGrabChanged: function(transition, point) {
        if (transition === PointerDevice.GrabPassive) {
            // The first passive grab belongs to the new press. Re-evaluate
            // its direction in case the first delivery already moved.
            rejected = false
            updateIntent()
        } else if (transition === PointerDevice.UngrabExclusive) {
            swipeFinished(true)
        } else if (transition === PointerDevice.CancelGrabExclusive) {
            swipeFinished(false)
        } else if (transition === PointerDevice.UngrabPassive
                   || transition === PointerDevice.CancelGrabPassive) {
            rejected = false
            dragThreshold = activationDistance
        }
    }
}
