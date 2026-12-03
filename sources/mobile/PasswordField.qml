// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls

TextField {
    id: root
    property bool passwordVisible: false
    echoMode: passwordVisible ? TextInput.Normal : TextInput.Password
    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
    rightPadding: visibilityButton.width + 8
    implicitHeight: Math.max(48, implicitContentHeight + topPadding + bottomPadding)
    Accessible.name: qsTr("Password")

    onTextChanged: {
        if (text.length === 0)
            passwordVisible = false
    }
    onEnabledChanged: {
        if (!enabled)
            passwordVisible = false
    }

    ToolButton {
        id: visibilityButton
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        width: 48
        height: 48
        focusPolicy: Qt.NoFocus
        enabled: root.enabled && root.text.length > 0
        checkable: true
        checked: root.passwordVisible
        icon.source: root.passwordVisible
                     ? Qt.resolvedUrl("icons/hide-password.svg")
                     : Qt.resolvedUrl("icons/show-password.svg")
        icon.width: 24
        icon.height: 24
        icon.color: root.palette.text
        Accessible.name: root.passwordVisible ? qsTr("Hide password") : qsTr("Show password")
        onClicked: root.passwordVisible = checked
    }
}
