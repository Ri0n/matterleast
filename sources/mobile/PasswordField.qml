// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic

TextField {
    id: root
    property bool passwordVisible: false
    property bool personalAccessToken: false
    echoMode: passwordVisible ? TextInput.Normal : TextInput.Password
    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
    rightPadding: visibilityButton.width + 8
    implicitHeight: 48
    Accessible.name: personalAccessToken ? qsTr("Personal access token") : qsTr("Password")

    // clear() is undoable, and assigning empty text skips the reset if
    // the user already deleted the secret. Truncation clears both histories.
    function discardSecret() {
        passwordVisible = false
        const limit = maximumLength
        maximumLength = 0
        maximumLength = limit
    }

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
        Accessible.name: root.personalAccessToken
                         ? (root.passwordVisible ? qsTr("Hide token") : qsTr("Show token"))
                         : (root.passwordVisible ? qsTr("Hide password") : qsTr("Show password"))
        onClicked: root.passwordVisible = checked
    }
}
