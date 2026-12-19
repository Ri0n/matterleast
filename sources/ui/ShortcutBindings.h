// SPDX-License-Identifier: MIT
#pragma once
#include "navigation/ShortcutCommands.h"
#include "options/MLOptions.h"
#include <QKeySequence>
#include <QShortcut>
#include <QWidget>
#include <QVector>
class QKeySequenceEdit;

namespace Mattermost::Shortcuts {

inline MLOptionObject* option(Command command)
{
    const auto& entry = commands[command];
    const QString key = command == Hints ? QStringLiteral("config/linkHintShortcut")
        : QStringLiteral("shortcuts/") + QString::fromLatin1(entry.id);
    return MLOptions::instance()->optionObject<QString>(key, QString::fromLatin1(entry.desktopDefault));
}

inline QKeySequence sequence(Command command)
{
    return QKeySequence::fromString(option(command)->value().toString(), QKeySequence::PortableText);
}

inline QShortcut* bind(QWidget* owner, Command command)
{
    auto* shortcut = new QShortcut(sequence(command), owner);
    shortcut->setObjectName(QStringLiteral("shortcut") + QString::fromLatin1(commands[command].id));
    shortcut->setAutoRepeat(false);
    QObject::connect(option(command), &MLOptionObject::changed, shortcut, [shortcut, command] {
        shortcut->setKey(sequence(command));
    });
    return shortcut;
}

QString conflict(const QVector<QKeySequence>& keys);
QWidget* makePage(QWidget* parent, QVector<QKeySequenceEdit*>* editors);
void showHelp(QWidget* parent);

} // namespace Mattermost::Shortcuts
