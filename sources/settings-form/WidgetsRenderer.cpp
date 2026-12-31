// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "WidgetsRenderer.h"
#include "RankedList.h"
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
#include <QFrame>
#include <QGroupBox>
#include <QVBoxLayout>
#include <QEvent>
#include <QStyle>
#include <QStyleOptionGroupBox>
#include <QVector>
#include <QSet>
#include <QHash>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QToolTip>
#include <QTabWidget>
#include <QStringList>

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

void configureHelp(QLabel* help, const QString& title, const QString& description, bool includeTitle)
{
    help->setTextFormat(Qt::RichText);
    help->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    help->setOpenExternalLinks(false);
    const QString icon = QStringLiteral("<a href=\"help\" style=\"text-decoration:none\">&#9432;</a>");
    help->setText(includeTitle ? title.toHtmlEscaped() + QStringLiteral("&nbsp;") + icon : icon);
    help->setAccessibleName(includeTitle ? title : QObject::tr("Help: %1").arg(title));
    help->setAccessibleDescription(description);
    const auto tooltip = QStringLiteral("<p>%1</p>").arg(description.toHtmlEscaped()
        .replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    help->setToolTip(tooltip);
    QObject::connect(help, &QLabel::linkActivated, help, [help](const QString&) {
        QToolTip::showText(help->mapToGlobal(QPoint(0, help->height())),
                           help->toolTip(), help);
    });
}

// Reserve space in the native frame title for the same help link as field labels.
class HelpGroup final : public QGroupBox {
public:
    HelpGroup(const QString& title, const QString& description, const QString& key, QWidget* parent)
        : QGroupBox(title + QStringLiteral("\u2002\u2003"), parent), help(plainLabel({}, this))
    {
        setAccessibleName(title);
        help->setObjectName(key + QStringLiteral("GroupHelp"));
        configureHelp(help, title, description, false);
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QGroupBox::resizeEvent(event);
        positionHelp();
    }

    void changeEvent(QEvent* event) override
    {
        QGroupBox::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange
            || event->type() == QEvent::LayoutDirectionChange)
            positionHelp();
    }

private:
    void positionHelp()
    {
        QStyleOptionGroupBox option;
        initStyleOption(&option);
        const auto rect = style()->subControlRect(QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxLabel, this);
        help->setGeometry(QStyle::alignedRect(layoutDirection(), Qt::AlignRight | Qt::AlignVCenter,
                                             help->sizeHint(), rect));
    }

    QLabel* const help;
};

// Ordinary groups share editor columns; font-only groups use their own
// natural label widths and stretch. Recompute widths on layout, font and
// style changes.
class SettingsPage final : public QWidget {
public:
    using QWidget::QWidget;

    QVector<QGridLayout*> grids;
    QVector<QWidget*> titles;
    QVector<QSpinBox*> integers;
    QVector<QWidget*> wideEditors;
    QVector<QSpinBox*> fontSizes;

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
        int sizeWidth = 0;
        for (auto* size : fontSizes)
            sizeWidth = qMax(sizeWidth, size->sizeHint().width());
        for (auto* size : fontSizes) {
            if (size->minimumWidth() != sizeWidth || size->maximumWidth() != sizeWidth)
                size->setFixedWidth(sizeWidth);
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

static QWidget* renderFields(Form& form, const QVariantList& fields, QWidget* parent, const FieldAction& action)
{
    auto* panel = new SettingsPage(parent);
    auto* sections = new QVBoxLayout(panel);
    sections->setContentsMargins(0, 0, 0, 0);
    // A font-only section has its own label column and uses all available
    // editor space. Long labels in unrelated groups must not squeeze fonts.
    QSet<QString> nonFontGroups;
    QHash<QString, int> groupCounts;
    for (const auto& entry : fields) {
        const auto field = entry.toMap();
        ++groupCounts[field.value("group").toString()];
        const auto type = field.value("type").toString();
        if (type != QLatin1String("font") && type != QLatin1String("fontFamily"))
            nonFontGroups.insert(field.value("group").toString());
    }
    bool expands = false;
    QGridLayout* rows = nullptr;
    QString group;
    int index = 0;
    for (const auto& entry : fields) {
        const auto descriptor = entry.toMap();
        const auto key = descriptor.value("key").toString();
        const auto title = descriptor.value("title").toString();
        const auto type = descriptor.value("type").toString();
        const auto section = descriptor.value("group").toString();
        const bool localColumns = !nonFontGroups.contains(section)
            || descriptor.value("presentation") == QLatin1String("pairedCheck");
        if (!rows || section != group) {
            group = section;
            // A section with a single option needs no enclosing frame.
            const auto description = descriptor.value("groupDescription").toString();
            QWidget* container;
            if (!group.isEmpty() && !description.isEmpty())
                container = new HelpGroup(group, description, key, panel);
            else if (!group.isEmpty() && groupCounts.value(group) > 1
                     && descriptor.value("presentation") != QLatin1String("pairedCheck"))
                container = new QGroupBox(group, panel);
            else
                container = new QWidget(panel);
            rows = new QGridLayout(container);
            if (!qobject_cast<QGroupBox*>(container))
                rows->setContentsMargins(0, 0, 0, 0);
            rows->setColumnStretch(1, 1);
            sections->addWidget(container);
            if (!localColumns)
                panel->grids.append(rows);
            index = 0;
        }
        QWidget* control = nullptr;
        QCheckBox* choiceCheck = nullptr;
        QWidget* focusTarget = nullptr;
        const auto presentation = descriptor.value("presentation").toString();
        if (presentation == QLatin1String("pairedCheck")) {
            if (index != 0) continue;
            QVariantList ranked;
            for (const auto& candidate : fields) {
                const auto field = candidate.toMap();
                if (field.value("group") == section && field.value("presentation") == presentation)
                    ranked.append(field);
            }
            expands = true;
            const auto instructions = QCoreApplication::translate("SettingsForm",
                "Drag the handle to move a group. Drop a category inside a group or between groups. "
                "The first matching group wins. Newest items appear first within a group. "
                "Dividers only draw lines in Activity.")
                + QLatin1Char('\n') + QCoreApplication::translate("SettingsForm",
                    "Alt+Up and Alt+Down move the selected group, divider or category.");
            auto* help = plainLabel({}, panel);
            configureHelp(help, section, instructions, true);
            auto* line = new QHBoxLayout;
            line->addWidget(help);
            line->addStretch();
            const auto tool = [&](const QString& name, const QString& text, const QString& hint) {
                auto* button = new QToolButton(panel);
                button->setObjectName(name);
                button->setToolButtonStyle(Qt::ToolButtonTextOnly);
                button->setAutoRaise(true);
                button->setText(text);
                button->setToolTip(hint);
                line->addWidget(button);
                return button;
            };
            auto* split = tool(QStringLiteral("splitRankedGroup"),
                QCoreApplication::translate("SettingsForm", "New group"),
                QCoreApplication::translate("SettingsForm", "Move to new group"));
            auto* divider = tool(QStringLiteral("toggleRankedDivider"), {}, {});
            auto* reset = tool(QStringLiteral("resetRankedOrder"),
                QCoreApplication::translate("SettingsForm", "Reset"),
                QCoreApplication::translate("SettingsForm", "Restore default groups and dividers"));
            rows->addLayout(line, index++, 0, 1, 2);
            auto* list = new RankedList(form, ranked, panel);
            list->setAccessibleName(section);
            list->setAccessibleDescription(instructions);
            rows->addWidget(list, index++, 0, 1, 2);
            const auto updateActions = [list, split, divider] {
                const bool remove = list->isDivider();
                divider->setText(remove
                    ? QCoreApplication::translate("SettingsForm", "− Divider")
                    : QCoreApplication::translate("SettingsForm", "+ Divider"));
                divider->setToolTip(remove
                    ? QCoreApplication::translate("SettingsForm", "Remove divider")
                    : QCoreApplication::translate("SettingsForm", "Add divider"));
                divider->setAccessibleName(divider->toolTip());
                divider->setEnabled(list->dividerGap() >= 0);
                auto* selected = list->currentItem();
                split->setEnabled(selected && selected->parent() && selected->parent()->childCount() > 1);
            };
            QObject::connect(list, &QTreeWidget::currentItemChanged, split, updateActions);
            QObject::connect(divider, &QToolButton::clicked, list, &RankedList::toggleDivider);
            QObject::connect(split, &QToolButton::clicked, list, &RankedList::separate);
            QObject::connect(reset, &QToolButton::clicked, list, &RankedList::resetRanks);
            updateActions();
            continue;
        }
        if (type == QLatin1String("choice") && presentation == QLatin1String("dependentChecks")) {
            // Three ordered choice values (0/1/2): neither, first only,
            // both. A section of these fields shares two checkbox columns.
            const auto titles = descriptor.value("checkTitles").toStringList();
            const bool secondAvailable = descriptor.value("secondCheckAvailable", true).toBool();
            const auto unavailable = descriptor.value("secondCheckUnavailableDescription").toString();
            if (index == 0) {
                rows->setColumnStretch(1, 0);
                rows->setColumnStretch(3, 1);
                for (int column = 0; column < 2; ++column) {
                    auto* heading = plainLabel(titles.value(column), panel);
                    if (column == 1 && !secondAvailable) {
                        heading->setToolTip(unavailable);
                        heading->setAccessibleDescription(unavailable);
                    }
                    rows->addWidget(heading, index, column + 1, Qt::AlignHCenter);
                }
                ++index;
            }
            auto* label = plainLabel(title, panel);
            if (!localColumns) panel->titles.append(label);
            const auto name = descriptor.value("objectName", key).toString();
            auto* first = new QCheckBox(panel);
            auto* second = new QCheckBox(panel);
            label->setBuddy(first);
            first->setObjectName(name + QStringLiteral("/first"));
            second->setObjectName(name + QStringLiteral("/second"));
            first->setAccessibleName(title + QStringLiteral(": ") + titles.value(0));
            second->setAccessibleName(title + QStringLiteral(": ") + titles.value(1));
            if (!secondAvailable) {
                second->setToolTip(unavailable);
                second->setAccessibleDescription(unavailable);
            }
            rows->addWidget(label, index, 0, Qt::AlignVCenter);
            rows->addWidget(first, index, 1, Qt::AlignCenter);
            rows->addWidget(second, index++, 2, Qt::AlignCenter);
            const auto sync = [&form, key, first, second, secondAvailable, label] {
                const QSignalBlocker firstBlock(first), secondBlock(second);
                const int value = form.values().value(key).toInt();
                const bool enabled = form.enabled(key);
                first->setChecked(value > 0);
                second->setChecked(value == 2);
                first->setEnabled(enabled);
                second->setEnabled(enabled && secondAvailable && value > 0);
                label->setEnabled(enabled);
            };
            QObject::connect(&form, &Form::valuesChanged, first, sync);
            QObject::connect(first, &QCheckBox::toggled, first, [&form, key, sync, secondAvailable](bool checked) {
                if (!form.setValue(key, checked ? (secondAvailable ? 1 : 2) : 0)) sync();
            });
            QObject::connect(second, &QCheckBox::toggled, second, [&form, key, sync](bool checked) {
                if (!form.setValue(key, checked ? 2 : 1)) sync();
            });
            sync();
            continue;
        } else if (type == QLatin1String("boolean")) {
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
        } else if (type == QLatin1String("integer") && presentation == QLatin1String("slider")) {
            auto* cell = new QWidget(panel);
            auto* line = new QHBoxLayout(cell);
            line->setContentsMargins(0, 0, 0, 0);
            auto* edit = new QSlider(Qt::Horizontal, cell);
            auto* value = new QLabel(cell);
            const auto name = descriptor.value("objectName", key).toString();
            const auto suffix = descriptor.value("suffix").toString();
            edit->setObjectName(name + QStringLiteral("Slider"));
            edit->setAccessibleName(title);
            edit->setMinimum(descriptor.value("minimum").toInt());
            edit->setSingleStep(qMax(1, descriptor.value("step", 1).toInt()));
            value->setObjectName(name + QStringLiteral("Value"));
            value->setTextFormat(Qt::PlainText);
            value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            line->addWidget(edit, 1);
            line->addWidget(value);
            const auto sync = [&form, key, edit, value, suffix] {
                const QSignalBlocker blocker(edit);
                edit->setMaximum(form.maximum(key));
                edit->setValue(form.values().value(key).toInt());
                // Reserve space for the endpoints so that the handle's
                // track does not shift as the displayed number changes.
                const auto metrics = value->fontMetrics();
                const int width = qMax(metrics.horizontalAdvance(QString::number(edit->minimum()) + suffix),
                                       metrics.horizontalAdvance(QString::number(edit->maximum()) + suffix));
                value->setMinimumWidth(width);
                value->setText(QString::number(edit->value()) + suffix);
            };
            QObject::connect(&form, &Form::valuesChanged, cell, sync);
            QObject::connect(edit, &QSlider::valueChanged, cell, [&form, key, sync](int number) {
                if (!form.setValue(key, number)) sync();
            });
            sync();
            focusTarget = edit;
            control = cell;
        } else if (type == QLatin1String("integer")) {
            auto* edit = new QSpinBox(panel);
            edit->setMinimum(descriptor.value("minimum").toInt());
            edit->setSingleStep(qMax(1, descriptor.value("step", 1).toInt()));
            edit->setSuffix(descriptor.value("suffix").toString());
            edit->setAccelerated(true);
            QSlider* slider = nullptr;
            control = edit;
            if (presentation == QLatin1String("spinSlider")) {
                auto* cell = new QWidget(panel);
                auto* line = new QHBoxLayout(cell);
                line->setContentsMargins(0, 0, 0, 0);
                const auto name = descriptor.value("objectName", key).toString();
                edit->setObjectName(name + QStringLiteral("Value"));
                edit->setAccessibleName(title);
                edit->setKeyboardTracking(false);
                line->addWidget(edit);
                slider = new QSlider(Qt::Horizontal, cell);
                slider->setObjectName(name + QStringLiteral("Slider"));
                slider->setAccessibleName(title);
                slider->setSingleStep(edit->singleStep());
                slider->setPageStep(2);
                slider->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                line->addWidget(slider, 1);
                QObject::connect(slider, &QSlider::valueChanged, edit, &QSpinBox::setValue);
                focusTarget = edit;
                control = cell;
            } else {
                panel->integers.append(edit);
            }
            const auto sync = [&form, key, edit, slider] {
                const QSignalBlocker blocker(edit);
                edit->setMaximum(form.maximum(key));
                edit->setValue(form.values().value(key).toInt());
                if (slider) {
                    const QSignalBlocker sliderBlock(slider);
                    slider->setRange(edit->minimum(), edit->maximum());
                    slider->setValue(edit->value());
                }
            };
            QObject::connect(&form, &Form::valuesChanged, edit, sync);
            QObject::connect(edit, qOverload<int>(&QSpinBox::valueChanged), edit, [&form, key, sync](int value) {
                if (!form.setValue(key, value)) sync();
            });
            sync();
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
            const bool dynamicDefaultTitle = descriptor.contains("forcedDefaultTitle");
            const auto sync = [&form, key, edit, check, dynamicDefaultTitle] {
                const QSignalBlocker blocker(edit);
                // A mode-dependent default label changes without changing the stored value.
                if (dynamicDefaultTitle) {
                    for (const auto& choice : form.choices(key)) {
                        const auto item = choice.toMap();
                        const int index = edit->findData(item.value("value"));
                        if (index >= 0 && edit->itemText(index) != item.value("title").toString())
                            edit->setItemText(index, item.value("title").toString());
                    }
                }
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
            fontLayout->addWidget(family, 2);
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
                panel->fontSizes.append(size);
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
            edit->setReadOnly(descriptor.value("readOnly").toBool());
            edit->setPlaceholderText(descriptor.value("placeholder").toString());
            focusTarget = edit;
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
                QObject::connect(button, &QPushButton::clicked, edit, [&form, key, edit, browse, title, filter = descriptor.value("fileFilter").toString()] {
                    const auto path = browse == QLatin1String("directory")
                        ? QFileDialog::getExistingDirectory(edit, title, edit->text())
                        : QFileDialog::getOpenFileName(edit, title, edit->text(), filter);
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
            label->setBuddy(focusTarget ? focusTarget : control);
            if (!localColumns)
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
            configureHelp(help, title, description, label != nullptr);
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
        const auto actionTitle = descriptor.value("actionTitle").toString();
        if (action && !actionTitle.isEmpty()) {
            auto* cell = new QWidget(panel);
            auto* line = new QHBoxLayout(cell);
            line->setContentsMargins(0, 0, 0, 0);
            auto* button = new QPushButton(actionTitle, cell);
            button->setAccessibleName(actionTitle + QLatin1Char(' ') + title);
            button->setObjectName(key + QStringLiteral("/action"));
            line->addWidget(controlCell, 1);
            line->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, button, [action, key] { action(key); });
            controlCell = cell;
        }
        // Long radio groups need the whole row at the default dialog width.
        const bool stackedRadios = presentation == QLatin1String("radio")
            && form.choices(key).size() >= 4;
        if (stackedRadios && label)
            rows->addWidget(label, index++, 0, 1, 2, Qt::AlignVCenter);
        else if (label)
            rows->addWidget(label, index, 0, Qt::AlignVCenter);
        if (choiceCheck) {
            panel->titles.append(choiceCheck);
            rows->addWidget(choiceCheck, index, 0, Qt::AlignVCenter);
        }
        // A trailing stretch absorbs surplus width, not the editors. All
        // wide fields share the page's cap; standalone numbers stay compact.
        const bool fontEditor = type == QLatin1String("font") || type == QLatin1String("fontFamily");
        const bool wide = type == QLatin1String("string")
            || (type == QLatin1String("integer") && (presentation == QLatin1String("slider")
                                                      || presentation == QLatin1String("spinSlider")))
            || (type == QLatin1String("choice") && presentation != QLatin1String("radio"));
        if (fontEditor)
            controlCell->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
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
        const bool fullRow = boolean || stackedRadios;
        rows->addWidget(controlCell, index++, fullRow ? 0 : 1, 1, fullRow ? 2 : 1,
                        wide || fontEditor || presentation == QLatin1String("radio")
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
    if (!expands) sections->addStretch(1);
    panel->alignColumns();
    QObject::connect(&form, &Form::valuesChanged, panel, [panel] { panel->alignColumns(); });
    return panel;
}

QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent, FieldAction action)
{
    QVariantList fields;
    QStringList tabOrder;
    QHash<QString, QVariantList> tabFields;
    QHash<QString, QString> tabTitles;
    for (const auto& entry : form.fields()) {
        const auto field = entry.toMap();
        if (field.value("hidden").toBool() || field.value("page").toString() != page)
            continue;
        fields.append(entry);
        const auto tab = field.value("tab").toString();
        if (!tabFields.contains(tab)) {
            tabOrder.append(tab);
            tabTitles.insert(tab, field.value("tabTitle", tab.isEmpty()
                ? field.value("pageTitle", page) : QVariant(tab)).toString());
        }
        tabFields[tab].append(entry);
    }
    if (tabOrder.isEmpty() || (tabOrder.size() == 1 && tabOrder.first().isEmpty()))
        return renderFields(form, fields, parent, action);

    // Render each tab independently: unrelated labels cannot squeeze its editors.
    auto* tabs = new QTabWidget(parent);
    tabs->setObjectName(QStringLiteral("settingsPageTabs"));
    for (const auto& tab : tabOrder) {
        auto* content = renderFields(form, tabFields.value(tab), tabs, action);
        content->setProperty("settingsTab", tab);
        content->layout()->setContentsMargins(12, 12, 12, 12);
        tabs->addTab(content, tabTitles.value(tab));
    }
    return tabs;
}

} // namespace SettingsForm
