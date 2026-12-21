// SPDX-License-Identifier: MIT
#pragma once
#include <QString>

namespace Mattermost {

// Selected once at process startup, independently of workspace views.
// Existing clients implicitly select the original unsuffixed storage.
class StorageProfile final
{
public:
    static bool installTerminal(const QString& name);
    static const StorageProfile& current();
    bool isolated() const { return !name_.isEmpty(); }
    QString keychainService() const;
    QString keychainKey(const QString& logicalKey) const;
    QString downloadFolder() const;

private:
    explicit StorageProfile(const QString& name) : name_(name) {}
    static const StorageProfile& select(const QString& name);
    const QString name_;
};

} // namespace Mattermost
