// SPDX-License-Identifier: MIT
#pragma once
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <optional>

namespace Mattermost {
inline std::optional<QString> plainTextAttachment(const QString& path, const QString& mime)
{
    const auto ext = QFileInfo(path).suffix().toLower();
    static const QStringList extensions = {QStringLiteral("txt"), QStringLiteral("log"),
        QStringLiteral("diff"), QStringLiteral("patch"), QStringLiteral("md"), QStringLiteral("csv"),
        QStringLiteral("json"), QStringLiteral("xml"), QStringLiteral("yaml"), QStringLiteral("yml"),
        QStringLiteral("ini"), QStringLiteral("conf"), QStringLiteral("toml"),
        QStringLiteral("cpp"), QStringLiteral("c"), QStringLiteral("h"), QStringLiteral("hpp"),
        QStringLiteral("py"), QStringLiteral("sh"), QStringLiteral("sql"), QStringLiteral("rst")};
    if (!mime.startsWith(QLatin1String("text/"), Qt::CaseInsensitive) && mime != QLatin1String("application/json")
        && mime != QLatin1String("application/xml") && !extensions.contains(ext))
        return std::nullopt;
    QFile file(path);
    constexpr qint64 maxBytes = 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxBytes)
        return std::nullopt;
    const auto bytes = file.read(maxBytes + 1);
    if (file.error() != QFile::NoError || bytes.size() > maxBytes || bytes.contains('\0'))
        return std::nullopt;
    const QString text = QString::fromUtf8(bytes);
    if (text.toUtf8() != bytes && QByteArray("\xef\xbb\xbf") + text.toUtf8() != bytes)
        return std::nullopt;
    return text;
}
} // namespace Mattermost
