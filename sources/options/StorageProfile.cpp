// SPDX-License-Identifier: MIT
#include "StorageProfile.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QThread>

namespace Mattermost {

const StorageProfile& StorageProfile::select(const QString& name)
{
    // First access freezes the namespace, including access from legacy clients.
    static const StorageProfile profile(name);
    return profile;
}

const StorageProfile& StorageProfile::current()
{
    return select({});
}

bool StorageProfile::installTerminal(const QString& name)
{
    static const QRegularExpression valid(QStringLiteral("\\A[a-z0-9][a-z0-9_-]{0,31}\\z"));
    auto* app = QCoreApplication::instance();
    if (!app || app->thread() != QThread::currentThread() || !valid.match(name).hasMatch())
        return false;
    if (select(name).name_ != name)
        return false;

    QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tui"));
    QCoreApplication::setApplicationName(QStringLiteral("MatterLeastTui-") + name);
    return true;
}

QString StorageProfile::keychainService() const
{
    const QString base = QStringLiteral("io.github.Ri0n.MatterLeast");
    return isolated() ? base + QStringLiteral(".Tui.") + name_ : base;
}

QString StorageProfile::keychainKey(const QString& logicalKey) const
{
    return isolated() ? QStringLiteral("tui/") + name_ + QLatin1Char('/') + logicalKey : logicalKey;
}

QString StorageProfile::downloadFolder() const
{
    return isolated() ? QStringLiteral("MatterLeastTui/") + name_ : QStringLiteral("Matterleast");
}

} // namespace Mattermost
