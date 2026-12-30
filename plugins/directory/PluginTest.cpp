// SPDX-License-Identifier: MIT
#include "plugins/api/DirectoryProviderInterface.h"
#include "plugins/api/PluginInterface.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QPluginLoader>
#include <QTimer>

class Reply final : public QObject {
    Q_OBJECT
public:
    QEventLoop loop;
    QVariantMap data;
    int calls = 0;
    Q_INVOKABLE void complete(const QVariantMap& result)
    {
        ++calls;
        data = result;
        loop.quit();
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc != 2 || !qputenv("KRB5CCNAME", "MEMORY:empty-plugin-cache")) return 1;
    QPluginLoader loader(QString::fromLocal8Bit(argv[1]));
    loader.setLoadHints(QLibrary::ResolveAllSymbolsHint);
    for (int i = 0; i < 2; ++i) {
        auto* object = loader.instance();
        auto* plugin = qobject_cast<MatterLeast::PluginApi::PluginInterface*>(object);
        auto* directory = qobject_cast<MatterLeast::PluginApi::DirectoryProviderInterface*>(object);
        if (!plugin || !directory || !plugin->enable()) return 2;
#ifdef Q_OS_LINUX
        if (object->metaObject()->indexOfSignal("credentialsAvailable(QString,QString)") < 0) return 8;
#endif
        Reply local;
        QTimer::singleShot(5000, &local.loop, &QEventLoop::quit);
        directory->localIdentity(&local);
        local.loop.exec();
        if (local.calls != 1) return 7;
#ifdef Q_OS_WIN
        if (!local.data.isEmpty() && (local.data.size() != 2 || local.data.value("domain").toString().isEmpty()
            || local.data.value("login").toString().isEmpty())) return 6;
#else
        if (!local.data.isEmpty()) return 6;
#endif
        // Reject an incomplete request before controller discovery, even on a domain member.
        const QVariantMap invalid{{"domain", "test.invalid"}};
        Reply reply;
        QTimer::singleShot(5000, &reply.loop, &QEventLoop::quit);
        directory->lookup(invalid, &reply);
        reply.loop.exec();
        if (reply.calls != 1 || !reply.data.isEmpty()) return 3;
        {
            Reply discarded;
            directory->lookup(invalid, &discarded);
        }
        directory->lookup(invalid, &reply);
        if (!plugin->disable() || !loader.unload()) return 4;
        QCoreApplication::processEvents();
        if (reply.calls != 1) return 5;
    }
    return 0;
}

#include "PluginTest.moc"
