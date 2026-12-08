// SPDX-License-Identifier: MIT
import QtQuick

// Exclusive input surface, independent of the visual send ToolButton.
MultiPointTouchArea {
    id: root
    property bool available: false
    property bool recording: false
    property bool holding: false
    property bool locked: false
    property real initialSceneY: 0
    signal startRequested()
    signal finishRequested(bool send)
    minimumTouchPoints: 1
    maximumTouchPoints: 1
    mouseEnabled: true
    enabled: holding || available
    onRecordingChanged: if (!recording) locked = false
    onPressed: function(points) {
        if (holding || !available || points.length !== 1)
            return
        initialSceneY = mapToItem(null, points[0].x, points[0].y).y
        locked = false
        holding = true
        startRequested()
    }
    onGestureStarted: function(gesture) { gesture.grab() }
    onUpdated: function(points) {
        if (holding && recording && points.length
            && initialSceneY - mapToItem(null, points[0].x, points[0].y).y >= 64)
            locked = true
    }
    onReleased: {
        if (!holding)
            return
        if (!locked)
            finishRequested(recording)
        holding = false
    }
    onCanceled: {
        if (!holding)
            return
        locked = false
        finishRequested(false)
        holding = false
    }
}
