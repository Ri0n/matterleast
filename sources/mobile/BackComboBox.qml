// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: control
    property BackLayer backLayer: BackLayer { surface: control.popup }
    Binding {
        target: control.popup
        property: "popupType"
        value: Popup.Item
        when: !!control.popup
    }
}
