// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonObject>
#include <QMap>
#include <QStringList>
#include <QVariantList>

namespace Mattermost {

// QtCore-only catalog shared by the settings adapter and GUI frontends.
// Entries contain complete, validated palettes; built-in definitions remain
// in AppearancePalette. A built-in ID can be overridden but never deleted.
class AppearanceCatalog
{
public:
    static const QStringList& builtinIds();
    static QString builtinName(const QString& id);
    static bool builtinDark(const QString& id);
    static const QStringList& interfaceRoles();
    static const QStringList& chatRoles();
    static bool validEntry(const QJsonObject& entry);
    static bool validId(const QString& id);
    static AppearanceCatalog fromJson(const QString& json);
    static const AppearanceCatalog& current();

    QString toJson() const;
    QStringList ids() const;
    bool contains(const QString& id) const;
    bool dark(const QString& id) const;
    QString name(const QString& id) const;
    QJsonObject entry(const QString& id) const { return entries_.value(id); }
    bool setEntry(const QString& id, const QJsonObject& entry);
    void remove(const QString& id) { entries_.remove(id); }
    QVariantList choices(int darkFilter = -1) const;

private:
    QMap<QString, QJsonObject> entries_;
};

} // namespace Mattermost
