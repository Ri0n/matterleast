// SPDX-License-Identifier: MIT
pragma Singleton
import QtQuick

QtObject {
    id: navigation
    property var layers: []
    readonly property var topLayer: layers.length ? layers[layers.length - 1] : null
    readonly property var topSurface: topLayer ? topLayer.surface : null

    function push(layer) {
        // Reopening promotes the layer without retaining duplicate entries.
        layers = layers.filter(item => item !== layer).concat([layer])
    }
    function remove(layer) {
        const next = layers.filter(item => item !== layer)
        if (next.length !== layers.length)
            layers = next
    }
    function dismissTop() {
        const layer = topLayer
        if (!layer)
            return false
        // An exiting popup still owns this Back press. Never fall through
        // to an underlying page while its exit transition is running.
        if (!layer.closing && layer.surface)
            layer.dismiss()
        return true
    }
}
