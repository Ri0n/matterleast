// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: view
    required property var form
    spacing: 8
    Repeater {
        model: view.form.fields
        delegate: ColumnLayout {
            id: row
            required property var modelData
            required property int index
            readonly property var field: modelData
            readonly property var values: view.form.values
            readonly property var currentValue: values[field.key]
            readonly property string section: String(field.group || field.pageTitle || "")
            readonly property var previous: index > 0 ? view.form.fields[index - 1] : ({})
            Layout.fillWidth: true
            spacing: 4
            Label {
                Layout.fillWidth: true
                visible: row.section.length > 0
                    && (row.field.page !== row.previous.page || row.field.group !== row.previous.group)
                text: row.section
                font.bold: true
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                visible: row.field.type !== "boolean"
                text: row.field.title + (row.field.suffix ? " (" + String(row.field.suffix).trim() + ")" : "")
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
            }
            Loader {
                Layout.fillWidth: true
                sourceComponent: row.field.type === "boolean" ? toggle
                    : row.field.type === "integer" ? numeric
                    : row.field.type === "choice" ? choice : textField
            }
            Component {
                id: toggle
                Switch {
                    text: row.field.title
                    checked: !!row.currentValue
                    onToggled: if (!view.form.setValue(row.field.key, checked))
                        checked = Qt.binding(function() { return !!row.currentValue })
                }
            }
            Component {
                id: numeric
                SpinBox {
                    from: Number(row.field.minimum)
                    to: row.values ? view.form.maximum(row.field.key) : from
                    stepSize: Math.max(1, Number(row.field.step || 1))
                    value: Number(row.currentValue)
                    editable: true
                    onValueModified: {
                        view.form.setValue(row.field.key, value)
                        value = Qt.binding(function() { return Number(row.currentValue) })
                    }
                }
            }
            Component {
                id: choice
                ColumnLayout {
                    ButtonGroup { id: choices }
                    Repeater {
                        model: row.field.choices
                        RadioButton {
                            required property var modelData
                            Layout.fillWidth: true
                            text: modelData.title
                            ButtonGroup.group: choices
                            checked: row.currentValue === modelData.value
                            onClicked: if (!view.form.setValue(row.field.key, modelData.value))
                                checked = Qt.binding(function() { return row.currentValue === modelData.value })
                        }
                    }
                }
            }
            Component {
                id: textField
                TextField {
                    text: String(row.currentValue || "")
                    onTextEdited: if (!view.form.setValue(row.field.key, text))
                        text = Qt.binding(function() { return String(row.currentValue || "") })
                }
            }
            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: String(row.field.description || "")
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
                opacity: 0.8
            }
        }
    }
}
