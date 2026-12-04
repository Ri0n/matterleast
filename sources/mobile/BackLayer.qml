// SPDX-License-Identifier: MIT
import QtQuick

QtObject {
    id: layer
    required property var surface
    // Native FileDialog has visibleChanged but not Popup transition signals.
    property bool visibilityOnly: false
    property bool closing: false
    property bool registered: false
    property var dismiss: function() { if (layer.surface) layer.surface.close() }

    function enter() {
        closing = false
        registered = true
        MobileBackNavigation.push(layer)
    }
    function leave() {
        registered = false
        closing = false
        MobileBackNavigation.remove(layer)
    }
    property Connections tracker: Connections {
        target: layer.surface
        ignoreUnknownSignals: true
        function onAboutToShow() { layer.enter() }
        function onAboutToHide() { layer.closing = true }
        function onClosed() {
            if (!layer.surface || !layer.surface.visible)
                layer.leave()
        }
        function onVisibleChanged() {
            if (layer.surface && layer.surface.visible) {
                if (!layer.registered)
                    layer.enter()
            } else if (layer.visibilityOnly) {
                layer.leave()
            }
        }
        function onDestroyed() { layer.leave() }
    }
    onSurfaceChanged: {
        leave()
        if (surface && surface.visible)
            enter()
    }
    Component.onCompleted: {
        if (surface && surface.visible && !registered)
            enter()
    }
    Component.onDestruction: leave()
}
