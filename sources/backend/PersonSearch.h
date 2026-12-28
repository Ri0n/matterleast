#pragma once

#include <QStringList>

namespace Mattermost::PersonSearch {

// Keep the original spelling first. Only Russian input expands, never a
// server-provided name or the username that will be inserted into a message.
inline QStringList spellings(const QString& input, int minimumLetters = 1)
{
    QStringList result{input};
    if (input.isEmpty() || input.size() > 100) return result;
    bool russian = false;
    for (const auto c : input) {
        if ((c.unicode() >= 0x410 && c.unicode() <= 0x44f) || c == QChar(0x401) || c == QChar(0x451)) {
            russian = true;
            break;
        }
    }
    if (!russian) return result;

    static const QStringList alphabet = QStringLiteral(
        "a b v g d e zh z i y k l m n o p r s t u f kh ts ch sh shch _ y _ e yu ya").split(' ');
    QString roman;
    QString withYo;
    int letters = 0;
    for (const auto c : input.simplified().toLower()) {
        if (c == QChar(0x451)) {
            roman += QLatin1Char('e');
            withYo += QStringLiteral("yo");
            ++letters;
        } else if (c.unicode() >= 0x430 && c.unicode() <= 0x44f) {
            const auto& part = alphabet.at(c.unicode() - 0x430);
            if (part != QLatin1String("_")) {
                roman += part;
                withYo += part;
            }
            ++letters;
        } else {
            roman += c;
            withYo += c;
        }
    }
    if (letters < minimumLetters || roman.isEmpty()) return result;
    const auto add = [&result](const QString& value) {
        if (result.size() < 4 && !result.contains(value, Qt::CaseInsensitive))
            result.append(value);
    };
    add(roman);
    auto passport = roman;
    passport.replace("ey", "ei").replace("iy", "ii").replace("ya", "ia").replace("yu", "iu");
    add(passport);
    if (input.contains(QStringLiteral("кс"), Qt::CaseInsensitive))
        add(QString(roman).replace("ks", "x"));
    if (input.contains(QStringLiteral("ьи"), Qt::CaseInsensitive))
        add(QString(roman).replace("li", "lyi"));
    if (input.contains(QStringLiteral("х"), Qt::CaseInsensitive))
        add(QString(roman).replace("kh", "h"));
    add(withYo);
    const auto words = roman.split(QLatin1Char(' '));
    if (words.size() == 2 && !words.first().isEmpty() && !words.last().isEmpty())
        add(words.last() + QLatin1Char(' ') + words.first());
    return result;
}

// A single filter pass can visit thousands of contacts. Share the most
// recent expansion on this thread without building a history of queries.
inline QStringList local(const QString& input)
{
    thread_local QStringList last;
    if (last.isEmpty() || last.constFirst() != input) last = spellings(input);
    return last;
}

inline bool contains(const QString& text, const QString& query)
{
    for (const auto& spelling : local(query))
        if (text.contains(spelling, Qt::CaseInsensitive)) return true;
    return false;
}

} // namespace Mattermost::PersonSearch
