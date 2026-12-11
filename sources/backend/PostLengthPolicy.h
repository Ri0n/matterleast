#pragma once
#include <QString>
#include <QCoreApplication>
#include <QJsonValue>
#include <limits>

namespace Mattermost::PostLengthPolicy {
inline constexpr int FallbackMaxPostSize = 16383;
inline constexpr int MaxAttachments = 10;

// The v4 client config uses a decimal string. Accept a numeric JSON value
// too, but never a non-positive or fractional limit.
inline int maxPostSize(const QJsonValue& value)
{
    bool ok = false;
    const auto limit = value.toVariant().toString().toLongLong(&ok);
    return ok && limit > 0 && limit <= std::numeric_limits<int>::max()
        ? int(limit) : FallbackMaxPostSize;
}

// Match Go utf8.RuneCountInString, not QString::size() or UTF-8 bytes.
// Valid supplementary Unicode characters occupy two UTF-16 code units.
inline qsizetype runeCount(const QString& text)
{
    qsizetype count = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i).isHighSurrogate() && i + 1 < text.size()
            && text.at(i + 1).isLowSurrogate())
            ++i;
        ++count;
    }
    return count;
}

// Validate the actual Markdown sent to the server, not the editor buffer.
inline QString deliveryError(const QString& wire, int limit)
{
    if (wire.size() <= limit || runeCount(wire) <= limit)
        return {};
    return QCoreApplication::translate("PostLengthPolicy", "Message exceeds the server limit of %1 characters.").arg(limit);
}

inline bool pasteExceedsLimit(const QString& existing, const QString& selected,
                              const QString& pasted, int limit)
{
    return existing.size() - selected.size() + pasted.size() > limit
        && runeCount(existing) - runeCount(selected) + runeCount(pasted) > limit;
}
} // namespace Mattermost::PostLengthPolicy
