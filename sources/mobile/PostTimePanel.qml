// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: panel
    property bool schedule: false
    property bool custom: false
    property string error: ""
    signal chosen(string value)
    signal cancelled()
    function reset(initialMillis) {
        custom = initialMillis !== undefined
        error = ""
        const next = new Date(initialMillis !== undefined && initialMillis > Date.now() ? initialMillis : Date.now() + 3600000)
        dateField.text = Qt.formatDate(next, "yyyy-MM-dd")
        timeField.text = Qt.formatTime(next, "hh:mm")
    }
    Label {
        Layout.fillWidth: true
        text: panel.schedule ? qsTr("Schedule message") : qsTr("Remind me")
        font.bold: true
        font.pixelSize: 18
        color: MobileTheme.primaryText
    }
    Repeater {
        model: panel.schedule
            ? [{label: qsTr("Tomorrow at 09:00"), key: "tomorrow"},
               {label: qsTr("Monday at 09:00"), key: "monday"}]
            : [{label: qsTr("In 30 minutes"), key: "30m"},
               {label: qsTr("In 1 hour"), key: "1h"},
               {label: qsTr("In 2 hours"), key: "2h"},
               {label: qsTr("Tomorrow at 09:00"), key: "tomorrow"}]
        delegate: Button {
            required property var modelData
            Layout.fillWidth: true
            visible: !panel.custom && !(modelData.key === "monday" && new Date().getDay() === 0)
            text: modelData.label
            onClicked: panel.chosen(modelData.key)
        }
    }
    Button {
        Layout.fillWidth: true
        visible: !panel.custom
        text: qsTr("Custom date and time…")
        onClicked: panel.custom = true
    }
    Label { visible: panel.custom; text: qsTr("Date (YYYY-MM-DD)") }
    TextField {
        id: dateField
        Layout.fillWidth: true
        visible: panel.custom
        inputMethodHints: Qt.ImhDate
        placeholderText: "YYYY-MM-DD"
        validator: RegularExpressionValidator { regularExpression: /[0-9]{4}-[0-9]{2}-[0-9]{2}/ }
    }
    Label { visible: panel.custom; text: qsTr("Time (HH:MM)") }
    TextField {
        id: timeField
        Layout.fillWidth: true
        visible: panel.custom
        inputMethodHints: Qt.ImhTime
        placeholderText: "HH:MM"
        validator: RegularExpressionValidator { regularExpression: /[0-9]{2}:[0-9]{2}/ }
    }
    Label {
        Layout.fillWidth: true
        visible: panel.error.length > 0
        text: panel.error
        color: MobileTheme.primaryText
        wrapMode: Text.Wrap
    }
    RowLayout {
        Layout.fillWidth: true
        Button { text: qsTr("Cancel"); onClicked: panel.cancelled() }
        Item { Layout.fillWidth: true }
        Button {
            visible: panel.custom
            enabled: dateField.acceptableInput && timeField.acceptableInput
            text: qsTr("Apply")
            onClicked: panel.chosen(dateField.text + "T" + timeField.text)
        }
    }
}
