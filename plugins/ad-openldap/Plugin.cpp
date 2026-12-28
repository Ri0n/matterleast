// SPDX-License-Identifier: MIT
#include "Client.h"
#include "plugins/api/DirectoryProviderInterface.h"
#include "plugins/api/PluginInterface.h"
#include <QPointer>
#include <QRunnable>
#include <QThreadPool>
#include <memory>

namespace {
QVariantMap encode(const OpenLdapAd::Result& result)
{
    if (result.domain.empty()) return {};
    QVariantList rows;
    for (const auto& row : result.rows) {
        QVariantMap fields;
        for (const auto& field : row)
            fields.insert(QString::fromStdString(field.first), QString::fromStdString(field.second));
        rows.append(fields);
    }
    return {{"domain", QString::fromStdString(result.domain)}, {"rows", rows}, {"byMail", result.byMail}};
}
}

class OpenLdapPlugin final : public QObject, public MatterLeast::PluginApi::PluginInterface,
                             public MatterLeast::PluginApi::DirectoryProviderInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "plugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface MatterLeast::PluginApi::DirectoryProviderInterface)
public:
    bool enable() override
    {
        pool.setMaxThreadCount(1);
        delivery = std::make_unique<QObject>();
        return true;
    }

    bool disable() override
    {
        // Nothing queued on the application may call back into an unloaded DSO.
        pool.clear();
        pool.waitForDone();
        delivery.reset();
        return true;
    }

    // Optional local-only capability. Never bind LDAP or return ticket material.
    Q_INVOKABLE void currentTicket(QObject* receiver)
    {
        auto* target = delivery.get();
        const QPointer<QObject> guard(receiver);
        pool.start(QRunnable::create([target, guard] {
            std::string domain, user;
            QVariantMap reply;
            if (OpenLdapAd::currentTicket(domain, user))
                reply = {{"domain", QString::fromStdString(domain)}, {"login", QString::fromStdString(user)}};
            QMetaObject::invokeMethod(target, [guard, reply] {
                if (guard) QMetaObject::invokeMethod(guard.data(), "complete", Qt::DirectConnection,
                                                     Q_ARG(QVariantMap, reply));
            }, Qt::QueuedConnection);
        }));
    }

    void lookup(const QVariantMap& args, QObject* receiver) override
    {
        OpenLdapAd::Request request{args.value("domain").toString().toStdString(),
            args.value("filter").toString().toStdString(), args.value("emailFilter").toString().toStdString(),
            args.value("full").toBool(), args.value("search").toBool()};
        auto* target = delivery.get();
        const QPointer<QObject> guard(receiver);
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        connect(receiver, &QObject::destroyed, target, [canceled] { *canceled = true; });
        pool.start(QRunnable::create([request, target, guard, canceled] {
            if (*canceled) return;
            const auto reply = encode(OpenLdapAd::lookup(request, *canceled));
            QMetaObject::invokeMethod(target, [guard, reply] {
                if (guard) QMetaObject::invokeMethod(guard.data(), "complete", Qt::DirectConnection,
                                                     Q_ARG(QVariantMap, reply));
            }, Qt::QueuedConnection);
        }));
    }
private:
    std::unique_ptr<QObject> delivery;
    QThreadPool pool;
};

#include "Plugin.moc"
