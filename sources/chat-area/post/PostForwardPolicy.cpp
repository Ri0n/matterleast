#include "PostForwardPolicy.h"
#include "chat-area/QuotedReplyFormat.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QCoreApplication>
#include <QSet>
#include <algorithm>

#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "backend/Storage.h"

namespace Mattermost {

// Match Mattermost's forwarding privacy boundary: a permalink from a public
// channel may be shared elsewhere, while a private channel or DM/GM may only
// forward inside its original conversation.
bool canForwardPostTo(int sourceType,
                             const QString& sourceChannelId,
                             const QString& targetChannelId)
{
    return !sourceChannelId.isEmpty() && !targetChannelId.isEmpty()
        && (sourceType == BackendChannel::publicChannel
            || sourceChannelId == targetChannelId);
}

QString forwardChannelLabel(const BackendChannel& channel)
{
    const auto display = channel.localDisplayName(false);
    const QString name = display.isEmpty() ? channel.name : display;
    switch (channel.type) {
    case BackendChannel::publicChannel:
        return (channel.team ? channel.team->display_name + QStringLiteral(" · ") : QString())
            + QStringLiteral("#") + name;
    case BackendChannel::privateChannel:
        return (channel.team ? channel.team->display_name + QStringLiteral(" · ") : QString())
            + QStringLiteral("🔒 ") + name;
    case BackendChannel::directChannel:
        return QStringLiteral("@") + name;
    case BackendChannel::groupChannel:
        return QStringLiteral("Group · ") + name;
    default:
        return name;
    }
}

QString forwardDestinationLabel(const BackendChannel& channel, const Storage& storage)
{
    if (channel.type == BackendChannel::directChannel) {
        if (const BackendUser* user = storage.getUserById(channel.name)) {
            const QString name = user->getDisplayName();
            if (!name.isEmpty()) {
                return QStringLiteral("@") + name;
            }
        }
    }
    return forwardChannelLabel(channel);
}

QVector<ForwardDestination> forwardDestinations(const Storage& storage, int sourceType,
                                               const QString& sourceChannelId)
{
    QVector<ForwardDestination> rows;
    rows.reserve(storage.channels.size());
    for (BackendChannel* channel : storage.channels) {
        if (!channel || channel->delete_at || channel->id.isEmpty()
            || storage.channelMembershipUnconfirmed(channel->id)
            || !canForwardPostTo(sourceType, sourceChannelId, channel->id)) {
            continue;
        }
        if (channel->type != BackendChannel::publicChannel
            && channel->type != BackendChannel::privateChannel
            && channel->type != BackendChannel::directChannel
            && channel->type != BackendChannel::groupChannel) {
            continue;
        }

        ForwardDestination dest;
        dest.id = channel->id;
        dest.label = forwardDestinationLabel(*channel, storage);
        if (channel->type == BackendChannel::directChannel) {
            dest.userId = channel->name;
            const BackendUser* user = storage.getUserById(dest.userId);
            dest.unresolved = !user;
            if (user) {
                dest.search = user->username;
            }
        }
        dest.search += QLatin1Char(' ') + dest.label
            + QLatin1Char(' ') + channel->name;
        rows.push_back(std::move(dest));
    }

    std::sort(rows.begin(), rows.end(),
              [](const ForwardDestination& a, const ForwardDestination& b) {
        if (a.unresolved != b.unresolved) {
            return !a.unresolved;
        }
        const int cmp = QString::localeAwareCompare(a.label, b.label);
        return cmp < 0 || (cmp == 0 && a.id < b.id);
    });

    return rows;
}

QVector<ForwardDestination> forwardNewDirectDestinations(const Storage& storage,
    int sourceType, const QVector<const BackendUser*>& users)
{
    QVector<ForwardDestination> rows;
    if (sourceType != BackendChannel::publicChannel || !storage.loginUser)
        return rows;
    QSet<QString> seen;
    for (const auto* user : users) {
        if (!user || user->id.isEmpty() || user->delete_at || user->id == storage.loginUser->id
            || storage.getDirectChannelByUserId(user->id) || seen.contains(user->id))
            continue;
        seen.insert(user->id);
        const QString name = user->getDisplayName().isEmpty() ? user->username : user->getDisplayName();
        ForwardDestination row;
        row.userId = user->id;
        row.label = QCoreApplication::translate("Mattermost::ForwardPostDialog", "%1 (@%2) · New direct message")
            .arg(name, user->username);
        row.search = name + QLatin1Char(' ') + user->username;
        rows.append(std::move(row));
    }
    return rows;
}

// Native forwarding uses the canonical SiteURL and team-based permalink.
// The official browser also supports /_redirect/pl/<id> for navigation,
// but its redirect link is not recognized as a preview by this server
// metadata matcher; don't use it for the Forward payload.
QString nativeForwardPermalink(QString siteUrl,
                                      const QString& teamSlug,
                                      const QString& postId)
{
    static const QRegularExpression teamPattern(
        QStringLiteral("^[0-9a-z_-]{1,64}$"));
    static const QRegularExpression postPattern(
        QStringLiteral("^[a-z0-9]{26}$"));
    siteUrl = siteUrl.trimmed();
    const QUrl url(siteUrl, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != QLatin1String("https")
            && url.scheme() != QLatin1String("http"))
        || !url.userInfo().isEmpty() || !url.query().isEmpty()
        || !url.fragment().isEmpty()
        || !teamPattern.match(teamSlug).hasMatch()
        || !postPattern.match(postId).hasMatch()) {
        return {};
    }
    while (siteUrl.endsWith(QLatin1Char('/'))) {
        siteUrl.chop(1);
    }
    return siteUrl + QLatin1Char('/') + teamSlug
        + QStringLiteral("/pl/") + postId;
}

// Only suppress a technical permalink when the server supplied an authorized
// preview for that exact post. An absent/denied embed must leave the link
// visible rather than misleadingly pretending that forwarding succeeded.
QVector<PermalinkPreview> authorizedPermalinkPreviews(const QJsonArray& embeds, const QString& message)
{
    QVector<PermalinkPreview> result;
    if (embeds.isEmpty())
        return result;
    const auto segments = QuotedReplyFormat::splitMessageSegments(message, true);
    QSet<QString> seen;
    for (const auto& value : embeds) {
        const auto embed = value.toObject();
        if (embed.value(QStringLiteral("type")).toString() != QLatin1String("permalink"))
            continue;
        const auto data = embed.value(QStringLiteral("data")).toObject();
        const auto preview = data.value(QStringLiteral("post")).toObject();
        if (preview.isEmpty())
            continue;
        auto id = data.value(QStringLiteral("post_id")).toString();
        const auto bodyId = preview.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            id = bodyId;
        if (id.isEmpty() || (!bodyId.isEmpty() && bodyId != id) || seen.contains(id))
            continue;
        // Suppress quote-only references, but retain a preview if the same
        // destination also occurs in ordinary message prose. Fenced examples
        // do not turn a quote reference into an ordinary permalink.
        const QRegularExpression reference(QStringLiteral("/pl/") + QRegularExpression::escape(id)
            + QStringLiteral("(?![A-Za-z0-9_/-])"));
        bool inQuote = false;
        bool inProse = false;
        for (const auto& segment : segments) {
            if (segment.fenced || !reference.match(segment.text).hasMatch())
                continue;
            if (segment.quote)
                inQuote = true;
            else
                inProse = true;
        }
        if (inQuote && !inProse)
            continue;
        seen.insert(id);
        result.append({id, data.value(QStringLiteral("channel_display_name")).toString(), preview});
    }
    return result;
}

QString textWithPermalinkPreview(const QString& message, const QJsonArray& embeds)
{
    const int newline = message.lastIndexOf(QLatin1Char('\n'));
    const auto trailingLine = message.mid(newline + 1).trimmed();
    const QUrl url(trailingLine, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")))
        return message;
    const auto segments = QuotedReplyFormat::splitMessageSegments(message, true);
    if (segments.isEmpty() || segments.back().quote || segments.back().fenced)
        return message;
    for (const auto& preview : authorizedPermalinkPreviews(embeds, message))
        if (url.path().endsWith(QStringLiteral("/pl/") + preview.postId))
            return newline < 0 ? QString() : message.left(newline);
    return message;
}

// Forwarding is a normal post whose last line is the original permalink.
// The server generates its own permission-gated permalink preview.
QString forwardedPostText(const QString& comment, const QString& permalink)
{
    if (permalink.isEmpty()) {
        return {};
    }
    return comment.trimmed().isEmpty()
        ? permalink : comment + QLatin1Char('\n') + permalink;
}

QString forwardedCopyText(const QString& comment, const QString& original)
{
    if (original.isEmpty()) {
        return {};
    }
    return comment.trimmed().isEmpty()
        ? original : comment + QStringLiteral("\n\n") + original;
}

QJsonObject forwardedCopyProps(const QString& postId,
                               const QString& authorId,
                               const QString& teamId)
{
    QJsonObject props{
        {QStringLiteral("isForwarded"), true},
        {QStringLiteral("originalPostId"), postId},
        {QStringLiteral("originalAuthorId"), authorId},
    };
    if (!teamId.isEmpty()) {
        props.insert(QStringLiteral("current_team_id"), teamId);
    }
    return props;
}

ForwardedCopyInfo forwardedCopyInfo(const QJsonValue& props)
{
    ForwardedCopyInfo info;
    const QJsonObject object = props.toObject();
    if (object.value(QStringLiteral("isForwarded")) != QJsonValue(true)) {
        return info;
    }
    info.isForwarded = true;
    info.originalPostId =
        object.value(QStringLiteral("originalPostId")).toString();
    info.originalAuthorId =
        object.value(QStringLiteral("originalAuthorId")).toString();
    return info;
}

} // namespace Mattermost
