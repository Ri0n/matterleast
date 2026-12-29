// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonObject>
#include <QtPlugin>

namespace MatterLeast::PluginApi {

// Application thread, after enable(). Scoped to this plugin and a signed-in
// account. Disposable, unencrypted JSON only. Never put credentials here.
class AccountCacheHost {
public:
    virtual ~AccountCacheHost() = default;
    virtual QJsonObject read(const QString& accountId) const = 0;
    // Replace the whole object. Empty removes it. Success means accepted
    // in memory, not committed to disk. Include your own schema and expiry.
    virtual bool replace(const QString& accountId, const QJsonObject& data) = 0;
};

class AccountCacheAccessor {
public:
    virtual ~AccountCacheAccessor() = default;
    virtual void setAccountCacheHost(AccountCacheHost* host) = 0;
};

} // namespace MatterLeast::PluginApi

#define MATTERLEAST_ACCOUNT_CACHE_IID "io.github.Ri0n.MatterLeast.AccountCacheAccessor/1.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::AccountCacheAccessor, MATTERLEAST_ACCOUNT_CACHE_IID)
