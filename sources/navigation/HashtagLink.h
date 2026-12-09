// SPDX-License-Identifier: MIT
#pragma once

#include <QRegularExpression>
#include <QString>
#include <QUrl>

namespace Mattermost::HashtagLink {

// Mattermost's default minimum is three characters after '#'. Match the
// web client's ASCII word boundary, Unicode letters, and ASCII digits.
inline const QRegularExpression& expression()
{
    static const QRegularExpression regex(
        QStringLiteral(R"((?<![A-Za-z0-9_])#\p{L}[\p{L}0-9_.-]+[\p{L}0-9])"));
    return regex;
}

inline QString href(const QString& term)
{
    QUrl url;
    url.setScheme(QStringLiteral("mattermost-hashtag"));
    url.setPath(QStringLiteral("/") + term.mid(1));
    return url.toString(QUrl::FullyEncoded);
}

inline QString term(const QUrl& url)
{
    if (!url.isValid() || url.scheme() != QLatin1String("mattermost-hashtag")
        || !url.authority().isEmpty() || url.hasQuery() || url.hasFragment()
        || !url.path().startsWith(QLatin1Char('/')))
        return {};
    const QString candidate = QLatin1Char('#') + url.path().mid(1);
    const auto match = expression().match(candidate);
    return match.hasMatch() && match.capturedStart() == 0
        && match.capturedLength() == candidate.size() ? candidate : QString();
}

} // namespace Mattermost::HashtagLink
