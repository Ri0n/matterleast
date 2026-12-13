// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

Popup {
    id: root
    popupType: Popup.Item
    property real keyboardTop: -1
    property real preferredWidth: 560
    property real preferredHeight: 650
    // The overlay is in window coordinates. Intersect it with the IME
    // boundary, including edge-to-edge Android windows that do not resize.
    readonly property real imeAvailableHeight: !parent ? 0 : keyboardTop < 0 ? parent.height
        : Math.max(0, Math.min(parent.height, parent.mapFromItem(null, 0, keyboardTop).y))
    width: parent ? Math.max(0, Math.min(parent.width - 16, preferredWidth)) : 0
    height: Math.max(0, Math.min(imeAvailableHeight - 16, preferredHeight))
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: Math.round((imeAvailableHeight - height) / 2)
    modal: true
    focus: true
    padding: 10
    background: Rectangle {
        radius: 12
        color: MobileTheme.surface
        border.color: MobileTheme.divider
    }
}
