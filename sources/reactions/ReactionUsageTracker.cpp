#include "ReactionUsageTracker.h"

#include <map>
#include <QCryptographicHash>
#include <QUrl>

#include "backend/emoji/ClassicSmiley.h"
#include "backend/emoji/EmojiMessagePolicy.h"
#include "chat-area/QuotedReplyFormat.h"
#include "options/MLOptions.h"

namespace Mattermost {
namespace {

const char* const legacyKey = "reaction_usage/popularity_v1";

QUrl canonicalEndpoint(const QString& server)
{
    if (server.trimmed().isEmpty()) return {};
    QUrl url(server);
    url.setUserInfo(QString());
    url.setQuery(QString());
    url.setFragment(QString());
    url = url.adjusted(QUrl::NormalizePathSegments | QUrl::StripTrailingSlash);
    // Qt preserves the root slash. Match the spelling used by live sessions.
    if (url.path().isEmpty()) url.setPath(QStringLiteral("/"));
    if ((url.scheme() == QLatin1String("https") && url.port() == 443)
        || (url.scheme() == QLatin1String("http") && url.port() == 80))
        url.setPort(-1);
    return url;
}

QString serverKey(const QUrl& canonical)
{
    if (canonical.isEmpty()) return {};
    return QStringLiteral("reaction_usage/servers/%1/popularity_v1").arg(
        QString::fromLatin1(QCryptographicHash::hash(canonical.toEncoded(),
            QCryptographicHash::Sha256).toHex()));
}

QStringList previousKeys(QUrl url)
{
    QStringList keys;
    const bool root = url.path() == QLatin1String("/");
    if (root) {
        url.setPath(QString());
        keys << serverKey(url);
        url.setPath(QStringLiteral("/"));
    }
    if (url.port() < 0 && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"))) {
        url.setPort(url.scheme() == QLatin1String("https") ? 443 : 80);
        keys << serverKey(url);
        if (root) {
            url.setPath(QString());
            keys << serverKey(url);
        }
    }
    return keys;
}

} // namespace

ReactionUsageTracker& ReactionUsageTracker::instance(const QString& server)
{
    // One bounded model per server URL, shared by accounts on that server.
    // A standalone Backend without an endpoint uses a non-persistent model.
    static std::map<QString, ReactionUsageTracker> trackers;
    const auto endpoint = canonicalEndpoint(server);
    const QString key = serverKey(endpoint);
    auto it = trackers.find(key);
    if (it == trackers.end())
        it = trackers.emplace(key, ReactionUsageTracker(key, previousKeys(endpoint))).first;
    return it->second;
}

ReactionUsageTracker::ReactionUsageTracker(const QString& key, const QStringList& aliases)
    : settingsKey_(key)
{
    if (!settingsKey_.isEmpty()) {
        auto* options = MLOptions::instance();
        // An earlier visit under a different URL spelling may have saved
        // just the startup seed. Prefer actual history, never sum two copies.
        ReactionUsageModel seed;
        seed.seedIfEmpty(defaultReactionSeedNames());
        const auto initial = serializeReactionUsage(seed.ranking());
        bool scoped = false;
        for (const auto& candidate : QStringList{settingsKey_} + aliases) {
            if (!options->contains(candidate)) continue;
            scoped = true;
            model_.restore(deserializeReactionUsage(options->value<QByteArray>(candidate)));
            if (model_.size() && serializeReactionUsage(model_.ranking()) != initial)
                break;
        }
        if (!scoped) {
            // The old global ranking cannot identify which server owns a
            // custom name. Carry over only globally defined built-in emoji.
            auto entries = deserializeReactionUsage(
                options->value<QByteArray>(QString::fromLatin1(legacyKey)));
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                [](const ReactionUsageEntry& entry) {
                    return !EmojiInfo::resolveBuiltInByName(entry.name);
                }), entries.end());
            model_.restore(entries);
        }
    }
    if (model_.size() == 0)
        model_.seedIfEmpty(defaultReactionSeedNames());
    save();
}

void ReactionUsageTracker::recordUse(const QString& emojiName)
{
    if (emojiName.trimmed().isEmpty()) return;
    model_.recordUse(emojiName);
    save();
}

void ReactionUsageTracker::recordMessage(const QString& text, const EmojiRegistry& registry)
{
    // Repetitions in one message count once, ordered by their last occurrence.
    QStringList names;
    const auto remember = [&names](const QString& name) {
        if (name.isEmpty()) return;
        names.removeAll(name);
        names.append(name);
        if (names.size() > 16) names.removeFirst();
    };
    static const QRegularExpression ignored(QStringLiteral(
        R"rx(^(?: {4}|\t)[^\n]*|(`+).*?\1|https?://\S+|\\:[^:\s]+:)rx"),
        QRegularExpression::MultilineOption);
    static const QRegularExpression shortcode(QStringLiteral("\\G") + namedEmojiExpression().pattern());
    for (const auto& segment : QuotedReplyFormat::splitMessageSegments(text, true)) {
        if (segment.quote || segment.fenced) continue;
        QString body = segment.text;
        body.replace(ignored, QStringLiteral(" "));
        const auto smileys = ClassicSmiley::matches(body);
        auto smiley = smileys.cbegin();
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, body);
        for (int pos = 0; pos < body.size();) {
            while (smiley != smileys.cend() && smiley->start < pos) ++smiley;
            if (smiley != smileys.cend() && smiley->start == pos) {
                remember(smiley->name);
                pos += smiley->length;
                continue;
            }
            if (body.at(pos) == QLatin1Char(':')) {
                const auto match = shortcode.match(body, pos);
                if (match.hasMatch()) {
                    if (const auto emoji = registry.lookupByName(match.captured(1))) {
                        remember(emoji->name);
                        pos = int(match.capturedEnd());
                        continue;
                    }
                }
            }
            finder.setPosition(pos);
            const int end = finder.toNextBoundary();
            if (end <= pos) break;
            if (end > pos + 1 || body.at(pos).unicode() >= 0x80)
                remember(EmojiInfo::builtInNameForUnicode(body.mid(pos, end - pos)));
            pos = end;
        }
    }
    if (names.isEmpty()) return;
    for (const auto& name : names) model_.recordUse(name);
    save();
}

QVector<ReactionUsageEntry> ReactionUsageTracker::ranking() const
{
    return model_.ranking();
}

QStringList ReactionUsageTracker::topNames(int limit) const
{
    return model_.topNames(limit);
}

void ReactionUsageTracker::save() const
{
    if (!settingsKey_.isEmpty())
        MLOptions::instance()->setValue(settingsKey_,
            serializeReactionUsage(model_.ranking()));
}

} // namespace Mattermost
