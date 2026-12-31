// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "SettingsForm.h"

#include <QMetaType>
#include <QSet>
#include <QUrl>
#include <QVector>
#include <QtGlobal>
#include <algorithm>
#include <utility>

namespace SettingsForm {

Form::Form(QVariantList fields, Read read, Commit commit, bool immediate, QObject* parent)
    : QObject(parent), fields_(std::move(fields)), read_(std::move(read)),
      commit_(std::move(commit)), immediate_(immediate)
{
    reload();
}

QVariantList Form::pages() const
{
    QVariantList result;
    QSet<QString> seen;
    for (const auto& entry : fields_) {
        const auto descriptor = entry.toMap();
        if (descriptor.value("hidden").toBool())
            continue;
        const auto id = descriptor.value("page").toString();
        if (seen.contains(id))
            continue;
        seen.insert(id);
        result.append(QVariantMap{{"id", id}, {"title", descriptor.value("pageTitle", id)}});
    }
    return result;
}

bool Form::enabled(const QString& key) const
{
    // A dependent field is unavailable when its parent is itself disabled.
    // Walk the chain so hidden theme-specific children cannot be edited.
    QSet<QString> seen;
    QString current = key;
    while (!current.isEmpty()) {
        if (seen.contains(current))
            return false;
        seen.insert(current);
        const auto descriptor = field(current);
        if (descriptor.isEmpty())
            return false;
        const auto dependency = descriptor.value("enabledKey").toString();
        if (dependency.isEmpty())
            return true;
        const auto value = values_.value(dependency);
        const bool matches = descriptor.contains("enabledValues")
            ? descriptor.value("enabledValues").toList().contains(value)
            : descriptor.contains("enabledValue") ? value == descriptor.value("enabledValue") : value.toBool();
        if (!matches)
            return false;
        current = dependency;
    }
    return false;
}

QVariantMap Form::field(const QString& key) const
{
    for (const auto& entry : fields_) {
        const auto descriptor = entry.toMap();
        if (descriptor.value("key").toString() == key)
            return descriptor;
    }
    return {};
}

QVariant Form::normalize(const QVariantMap& descriptor, const QVariant& value) const
{
    const auto type = descriptor.value("type").toString();
    if (type == QLatin1String("boolean")) {
        if (value.userType() == QMetaType::Bool)
            return value;
        const auto text = value.toString();
        if (text == QLatin1String("true") || text == QLatin1String("1"))
            return true;
        if (text == QLatin1String("false") || text == QLatin1String("0"))
            return false;
    } else if (type == QLatin1String("integer")) {
        bool ok = false;
        const auto number = value.toDouble(&ok);
        const int min = descriptor.value("minimum").toInt();
        const int max = descriptor.value("maximum").toInt();
        if (ok && number >= min && number <= max && number == static_cast<int>(number))
            return static_cast<int>(number);
    } else if (type == QLatin1String("string") || type == QLatin1String("font")
               || type == QLatin1String("fontFamily")) {
        if (value.userType() == QMetaType::QString)
            return value;
        if (descriptor.contains("browse") && value.userType() == QMetaType::QUrl
            && value.toUrl().isLocalFile())
            return value.toUrl().toLocalFile();
    } else if (type == QLatin1String("choice")) {
        for (const auto& entry : descriptor.value("choices").toList()) {
            const auto choice = entry.toMap().value("value");
            // Return the descriptor's typed value, never the JS/INI representation.
            if (choice == value || choice.toString() == value.toString())
                return choice;
        }
    }
    return {};
}

void Form::constrain(QVariantMap& values) const
{
    for (const auto& entry : fields_) {
        const auto descriptor = entry.toMap();
        const auto bound = descriptor.value("maximumKey").toString();
        const auto key = descriptor.value("key").toString();
        if (bound.isEmpty() || !values.contains(bound) || !values.contains(key))
            continue;
        const int maximum = qMax(descriptor.value("minimum").toInt(),
            qMin(descriptor.value("maximum").toInt(), values.value(bound).toInt()));
        if (values.value(key).toInt() > maximum)
            values[key] = maximum;
    }
}

int Form::maximum(const QString& key) const
{
    const auto descriptor = field(key);
    const auto bound = descriptor.value("maximumKey").toString();
    const int maximum = descriptor.value("maximum").toInt();
    return bound.isEmpty() ? maximum : qMax(descriptor.value("minimum").toInt(),
        qMin(maximum, values_.value(bound).toInt()));
}

QVariantList Form::choices(const QString& key) const
{
    const auto descriptor = field(key);
    auto result = descriptor.value("choices").toList();
    const auto forcedTitle = descriptor.value("forcedDefaultTitle").toString();
    if (!forcedTitle.isEmpty() && values_.value(descriptor.value("enabledKey").toString()).toString() != QLatin1String("default")) {
        for (auto& choice : result) {
            auto item = choice.toMap();
            if (item.value("value").toString().isEmpty()) {
                item.insert("title", forcedTitle);
                choice = item;
            }
        }
    }
    return result;
}

bool Form::updateChoices(const QVariantMap& choices, const QVariantMap& changes)
{
    const auto previous = values_;
    const auto previousFields = fields_;
    for (auto& entry : fields_) {
        auto descriptor = entry.toMap();
        const auto key = descriptor.value("key").toString();
        if (!choices.contains(key) || descriptor.value("type").toString() != QLatin1String("choice"))
            continue;
        descriptor.insert("choices", choices.value(key));
        entry = descriptor;
        if (!normalize(descriptor, values_.value(key)).isValid())
            values_[key] = normalize(descriptor, descriptor.value("default"));
    }
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const auto normalized = normalize(field(it.key()), it.value());
        if (!values_.contains(it.key()) || !normalized.isValid()) {
            fields_ = previousFields;
            values_ = previous;
            return false;
        }
        values_[it.key()] = normalized;
    }
    constrain(values_);
    const auto preview = changesSince(previous, !immediate_);
    if (!preview.isEmpty() && (!commit_ || !commit_(preview))) {
        fields_ = previousFields;
        values_ = previous;
        return false;
    }
    if (immediate_) {
        initial_ = values_;
        initialFields_ = fields_;
    }
    emit fieldsChanged();
    emit valuesChanged();
    return true;
}

// Keep descriptor order stable for equal ranks and leave active editors
// attached to their keys. Only the visual positions change at edit boundaries.
void Form::sortPairedRows()
{
    struct Row {
        QString key;
        bool checked;
        int priority;
        int original;
        int tieOrder;
    };
    QVariantMap positions;
    QVector<Row> rows;
    QVariantMap previous;
    const auto finishGroup = [&] {
        const auto mask = values_.value(previous.value("dividerKey").toString(), -1);
        const auto order = values_.value(previous.value("orderKey").toString()).toString().split(QLatin1Char(','));
        for (auto& row : rows) {
            const int index = int(order.indexOf(row.key));
            row.tieOrder = index < 0 ? int(order.size()) : index;
        }
        std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
            if (a.checked != b.checked) return a.checked;
            if (a.priority != b.priority) return a.priority > b.priority;
            return a.tieOrder < b.tieOrder;
        });
        for (int i = 0; i < rows.size(); ++i) {
            const auto& row = rows.at(i);
            positions.insert(row.key, QVariantMap {
                {"dividerMask", mask}, {"position", i}, {"offset", i - row.original}, {"rank", row.priority}, {"checked", row.checked},
                {"separator", i > 0 && rows.at(i - 1).checked && !row.checked}
            });
        }
        rows.clear();
    };
    for (const auto& entry : fields_) {
        const auto descriptor = entry.toMap();
        if (descriptor.value("hidden").toBool())
            continue;
        const bool paired = descriptor.value("presentation") == QLatin1String("pairedCheck");
        if (!rows.isEmpty() && (!paired || descriptor.value("page") != previous.value("page")
            || descriptor.value("group") != previous.value("group") || descriptor.value("tab") != previous.value("tab")))
            finishGroup();
        if (paired) {
            const auto key = descriptor.value("key").toString();
            rows.append(Row {key, values_.value(descriptor.value("checkKey").toString()).toBool(),
                             values_.value(key).toInt(), int(rows.size()), 0});
            previous = descriptor;
        }
    }
    finishGroup();
    if (pairedRows_ != positions) {
        pairedRows_ = positions;
        emit pairedRowsChanged();
    }
}

void Form::reload()
{
    values_.clear();
    for (const auto& entry : fields_) {
        const auto descriptor = entry.toMap();
        const auto key = descriptor.value("key").toString();
        const auto fallback = normalize(descriptor, descriptor.value("default"));
        if (key.isEmpty() || !fallback.isValid())
            continue;
        const auto stored = normalize(descriptor, read_ ? read_(descriptor) : descriptor.value("value"));
        values_.insert(key, stored.isValid() ? stored : fallback);
    }
    initial_ = values_;
    initialFields_ = fields_;
    constrain(values_);
    sortPairedRows();
    emit valuesChanged();
}

bool Form::setValue(const QString& key, const QVariant& value)
{
    return setValues({{key, value}});
}

bool Form::setValues(const QVariantMap& changes)
{
    const auto previous = values_;
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const auto normalized = normalize(field(it.key()), it.value());
        if (!values_.contains(it.key()) || !normalized.isValid() || !enabled(it.key())) {
            values_ = previous;
            return false;
        }
        values_[it.key()] = normalized;
    }
    constrain(values_);
    if (previous == values_)
        return true;
    if (immediate_ && !apply()) {
        values_ = previous;
        emit valuesChanged();
        return false;
    }
    if (!immediate_) {
        const auto preview = changesSince(previous, true);
        if (!preview.isEmpty() && (!commit_ || !commit_(preview))) {
            values_ = previous;
            emit valuesChanged();
            return false;
        }
        emit valuesChanged();
    }
    return true;
}

QVariantMap Form::changesSince(const QVariantMap& previous, bool previewOnly) const
{
    QVariantMap changes;
    for (auto it = values_.cbegin(); it != values_.cend(); ++it) {
        if (previewOnly && !field(it.key()).value("preview").toBool())
            continue;
        if (!previous.contains(it.key()) || previous.value(it.key()) != it.value())
            changes.insert(it.key(), it.value());
    }
    return changes;
}

bool Form::apply()
{
    const auto changes = changesSince(initial_);
    if (!changes.isEmpty() && (!commit_ || !commit_(changes)))
        return false;
    initial_ = values_;
    initialFields_ = fields_;
    if (immediate_)
        emit valuesChanged();
    else
        sortPairedRows();
    return true;
}

bool Form::discard()
{
    const auto previous = values_;
    const auto previousFields = fields_;
    values_ = initial_;
    fields_ = initialFields_;
    const auto preview = changesSince(previous, true);
    if (!preview.isEmpty() && (!commit_ || !commit_(preview))) {
        values_ = previous;
        fields_ = previousFields;
        return false;
    }
    sortPairedRows();
    if (fields_ != previousFields)
        emit fieldsChanged();
    emit valuesChanged();
    return true;
}

} // namespace SettingsForm
