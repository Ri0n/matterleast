#pragma once

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QSet>
#include <QString>
#include <QTemporaryDir>

namespace Mattermost::AttachmentSavePaths {

// Treat server-provided names as labels, never as filesystem paths.
inline QString safeName(QString name)
{
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    name = name.section(QLatin1Char('/'), -1).trimmed();
    for (int index = 0; index < name.size(); ++index) {
        const QChar character = name.at(index);
        if (character.unicode() < 32
            || QStringLiteral("<>:|?*").contains(character)
            || character == QLatin1Char('"')) {
            name[index] = QLatin1Char('_');
        }
    }
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        name.chop(1);
    }
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) {
        name = QStringLiteral("attachment");
    }
    // Windows reserves device names even when followed by an extension.
    const QString basename = name.section(QLatin1Char('.'), 0, 0).toUpper();
    if (basename == QLatin1String("CON") || basename == QLatin1String("PRN")
        || basename == QLatin1String("AUX") || basename == QLatin1String("NUL")
        || (basename.size() == 4 && (basename.startsWith(QLatin1String("COM"))
                                     || basename.startsWith(QLatin1String("LPT")))
            && basename.at(3) >= QLatin1Char('1')
            && basename.at(3) <= QLatin1Char('9'))) {
        name.prepend(QLatin1Char('_'));
    }
    return name;
}

// Keep successful opens alive after row virtualization, until process exit.
// Reserve a directory, not a file: QSaveFile must create its destination
// atomically without an already-open file handle (notably on Windows).
inline QString temporaryOpenPath(const QString& remoteName, QString* error = nullptr)
{
    static QTemporaryDir root(QDir::temp().filePath(QStringLiteral("matterleast-open-XXXXXX")));
    if (!root.isValid()) {
        if (error) *error = root.errorString();
        return {};
    }
    QTemporaryDir entry(QDir(root.path()).filePath(QStringLiteral("file-XXXXXX")));
    if (!entry.isValid()) {
        if (error) *error = entry.errorString();
        return {};
    }
    entry.setAutoRemove(false);
    return QDir(entry.path()).filePath(safeName(remoteName));
}

// Copy without buffering a complete attachment in memory. A regular local
// destination is committed atomically by QSaveFile; an explicit document
// provider destination can instead supply its already-open QIODevice.
inline QString copyContents(QIODevice& source, QIODevice& target)
{
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    for (;;) {
        const auto count = source.read(buffer.data(), buffer.size());
        if (count < 0)
            return source.errorString();
        if (!count)
            return {};
        qint64 offset = 0;
        while (offset < count) {
            const auto written = target.write(buffer.constData() + offset, count - offset);
            if (written <= 0)
                return target.errorString();
            offset += written;
        }
    }
}

inline QString copyFileAtomically(const QString& sourcePath, const QString& destination)
{
    if (QFileInfo(sourcePath) == QFileInfo(destination))
        return {};
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly))
        return source.errorString();
    QSaveFile target(destination);
    if (!target.open(QIODevice::WriteOnly))
        return target.errorString();
    const auto error = copyContents(source, target);
    if (!error.isEmpty()) {
        target.cancelWriting();
        return error;
    }
    return target.commit() ? QString() : target.errorString();
}

// Never silently replace an existing download; disambiguate duplicate names
// both on disk and within the current batch.
inline QString unusedPath(const QDir& directory, const QString& remoteName,
                          const QSet<QString>& reserved = {})
{
    const QString name = safeName(remoteName);
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? name.left(dot) : name;
    const QString suffix = dot > 0 ? name.mid(dot) : QString();
    for (int number = 0;; ++number) {
        const QString candidate = number == 0
            ? name : stem + QStringLiteral(" (%1)").arg(number) + suffix;
        const QString fullPath = directory.filePath(candidate);
        bool alreadyReserved = false;
        for (const QString& value : reserved) {
            if (value.compare(candidate, Qt::CaseInsensitive) == 0) {
                alreadyReserved = true;
                break;
            }
        }
        if (!alreadyReserved && !QFileInfo::exists(fullPath)) {
            return fullPath;
        }
    }
}

} // namespace Mattermost::AttachmentSavePaths
