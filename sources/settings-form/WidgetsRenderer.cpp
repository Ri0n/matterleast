// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "WidgetsRenderer.h"
#include "SettingsForm.h"

#include <QCheckBox>
#include <QRadioButton>
#include <QButtonGroup>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QSlider>
#include <QtMath>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QVBoxLayout>
#include <QEvent>
#include <QStyle>
#include <QVector>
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

// Native group boxes need separate layouts, but their editor columns belong
// to the page, not to the individual group. Recompute natural widths when
// Qt invalidates the layout (including live font and style changes).
class SettingsPage final : public QWidget {
public:
    using QWidget::QWidget;

    QVector<QGridLayout*> grids;
    QVector<QWidget*> titles;
    QVector<QSpinBox*> integers;
    QVector<QWidget*> wideEditors;
    struct FontRow {
        QSpinBox* size;
        QSlider* slider;
        QHBoxLayout* layout;
        QSpacerItem* suffix;
    };
    QVector<FontRow> fontRows;

    void alignColumns()
    {
        int titleWidth = 0, integerWidth = 0;
        for (const auto* title : titles)
            titleWidth = qMax(titleWidth, title->sizeHint().width());
        for (const auto* edit : integers)
            integerWidth = qMax(integerWidth, edit->sizeHint().width());

        const auto spacing = style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing, nullptr, this);
        const int gap = spacing >= 0 ? spacing : 6;
        int left = 0, right = 0;
        for (const auto* grid : grids) {
            if (qobject_cast<QGroupBox*>(grid->parentWidget())) {
                const auto frame = grid->parentWidget()->contentsMargins();
                const auto margin = grid->contentsMargins();
                left = qMax(left, frame.left() + margin.left());
                right = qMax(right, frame.right() + margin.right());
            }
        }
        for (auto* grid : grids) {
            if (!qobject_cast<QGroupBox*>(grid->parentWidget()))
                grid->setContentsMargins(left, 0, right, 0);
            // These setters invalidate the grid even for identical values,
            // which can post another LayoutRequest from this handler.
            if (grid->horizontalSpacing() != gap)
                grid->setHorizontalSpacing(gap);
            if (grid->columnMinimumWidth(0) != titleWidth)
                grid->setColumnMinimumWidth(0, titleWidth);
        }
        for (auto* edit : integers) {
            if (edit->minimumWidth() != integerWidth)
                edit->setMinimumWidth(integerWidth);
        }

        const int digit = qMax(1, fontMetrics().horizontalAdvance(QLatin1Char('0')));
        const int editorWidth = 48 * digit;
        const int available = qMin(editorWidth,
            qMax(0, contentsRect().width() - left - right - titleWidth - gap));
        int sizeWidth = 0;
        for (const auto& row : fontRows) {
            if (row.size)
                sizeWidth = qMax(sizeWidth, row.size->sizeHint().width());
        }
        for (const auto& row : fontRows) {
            // Prefer a long slider, but reserve room for the font name.
            // No slider or spacer may establish a minimum page width.
            const int innerGap = qMax(0, row.layout->spacing());
            const int sliderWidth = qMin(18 * digit,
                qMax(0, (available - sizeWidth - 2 * innerGap) / 2));
            if (row.size) {
                if (row.size->minimumWidth() != sizeWidth || row.size->maximumWidth() != sizeWidth)
                    row.size->setFixedWidth(sizeWidth);
                if (row.slider->maximumWidth() != sliderWidth)
                    row.slider->setMaximumWidth(sliderWidth);
            } else if (row.suffix) {
                const int width = sizeWidth ? sizeWidth + sliderWidth + 2 * innerGap : 0;
                if (row.suffix->sizeHint().width() != width) {
                    row.suffix->changeSize(width, 0, QSizePolicy::Maximum, QSizePolicy::Minimum);
                    row.layout->invalidate();
                }
            }
        }

        // The common editor width is a cap, never a minimum.
        for (auto* edit : wideEditors) {
            if (edit->maximumWidth() != editorWidth)
                edit->setMaximumWidth(editorWidth);
        }
    }

protected:
    bool event(QEvent* event) override
    {
        const bool result = QWidget::event(event);
        if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize)
            alignColumns();
        return result;
    }
};

}

QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent)
{
    auto* panel = new SettingsPage(parent);
    auto* sections = new QVBoxLayout(panel);
    sections->setContentsMargins(0, 0, 0, 0);
    // Keep descriptor order, including the ungrouped beginning of Appearance.
    QVariantList fields;
    for (const auto& entry : form.fields()) {
        if (!entry.toMap().value("hidden").toBool()
            && entry.toMap().value("page").toString() == page)
            fields.append(entry);
    }
    QGridLayout* rows = nullptr;
    QString group;
    int index = 0;
    for (const auto& entry : fields) {
        const auto descriptor = entry.toMap();
        const auto key = descriptor.value("key").toString();
        const auto title = descriptor.value("title").toString();
        const auto type = descriptor.value("type").toString();
        const auto section = descriptor.value("group").toString();
        if (!rows || section != group) {
            group = section;
            // Do not frame a whole page containing only one option.
            // On a multi-field page even a one-field named section may
            // distinguish a real subsystem (e.g. attachment vs post cache).
            QWidget* container = !group.isEmpty() && fields.size() > 1
                ? static_cast<QWidget*>(new QGroupBox(group, panel))
                : new QWidget(panel);
            rows = new QGridLayout(container);
            if (!qobject_cast<QGroupBox*>(container))
                rows->setContentsMargins(0, 0, 0, 0);
            rows->setColumnStretch(1, 1);
            sections->addWidget(container);
            panel->grids.append(rows);
            index = 0;
        }
        QWidget* control = nullptr;
        QCheckBox* choiceCheck = nullptr;
        const auto presentation = descriptor.value("presentation").toString();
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
            panel->integers.append(edit);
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
        } else if (type == QLatin1String("choice") && presentation == QLatin1String("radio")) {
            auto* cell = new QWidget(panel);
            auto* line = new QHBoxLayout(cell);
            line->setContentsMargins(0, 0, 0, 0);
            auto* buttons = new QButtonGroup(cell);
            buttons->setExclusive(true);
            for (const auto& choice : form.choices(key)) {
                const auto item = choice.toMap();
                const auto value = item.value("value");
                auto* radio = new QRadioButton(item.value("title").toString(), cell);
                radio->setProperty("choiceValue", value);
                buttons->addButton(radio);
                line->addWidget(radio);
                QObject::connect(radio, &QRadioButton::clicked, radio, [&form, key, value, buttons] {
                    if (!form.setValue(key, value)) {
                        for (auto* button : buttons->buttons())
                            if (button->property("choiceValue") == form.values().value(key))
                                button->setChecked(true);
                    }
                });
            }
            const auto sync = [&form, key, buttons] {
                for (auto* button : buttons->buttons()) {
                    const QSignalBlocker blocker(button);
                    button->setChecked(button->property("choiceValue") == form.values().value(key));
                }
            };
            QObject::connect(&form, &Form::valuesChanged, cell, sync);
            sync();
            line->addStretch(1);
            control = cell;
        } else if (type == QLatin1String("choice")) {
            auto* edit = new QComboBox(panel);
            const bool optional = presentation == QLatin1String("optionalChoice");
            if (optional)
                choiceCheck = new QCheckBox(title, panel);
            auto* check = choiceCheck;
            edit->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            edit->setMinimumContentsLength(12);
            const auto populate = [&form, key, edit, optional] {
                const QSignalBlocker blocker(edit);
                const auto previous = edit->currentData();
                edit->clear();
                for (const auto& choice : form.choices(key)) {
                    const auto item = choice.toMap();
                    if (optional && item.value("value").toString().isEmpty())
                        continue;
                    edit->addItem(item.value("title").toString(), item.value("value"));
                }
                int selected = edit->findData(form.values().value(key));
                if (optional && selected < 0)
                    selected = qMax(0, edit->findData(previous));
                edit->setCurrentIndex(selected);
            };
            populate();
            QObject::connect(&form, &Form::fieldsChanged, edit, populate);
            const auto sync = [&form, key, edit, check] {
                const QSignalBlocker blocker(edit);
                const auto value = form.values().value(key);
                if (check) {
                    const QSignalBlocker checkBlock(check);
                    check->setChecked(!value.toString().isEmpty());
                    edit->setEnabled(form.enabled(key) && check->isChecked());
                    // While unchecked keep the last local choice, but do not
                    // persist it. Rechecking can restore it in this session.
                    if (check->isChecked())
                        edit->setCurrentIndex(edit->findData(value));
                } else {
                    edit->setCurrentIndex(edit->findData(value));
                }
                edit->setToolTip(edit->currentText());
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, qOverload<int>(&QComboBox::currentIndexChanged), edit,
                [&form, key, edit, check, sync](int) {
                    if (check && !check->isChecked()) return;
                    if (!form.setValue(key, edit->currentData())) sync();
                });
            if (check) {
                check->setObjectName(descriptor.value("objectName", key).toString() + QStringLiteral("Override"));
                QObject::connect(check, &QCheckBox::toggled, edit, [&form, key, edit, sync](bool checked) {
                    if (!form.setValue(key, checked ? edit->currentData() : QVariant(QStringLiteral(""))))
                        sync();
                });
            }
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
            family->setMinimumContentsLength(6);
            family->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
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
                size->setAccessibleName(title);
                slider->setAccessibleName(title);
                fontLayout->addWidget(size);
                slider->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                fontLayout->addWidget(slider, 1);
            }
            QSpacerItem* suffix = nullptr;
            if (familyOnly) {
                suffix = new QSpacerItem(0, 0, QSizePolicy::Maximum, QSizePolicy::Minimum);
                fontLayout->addItem(suffix);
            }
            panel->fontRows.append({size, slider, fontLayout, suffix});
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
        QLabel* label = boolean || choiceCheck ? nullptr : plainLabel(title, panel);
        if (label) {
            label->setBuddy(control);
            panel->titles.append(label);
        }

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
            rows->addWidget(label, index, 0, Qt::AlignVCenter);
        if (choiceCheck) {
            panel->titles.append(choiceCheck);
            rows->addWidget(choiceCheck, index, 0, Qt::AlignVCenter);
        }
        // A trailing stretch absorbs surplus width, not the editors. All
        // wide fields share the page's cap; standalone numbers stay compact.
        const bool wide = type == QLatin1String("string")
            || (type == QLatin1String("choice") && presentation != QLatin1String("radio"))
            || type == QLatin1String("font") || type == QLatin1String("fontFamily");
        if (wide) {
            // Ignore content-derived horizontal hints; the real layout
            // budget and common cap determine the width of every editor.
            controlCell->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            panel->wideEditors.append(controlCell);
            auto* cell = new QWidget(panel);
            auto* line = new QHBoxLayout(cell);
            line->setContentsMargins(0, 0, 0, 0);
            line->setSpacing(0);
            line->addWidget(controlCell, 1);
            line->addStretch();
            controlCell = cell;
        }
        rows->addWidget(controlCell, index++, boolean ? 0 : 1, 1, boolean ? 2 : 1,
                        wide || presentation == QLatin1String("radio")
                            ? Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
        const bool hideWhenDisabled = descriptor.value("hideWhenDisabled").toBool();
        const auto syncEnabled = [&form, key, control, controlCell, label, help, choiceCheck, hideWhenDisabled] {
            const bool enabled = form.enabled(key);
            control->setEnabled(enabled && (!choiceCheck || choiceCheck->isChecked()));
            if (choiceCheck)
                choiceCheck->setEnabled(enabled);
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
    sections->addStretch(1);
    panel->alignColumns();
    QObject::connect(&form, &Form::valuesChanged, panel, [panel] { panel->alignColumns(); });
    return panel;
}

} // namespace SettingsForm
