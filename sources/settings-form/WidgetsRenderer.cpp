// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "WidgetsRenderer.h"
#include "SettingsForm.h"

#include <QCheckBox>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QSlider>
#include <QtMath>
#include <QComboBox>
#include <QGridLayout>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolTip>

namespace SettingsForm {
namespace {
QLabel* plainLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    // Field titles are short, single-line labels, not descriptions. With
    // wrapping enabled the stretched editor column can reduce them to the
    // width of the longest word even when there is ample horizontal space.
    label->setWordWrap(false);
    label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return label;
}

}

QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent)
{
    auto* panel = new QWidget(parent);
    // One grid per page: all labels and controls share the same columns.
    // A dedicated final row absorbs extra height, not individual fields.
    auto* rows = new QGridLayout(panel);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setColumnStretch(1, 1);
    QString group;
    int index = 0;
    for (const auto& entry : form.fields()) {
        const auto descriptor = entry.toMap();
        if (descriptor.value("page").toString() != page)
            continue;
        const auto key = descriptor.value("key").toString();
        const auto title = descriptor.value("title").toString();
        const auto type = descriptor.value("type").toString();
        const auto section = descriptor.value("group").toString();
        if (section != group) {
            group = section;
            if (!group.isEmpty()) {
                auto* heading = plainLabel(group, panel);
                auto font = heading->font();
                font.setBold(true);
                heading->setFont(font);
                if (index)
                    rows->setRowMinimumHeight(index++, qMax(2, panel->fontMetrics().height() / 3));
                rows->addWidget(heading, index++, 0, 1, 2);
            }
        }
        QWidget* control = nullptr;
        if (type == QLatin1String("boolean")) {
            auto* edit = new QCheckBox(title, panel);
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
            auto* edit = new QSpinBox(panel);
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
            auto* edit = new QComboBox(panel);
            for (const auto& choice : descriptor.value("choices").toList()) {
                const auto item = choice.toMap();
                edit->addItem(item.value("title").toString(), item.value("value"));
            }
            const auto sync = [&form, key, edit] {
                const QSignalBlocker blocker(edit);
                edit->setCurrentIndex(edit->findData(form.values().value(key)));
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, qOverload<int>(&QComboBox::currentIndexChanged), edit, [&form, key, edit, sync](int) {
                if (!form.setValue(key, edit->currentData())) sync();
            });
            sync();
            control = edit;
        } else if (type == QLatin1String("font") || type == QLatin1String("fontFamily")) {
            const bool familyOnly = type == QLatin1String("fontFamily");
            const auto name = descriptor.value("objectName", key).toString();
            auto* editors = new QWidget(panel);
            auto* fontLayout = new QHBoxLayout(editors);
            fontLayout->setContentsMargins(0, 0, 0, 0);
            auto* family = new QFontComboBox(editors);
            family->setObjectName(familyOnly ? name : name + QStringLiteral("FontFamily"));
            family->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            family->setMinimumContentsLength(14);
            if (descriptor.value("monospaced").toBool())
                family->setFontFilters(QFontComboBox::MonospacedFonts);
            fontLayout->addWidget(family, 1);
            const auto readFont = [&form, key, familyOnly, panel] {
                const auto stored = form.values().value(key).toString();
                QFont result = familyOnly ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : panel->font();
                if (familyOnly) {
                    if (!stored.isEmpty()) result.setFamily(stored);
                } else {
                    QFont parsed;
                    if (!stored.isEmpty() && parsed.fromString(stored)) result = parsed;
                }
                return result;
            };
            auto* size = familyOnly ? nullptr : new QSpinBox(editors);
            auto* slider = familyOnly ? nullptr : new QSlider(Qt::Horizontal, editors);
            if (size) {
                size->setObjectName(name + QStringLiteral("FontSize"));
                size->setRange(8, 30);
                size->setSuffix(QObject::tr(" pt"));
                size->setKeyboardTracking(false);
                slider->setObjectName(name + QStringLiteral("FontSizeSlider"));
                slider->setPageStep(2);
                slider->setMaximumWidth(120);
                size->setAccessibleName(title);
                slider->setAccessibleName(title);
                fontLayout->addWidget(size);
                fontLayout->addWidget(slider);
            }
            const auto sync = [family, size, slider, readFont] {
                const auto font = readFont();
                const QSignalBlocker familyBlock(family);
                family->setCurrentFont(font);
                if (size) {
                    const QSignalBlocker sizeBlock(size);
                    const QSignalBlocker sliderBlock(slider);
                    const auto points = font.pointSizeF() > 0 ? font.pointSizeF() : QFontInfo(font).pointSizeF();
                    const int rounded = qMax(1, qRound(points > 0 ? points : 10.0));
                    size->setRange(qMin(size->minimum(), rounded), qMax(size->maximum(), rounded));
                    slider->setRange(size->minimum(), size->maximum());
                    size->setValue(rounded);
                    slider->setValue(rounded);
                }
            };
            QObject::connect(&form, &Form::valuesChanged, editors, sync);
            QObject::connect(family, &QFontComboBox::currentFontChanged, editors,
                [&form, key, familyOnly, size, readFont, sync](const QFont& selected) {
                    auto next = readFont();
                    next.setFamily(selected.family());
                    if (size) next.setPointSize(size->value());
                    if (!form.setValue(key, familyOnly ? selected.family() : next.toString())) sync();
                });
            if (size) {
                QObject::connect(size, qOverload<int>(&QSpinBox::valueChanged), editors,
                    [&form, key, readFont, sync](int points) {
                        auto next = readFont();
                        next.setPointSize(points);
                        if (!form.setValue(key, next.toString())) sync();
                    });
                QObject::connect(slider, &QSlider::valueChanged, size, &QSpinBox::setValue);
            }
            sync();
            control = editors;
        } else if (type == QLatin1String("string")) {
            auto* edit = new QLineEdit(panel);
            const auto sync = [&form, key, edit] {
                const QSignalBlocker blocker(edit);
                if (edit->text() != form.values().value(key).toString())
                    edit->setText(form.values().value(key).toString());
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, &QLineEdit::textChanged, edit, [&form, key, sync](const QString& value) {
                if (!form.setValue(key, value)) sync();
            });
            sync();
            const auto browse = descriptor.value("browse").toString();
            if (browse == QLatin1String("file") || browse == QLatin1String("directory")) {
                auto* pathRow = new QWidget(panel);
                auto* pathLayout = new QHBoxLayout(pathRow);
                pathLayout->setContentsMargins(0, 0, 0, 0);
                pathLayout->addWidget(edit, 1);
                auto* button = new QPushButton(QObject::tr("Browse…"), pathRow);
                pathLayout->addWidget(button);
                QObject::connect(button, &QPushButton::clicked, edit, [&form, key, edit, browse, title] {
                    const auto path = browse == QLatin1String("directory")
                        ? QFileDialog::getExistingDirectory(edit, title, edit->text())
                        : QFileDialog::getOpenFileName(edit, title, edit->text());
                    if (!path.isEmpty())
                        form.setValue(key, path);
                });
                edit->setObjectName(descriptor.value("objectName", key).toString());
                control = pathRow;
            } else {
                control = edit;
            }
        }
        if (!control) {
            continue;
        }
        if (type != QLatin1String("font") && type != QLatin1String("fontFamily")
            && !(type == QLatin1String("string") && descriptor.contains("browse")))
            control->setObjectName(descriptor.value("objectName", key).toString());
        const bool boolean = type == QLatin1String("boolean");
        QLabel* label = boolean ? nullptr : plainLabel(title, panel);
        if (label)
            label->setBuddy(control);

        QWidget* controlCell = control;
        const auto description = descriptor.value("description").toString();
        QLabel* help = nullptr;
        if (!description.isEmpty()) {
            // Embed the info affordance in the existing title label. Only a
            // checkbox needs a separate label because it cannot render HTML.
            help = label ? label : plainLabel(QString(), panel);
            help->setObjectName(descriptor.value("objectName", key).toString()
                                + QStringLiteral("Help"));
            help->setTextFormat(Qt::RichText);
            help->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            help->setOpenExternalLinks(false);
            const QString icon = QStringLiteral("<a href=\"help\" style=\"text-decoration:none\">&#9432;</a>");
            help->setText(label ? title.toHtmlEscaped() + QStringLiteral("&nbsp;") + icon : icon);
            help->setAccessibleName(label ? title : QObject::tr("Help: %1").arg(title));
            help->setAccessibleDescription(description);
            const auto tooltip = QStringLiteral("<p>%1</p>").arg(description.toHtmlEscaped()
                .replace(QLatin1Char('\n'), QStringLiteral("<br>")));
            help->setToolTip(tooltip);
            QObject::connect(help, &QLabel::linkActivated, help, [help](const QString&) {
                QToolTip::showText(help->mapToGlobal(QPoint(0, help->height())),
                                   help->toolTip(), help);
            });
            if (boolean) {
                auto* cell = new QWidget(panel);
                auto* line = new QHBoxLayout(cell);
                line->setContentsMargins(0, 0, 0, 0);
                line->setSpacing(qMax(2, panel->fontMetrics().height() / 4));
                line->addWidget(control);
                line->addWidget(help, 0, Qt::AlignVCenter);
                controlCell = cell;
            }
        }
        if (label)
            rows->addWidget(label, index, 0, Qt::AlignTop);
        // Short values do not need a full-width editor; paths remain stretchy.
        const bool stretchControl = type == QLatin1String("string");
        rows->addWidget(controlCell, index++, boolean ? 0 : 1, 1, boolean ? 2 : 1,
                        stretchControl ? Qt::AlignTop : Qt::AlignLeft | Qt::AlignTop);
        const bool hideWhenDisabled = descriptor.value("hideWhenDisabled").toBool();
        const auto syncEnabled = [&form, key, control, controlCell, label, help, hideWhenDisabled] {
            const bool enabled = form.enabled(key);
            control->setEnabled(enabled);
            // Keep contextual help available even when its field is disabled.
            if (label)
                label->setEnabled(enabled || help);
            if (hideWhenDisabled) {
                controlCell->setVisible(enabled);
                if (label)
                    label->setVisible(enabled);
            }
        };
        QObject::connect(&form, &Form::valuesChanged, control, syncEnabled);
        syncEnabled();
    }
    rows->setRowStretch(index, 1);
    return panel;
}

} // namespace SettingsForm
