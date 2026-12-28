// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QVariantMap>
#include <QtPlugin>

namespace MatterLeast::PluginApi {
// Called on the application thread. An empty request verifies the current
// domain user. Otherwise domain is mandatory and filter is an escaped AD
// user filter. Optional keys: full, search, emailFilter. No host or secret.
// Deliver one complete(QVariantMap) to receiver on the application thread.
// Empty means failure. Success: domain, rows (list of string maps keyed by
// LDAP attribute, managerName instead of manager DN), byMail (unique match).
// Receiver destruction cancels delivery. Disable must drain native work.
class DirectoryProviderInterface {
public:
    virtual ~DirectoryProviderInterface() = default;
    // Read only domain and login from the OS session. Never bind LDAP or return credentials.
    virtual void localIdentity(QObject* receiver) = 0;
    virtual void lookup(const QVariantMap& request, QObject* receiver) = 0;
};
}
#define MATTERLEAST_DIRECTORY_IID "io.github.Ri0n.MatterLeast.DirectoryProvider/2.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::DirectoryProviderInterface, MATTERLEAST_DIRECTORY_IID)
