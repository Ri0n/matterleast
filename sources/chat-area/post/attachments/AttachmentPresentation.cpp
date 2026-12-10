#include "AttachmentPresentation.h"

#include <utility>

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QUrl>
#include <QMimeDatabase>
#include <QMimeType>
#include <QStyle>

namespace Mattermost::AttachmentPresentation {

FilePresentation describeFile(const QString& fileName)
{
    static QMimeDatabase mimeDatabase;

    const QMimeType mimeType =
        mimeDatabase.mimeTypeForFile(fileName, QMimeDatabase::MatchExtension);

    QIcon icon = QIcon::fromTheme(mimeType.iconName());
    if (icon.isNull()) {
        icon = QIcon::fromTheme(mimeType.genericIconName());
    }
    if (icon.isNull()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_FileIcon);
    }

    return {mimeType.name(), std::move(icon)};
}

void revealFile(const QString& path)
{
    const QFileInfo file(path);
    if (path.isEmpty() || !file.isFile()) return;
    const QString absolutePath = file.absoluteFilePath();
#ifdef Q_OS_WIN
    if (QProcess::startDetached(QStringLiteral("explorer.exe"),
                                {QStringLiteral("/select,") + QDir::toNativeSeparators(absolutePath)}))
        return;
#elif defined(Q_OS_MACOS)
    if (QProcess::startDetached(QStringLiteral("open"),
                                {QStringLiteral("-R"), absolutePath}))
        return;
#else
    // FileManager1 highlights the file rather than just opening its directory.
    // A launched dbus-send is not proof that the desktop supports ShowItems.
    auto* request = new QProcess(QApplication::instance());
    const auto fallback = [file] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()));
    };
    QObject::connect(request, &QProcess::errorOccurred, request,
                     [request, fallback](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        fallback();
        request->deleteLater();
    });
    QObject::connect(request, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), request,
                     [request, fallback](int code, QProcess::ExitStatus status) {
        if (code != 0 || status != QProcess::NormalExit) fallback();
        request->deleteLater();
    });
    request->start(QStringLiteral("dbus-send"),
        {QStringLiteral("--session"), QStringLiteral("--dest=org.freedesktop.FileManager1"),
         QStringLiteral("--print-reply"), QStringLiteral("--reply-timeout=2000"),
         QStringLiteral("/org/freedesktop/FileManager1"),
         QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
         QStringLiteral("array:string:") + QUrl::fromLocalFile(absolutePath).toString(QUrl::FullyEncoded),
         QStringLiteral("string:")});
    return;
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()));
}

} // namespace Mattermost::AttachmentPresentation
