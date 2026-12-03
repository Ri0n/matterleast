#pragma once

#include <QRegularExpression>
#include <QString>
#include <QUuid>

namespace Mattermost {

inline bool validChannelDisplayName(const QString& name)
{
    return !name.trimmed().isEmpty();
}

inline bool validChannelUrlName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9_-]{0,63}\\z"));
    return pattern.match(name).hasMatch();
}

inline QString generatedChannelName(const QString& displayName)
{
    QString result;
    bool pendingSeparator = false;
    const QString lower = displayName.toLower();

    for (const QChar ch : lower) {
        const ushort u = ch.unicode();
        const bool asciiLetter = u >= 'a' && u <= 'z';
        const bool digit = u >= '0' && u <= '9';
        if (asciiLetter || digit) {
            if (pendingSeparator && !result.isEmpty()
                && !result.endsWith(QLatin1Char('-'))) {
                result += QLatin1Char('-');
            }
            pendingSeparator = false;
            result += ch;
        } else if (!result.isEmpty()) {
            pendingSeparator = true;
        }
        if (result.size() >= 64) {
            break;
        }
    }

    while (result.endsWith(QLatin1Char('-'))) {
        result.chop(1);
    }
    if (result.isEmpty() && !displayName.trimmed().isEmpty()) {
        result = QStringLiteral("channel-")
            + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    }
    return result.left(64);
}

} // namespace Mattermost
