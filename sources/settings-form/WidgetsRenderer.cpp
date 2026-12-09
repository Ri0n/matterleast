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
#include <QGroupBox>
#include <QLabel>
#include <QResizeEvent>
#include <QEvent>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace SettingsForm {
namespace {
// A scroll area's outer layouts can otherwise shrink wrapped labels to
// their single-line minimum hint despite the inner grid's height-for-width.
class WrappedLabel final : public QLabel
{
public:
    using QLabel::QLabel;
protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        if (event->oldSize().width() != event->size().width())
            refreshMinimumHeight();
    }
    void changeEvent(QEvent* event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            refreshMinimumHeight();
    }
private:
    void refreshMinimumHeight()
    {
        if (width() > 0) {
            const int height = heightForWidth(width());
            if (height > 0 && (minimumHeight() != height || maximumHeight() != height))
                setFixedHeight(height);
        }
    }
};

QLabel* plainLabel(const QString& text, QWidget* parent)
{
    auto* label = new WrappedLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    auto policy = label->sizePolicy();
    policy.setVerticalPolicy(QSizePolicy::Maximum);
    label->setSizePolicy(policy);
    return label;
}
}

QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent)
{
    auto* panel = new QWidget(parent);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    QString group;
    QGridLayout* rows = nullptr;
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
                rows = new QGridLayout;
                layout->addLayout(rows);
            } else {
                auto* box = new QGroupBox(group, panel);
                // The page's trailing stretch owns spare height, not groups.
                box->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
                rows = new QGridLayout(box);
                layout->addWidget(box);
            }
            rows->setColumnStretch(1, 1);
        }
        auto* row = new QWidget(panel);
        row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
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
            QObject::connect(edit, qOverload<int>(&QComboBox::currentIndexChanged), edit, [&form, key, edit, sync](int) {
                if (!form.setValue(key, edit->currentData())) sync();
            });
            sync();
            control = edit;
        } else if (type == QLatin1String("font") || type == QLatin1String("fontFamily")) {
            const bool familyOnly = type == QLatin1String("fontFamily");
            const auto name = descriptor.value("objectName", key).toString();
            auto* editors = new QWidget(row);
            auto* fontLayout = new QHBoxLayout(editors);
            fontLayout->setContentsMargins(0, 0, 0, 0);
            auto* family = new QFontComboBox(editors);
            family->setObjectName(familyOnly ? name : name + QStringLiteral("FontFamily"));
            family->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            family->setMinimumContentsLength(14);
            if (descriptor.value("monospaced").toBool())
                family->setFontFilters(QFontComboBox::MonospacedFonts);
            fontLayout->addWidget(family, 1);
            const auto readFont = [&form, key, familyOnly, row] {
                const auto stored = form.values().value(key).toString();
                QFont result = familyOnly ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : row->font();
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
            auto* edit = new QLineEdit(row);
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
                auto* pathRow = new QWidget(row);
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
            delete row;
            continue;
        }
        if (type != QLatin1String("font") && type != QLatin1String("fontFamily")
            && !(type == QLatin1String("string") && descriptor.contains("browse")))
            control->setObjectName(descriptor.value("objectName", key).toString());
        rowLayout->addWidget(control);
        const bool boolean = type == QLatin1String("boolean");
        const int index = rows->count() ? rows->rowCount() : 0;
        QLabel* label = boolean ? nullptr : plainLabel(title, panel);
        if (label) {
            label->setBuddy(control);
            rows->addWidget(label, index, 0, Qt::AlignTop);
        }
        rows->addWidget(row, index, boolean ? 0 : 1, 1, boolean ? 2 : 1);
        const auto description = descriptor.value("description").toString();
        QLabel* help = description.isEmpty() ? nullptr : plainLabel(description, panel);
        if (help) {
            // Keep wrapped descriptions as direct grid items. A nested
            // QWidget in a QFormLayout field can lose height-for-width when
            // the dialog or interface font changes.
            // Preserve QLabel's height-for-width bit set by setWordWrap().
            // WrappedLabel also caps the row at the actual wrapped height.
            auto policy = help->sizePolicy();
            policy.setHorizontalPolicy(QSizePolicy::Expanding);
            help->setSizePolicy(policy);
            rows->addWidget(help, index + 1, boolean ? 0 : 1, 1, boolean ? 2 : 1);
        }
        const auto syncEnabled = [&form, key, row, label, help] {
            const bool enabled = form.enabled(key);
            row->setEnabled(enabled);
            if (label) label->setEnabled(enabled);
            if (help) help->setEnabled(enabled);
        };
        QObject::connect(&form, &Form::valuesChanged, row, syncEnabled);
        syncEnabled();
    }
    layout->addStretch(1);
    return panel;
}

} // namespace SettingsForm
