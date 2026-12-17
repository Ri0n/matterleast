#include "CryptoInitializer.h"

#include <QtCrypto>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>

#if defined(MATTERLEAST_STATIC_QCA_OSSL) || defined(MATTERLEAST_STATIC_QCA_WINCRYPTO) || defined(MATTERLEAST_STATIC_QCA_ANDROID)
#include <QtPlugin>
// This object is linked whenever a consumer calls initializeCrypto().
#if defined(MATTERLEAST_STATIC_QCA_ANDROID)
Q_IMPORT_PLUGIN(qca_android)
#elif defined(MATTERLEAST_STATIC_QCA_WINCRYPTO)
Q_IMPORT_PLUGIN(qca_wincrypto)
#else
Q_IMPORT_PLUGIN(qca_ossl)
#endif
#endif

namespace Mattermost {

void initializeCrypto()
{
    // Bundled QCA providers are installed beside the application. QCA does not
    // automatically discover its private plugin directory when the package is
    // relocated (especially in AppImage), so add it before QCA initializes.
    // A developer-provided QCA_PLUGIN_PATH is respected.
    static QCA::Initializer* initializer = [] {
#if !defined(MATTERLEAST_STATIC_QCA_OSSL) && !defined(MATTERLEAST_STATIC_QCA_WINCRYPTO) && !defined(MATTERLEAST_STATIC_QCA_ANDROID)
        if (qEnvironmentVariableIsEmpty("QCA_PLUGIN_PATH")
            && QCoreApplication::instance()) {
            const QDir appDir(QCoreApplication::applicationDirPath());
            const QString suffix = QStringLiteral("qca3-qt%1").arg(QT_VERSION_MAJOR);
            const QStringList candidatePaths {
#ifdef Q_OS_MACOS
                appDir.filePath(QStringLiteral("../PlugIns")),
#endif
                appDir.filePath(QStringLiteral("lib/") + suffix),
                appDir.filePath(QStringLiteral("../lib/") + suffix),
            };
            for (const QString& candidate : candidatePaths) {
                const QFileInfo pluginDir(QDir(candidate).filePath(QStringLiteral("crypto")));
                if (pluginDir.isDir()) {
                    qputenv("QCA_PLUGIN_PATH", QFile::encodeName(candidate));
                    break;
                }
            }
        }
#endif
        return new QCA::Initializer();
    }();
    (void)initializer;
}

} // namespace Mattermost
