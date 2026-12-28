#pragma once
#include <QRegularExpression>
#include <utility>
#include <QStringList>

namespace Mattermost::DirectoryPolicy {
struct Profile {
    QString name, position, department, company, city, office, phone, email, manager, matchedLogin;

    void removeDuplicates(const QString& first, const QString& last, const QString& nickname,
                          const QString& username, const QString& mail, const QString& job)
    {
        QStringList shown;
        const auto remember = [&shown](const QString& value) {
            shown.append(value.simplified().toCaseFolded());
        };
        remember(first + " " + last);
        remember(last + " " + first);
        remember(nickname);
        remember(username);
        remember(mail);
        remember(job);
        for (auto* value : {&name, &position, &department, &company, &city, &office, &phone, &email}) {
            if (shown.contains(value->simplified().toCaseFolded()))
                value->clear();
            else
                remember(*value);
        }
    }
};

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

inline QString byEmail(const QString& mail)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[^\\s@\\x00]+@[^\\s@\\x00]+\\z"));
    if (mail.size() > 254 || !pattern.match(mail).hasMatch()) return {};
    return activeUsers(QStringLiteral("(mail=%1)").arg(escaped(mail)));
}

inline QString prefix(const QString& term, bool description)
{
    const auto words = term.simplified().split(QLatin1Char(' '));
    if (words.size() > 3 || term.size() > 100) return {};
    int longest = 0;
    QString clauses;
    for (const auto& word : words) {
        int letters = 0;
        for (const auto c : word) {
            if (c.isLetterOrNumber()) ++letters;
            else if (!QStringLiteral("._-").contains(c)) return {};
        }
        if (!letters) return {};
        longest = qMax(longest, letters);
        clauses += QStringLiteral("(|(sAMAccountName=%1*)(displayName=%1*)(sn=%1*)(givenName=%1*))")
                       .arg(escaped(word));
    }
    if (longest < 3) return {};
    QString match = QStringLiteral("(&%1)").arg(clauses);
    if (description && longest >= 4) {
        auto reversed = words;
        if (words.size() > 1) std::swap(reversed[0], reversed[1]);
        match = QStringLiteral("(|%1(description=%2*)(description=%3*))").arg(
            match, escaped(term.simplified()), escaped(reversed.join(QLatin1Char(' '))));
    }
    return activeUsers(match);
}

// Persisted source IDs 0..2 predate automatic selection.
enum NameSource { Display = 0, Russian = 1, Common = 2, Automatic = 3 };
enum NameFormat { Full, FamilyFirst, GivenFirst, Initials };

inline QString formatName(const QString& personal, const QString& display, const QString& common,
                          int source, int format = Full)
{
    if (source == Common && !common.isEmpty()) return common;
    if ((source == Automatic || source == Russian) && !personal.isEmpty()) {
        // Only validated surname-first names are split. Arbitrary directory
        // display names can use other orders and writing systems.
        if (format == Full) return personal;
        const auto parts = personal.split(QLatin1Char(' '));
        if (parts.size() < 2) return personal;
        if (format == GivenFirst) return parts[1] + QLatin1Char(' ') + parts[0];
        if (format == FamilyFirst) return parts[0] + QLatin1Char(' ') + parts[1];
        if (format == Initials) {
            auto result = parts.first();
            for (int i = 1; i < parts.size(); ++i)
                result += QLatin1Char(' ') + parts[i].left(1) + QLatin1Char('.');
            return result;
        }
        return personal;
    }
    return display.isEmpty() ? common : display;
}

inline QString personalName(const QString& description)
{
    static const QRegularExpression name(QStringLiteral(
        "\\A[А-ЯЁ][а-яё]+(?:-[А-ЯЁ][а-яё]+)? [А-ЯЁ][а-яё]+(?: [А-ЯЁ][а-яё]+)?\\z"));
    return name.match(description).hasMatch() ? description : QString();
}
}
