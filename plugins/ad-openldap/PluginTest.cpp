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
    int calls = 0;
    Q_INVOKABLE void complete(const QVariantMap& result)
    {
        calls += result.isEmpty() ? 1 : 2;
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
        Reply local;
        QTimer::singleShot(5000, &local.loop, &QEventLoop::quit);
        if (!QMetaObject::invokeMethod(object, "currentTicket", Qt::DirectConnection, Q_ARG(QObject*, &local))) return 6;
        local.loop.exec();
        if (local.calls != 1) return 7;
        Reply reply;
        QTimer::singleShot(5000, &reply.loop, &QEventLoop::quit);
        directory->lookup({}, &reply);
        reply.loop.exec();
        if (reply.calls != 1) return 3;
        {
            Reply discarded;
            directory->lookup({}, &discarded);
        }
        directory->lookup({}, &reply);
        if (!plugin->disable() || !loader.unload()) return 4;
        QCoreApplication::processEvents();
        if (reply.calls != 1) return 5;
    }
    return 0;
}

#include "PluginTest.moc"
