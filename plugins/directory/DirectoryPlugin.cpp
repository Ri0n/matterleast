// SPDX-License-Identifier: MIT
#include "DirectoryClient.h"
#include "plugins/api/DirectoryProviderInterface.h"
#include "plugins/api/PluginInterface.h"
#include <QPointer>
#include <QRunnable>
#include <QThreadPool>
#include <memory>
#ifdef Q_OS_LINUX
#include "TicketMonitor.h"
#endif

class DirectoryPlugin final : public QObject, public MatterLeast::PluginApi::PluginInterface,
                             public MatterLeast::PluginApi::DirectoryProviderInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "plugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface MatterLeast::PluginApi::DirectoryProviderInterface)
public:
    bool enable() override
    {
        if (delivery) return true;
        pool.setMaxThreadCount(1);
        delivery = std::make_unique<QObject>();
#ifdef Q_OS_LINUX
        auto* monitor = new TicketMonitor(pool, delivery.get());
        connect(monitor, &TicketMonitor::available, this, &DirectoryPlugin::credentialsAvailable);
#endif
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

    void localIdentity(QObject* receiver) override
    {
        submit(receiver, [](const std::atomic_bool&) { return DirectoryClient::localIdentity(); });
    }

    void lookup(const QVariantMap& args, QObject* receiver) override
    {
        submit(receiver, [args](const std::atomic_bool& canceled) {
            return DirectoryClient::lookup(args, canceled);
        });
    }

#ifdef Q_OS_LINUX
signals:
    void credentialsAvailable(const QString& domain, const QString& login);
#endif

private:
    template<class Work>
    void submit(QObject* receiver, Work work)
    {
        if (!delivery || !receiver) return;
        auto* target = delivery.get();
        const QPointer<QObject> guard(receiver);
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        connect(receiver, &QObject::destroyed, target, [canceled] { *canceled = true; });
        pool.start(QRunnable::create([work, target, guard, canceled] {
            if (*canceled) return;
            const auto reply = work(*canceled);
            QMetaObject::invokeMethod(target, [guard, reply] {
                if (guard) QMetaObject::invokeMethod(guard.data(), "complete", Qt::DirectConnection,
                                                     Q_ARG(QVariantMap, reply));
            }, Qt::QueuedConnection);
        }));
    }

    std::unique_ptr<QObject> delivery;
    QThreadPool pool;
};

#include "DirectoryPlugin.moc"
