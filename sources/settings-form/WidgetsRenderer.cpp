// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "WidgetsRenderer.h"
#include "SettingsForm.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace SettingsForm {
namespace {
QLabel* plainLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}
}

QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent)
{
    auto* panel = new QWidget(parent);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    QString group;
    QFormLayout* rows = nullptr;
    for (const auto& entry : form.fields()) {
        const auto descriptor = entry.toMap();
        if (descriptor.value("page").toString() != page)
            continue;
        const auto key = descriptor.value("key").toString();
        const auto title = descriptor.value("title").toString();
        const auto type = descriptor.value("type").toString();
        const auto section = descriptor.value("group").toString();
        if (!rows || section != group) {
            group = section;
            if (group.isEmpty()) {
                rows = new QFormLayout;
                layout->addLayout(rows);
            } else {
                auto* box = new QGroupBox(group, panel);
                rows = new QFormLayout(box);
                layout->addWidget(box);
            }
        }
        auto* row = new QWidget(panel);
        auto* rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        QWidget* control = nullptr;
        if (type == QLatin1String("boolean")) {
            auto* edit = new QCheckBox(title, row);
            const auto sync = [&form, key, edit] {
                const QSignalBlocker blocker(edit);
                edit->setChecked(form.values().value(key).toBool());
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, &QCheckBox::toggled, edit, [&form, key, sync](bool value) {
                if (!form.setValue(key, value)) sync();
            });
            sync();
            control = edit;
        } else if (type == QLatin1String("integer")) {
            auto* edit = new QSpinBox(row);
            edit->setMinimum(descriptor.value("minimum").toInt());
            edit->setSingleStep(qMax(1, descriptor.value("step", 1).toInt()));
            edit->setSuffix(descriptor.value("suffix").toString());
            edit->setAccelerated(true);
            const auto sync = [&form, key, edit] {
                const QSignalBlocker blocker(edit);
                edit->setMaximum(form.maximum(key));
                edit->setValue(form.values().value(key).toInt());
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, qOverload<int>(&QSpinBox::valueChanged), edit, [&form, key, sync](int value) {
                if (!form.setValue(key, value)) sync();
            });
            sync();
            control = edit;
        } else if (type == QLatin1String("choice")) {
            auto* edit = new QComboBox(row);
            for (const auto& choice : descriptor.value("choices").toList()) {
                const auto item = choice.toMap();
                edit->addItem(item.value("title").toString(), item.value("value"));
            }
            const auto sync = [&form, key, edit] {
                const QSignalBlocker blocker(edit);
                edit->setCurrentIndex(edit->findData(form.values().value(key)));
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, qOverload<int>(&QComboBox::activated), edit, [&form, key, edit, sync](int) {
                if (!form.setValue(key, edit->currentData())) sync();
            });
            sync();
            control = edit;
        } else if (type == QLatin1String("string")) {
            auto* edit = new QLineEdit(row);
            const auto sync = [&form, key, edit] {
                if (edit->text() != form.values().value(key).toString())
                    edit->setText(form.values().value(key).toString());
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, &QLineEdit::textEdited, edit, [&form, key, sync](const QString& value) {
                if (!form.setValue(key, value)) sync();
            });
            sync();
            control = edit;
        }
        if (!control) {
            delete row;
            continue;
        }
        control->setObjectName(descriptor.value("objectName", key).toString());
        rowLayout->addWidget(control);
        const auto description = descriptor.value("description").toString();
        if (!description.isEmpty())
            rowLayout->addWidget(plainLabel(description, row));
        if (type == QLatin1String("boolean"))
            rows->addRow(row);
        else
            rows->addRow(plainLabel(title, panel), row);
    }
    layout->addStretch(1);
    return panel;
}

} // namespace SettingsForm
