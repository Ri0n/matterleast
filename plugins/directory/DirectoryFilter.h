// SPDX-License-Identifier: MIT
#pragma once
#include <QRegularExpression>
#include <QStringList>

namespace Mattermost::DirectoryPolicy {
inline bool dns(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral(
        "\\A(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\\.)+"
        "[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\\z"));
    return name.size() <= 253 && pattern.match(name).hasMatch();
}

inline bool validLogin(const QString& login)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-zA-Z0-9][a-zA-Z0-9._-]{0,63}\\z"));
    return pattern.match(login).hasMatch();
}

inline QString escaped(const QString& value)
{
    // RFC 4515 permits escaping every octet, including UTF-8 continuation bytes.
    QString result;
    for (unsigned char byte : value.toUtf8())
        result += QStringLiteral("\\%1").arg(byte, 2, 16, QLatin1Char('0'));
    return result;
}

inline QString activeUsers(const QString& clause)
{
    if (clause.isEmpty()) return {};
    return QStringLiteral("(&(objectCategory=person)(objectClass=user)"
                          "(!(userAccountControl:1.2.840.113556.1.4.803:=2))%1)").arg(clause);
}

inline QString exact(const QStringList& logins)
{
    if (logins.isEmpty() || logins.size() > 6) return {};
    QString clauses;
    for (const auto& login : logins) {
        if (!validLogin(login)) return {};
        clauses += QStringLiteral("(sAMAccountName=%1)").arg(escaped(login));
    }
    return activeUsers(QStringLiteral("(|%1)").arg(clauses));
}
}
