// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QVariant>
#include <functional>

namespace SettingsForm {

// Descriptors and values are frontend-neutral. The caller supplies storage and
// owns any external dependencies. A form is one editing session, not a store.
class Form final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList fields READ fields NOTIFY fieldsChanged)
    Q_PROPERTY(QVariantMap values READ values NOTIFY valuesChanged)
    Q_PROPERTY(QVariantMap pairedRows READ pairedRows NOTIFY pairedRowsChanged)
    Q_PROPERTY(QVariantList pages READ pages CONSTANT)
public:
    using Read = std::function<QVariant(const QVariantMap&)>;
    using Commit = std::function<bool(const QVariantMap&)>;
    Form(QVariantList fields, Read read, Commit commit, bool immediate = false,
         QObject* parent = nullptr);

    QVariantList fields() const { return fields_; }
    QVariantList pages() const;
    QVariantList choices(const QString& key) const;
    // Replace dependent choices and stage their backing value atomically.
    bool updateChoices(const QVariantMap& choices, const QVariantMap& changes);
    Q_INVOKABLE bool enabled(const QString& key) const;
    QVariantMap values() const { return values_; }
    Q_INVOKABLE int maximum(const QString& key) const;
    Q_INVOKABLE bool setValue(const QString& key, const QVariant& value);
    bool setValues(const QVariantMap& changes);
    QVariantMap pairedRows() const { return pairedRows_; }
    Q_INVOKABLE void sortPairedRows();
    Q_INVOKABLE void reload();
    Q_INVOKABLE bool apply();
    Q_INVOKABLE bool discard();

signals:
    void pairedRowsChanged();
    void fieldsChanged();
    void valuesChanged();

private:
    QVariantMap field(const QString& key) const;
    QVariant normalize(const QVariantMap& descriptor, const QVariant& value) const;
    void constrain(QVariantMap& values) const;
    QVariantMap changesSince(const QVariantMap& previous, bool previewOnly = false) const;
    QVariantList fields_;
    QVariantList initialFields_;
    Read read_;
    Commit commit_;
    bool immediate_;
    QVariantMap pairedRows_;
    QVariantMap values_;
    QVariantMap initial_;
};

} // namespace SettingsForm
