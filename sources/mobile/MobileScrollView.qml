// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

ScrollView {
    id: root
    // ScrollView creates its own Flickable when given ordinary content.
    Binding {
        target: root.contentItem
        property: "maximumFlickVelocity"
        value: MobileTheme.maximumFlickVelocity
        when: root.contentItem instanceof Flickable
    }
    Binding {
        target: root.contentItem
        property: "flickDeceleration"
        value: MobileTheme.flickDeceleration
        when: root.contentItem instanceof Flickable
    }
}
