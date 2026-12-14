#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

namespace Mattermost {

class Storage;
class BackendChannel;
class BackendUser;

// Public-channel messages can be forwarded elsewhere; private/DM/GM posts
// can only be forwarded within their original conversation.
bool canForwardPostTo(int sourceType, const QString& sourceChannelId,
                      const QString& targetChannelId);

// One local destination projection for Widgets and Quick. Keep identity,
// search labels and privacy filtering out of frontend-specific dialogs.
struct ForwardDestination {
    QString id;
    QString label;
    QString search;
    QString userId;
    bool unresolved = false;
};
QString forwardChannelLabel(const BackendChannel& channel);
QString forwardDestinationLabel(const BackendChannel& channel, const Storage& storage);
QVector<ForwardDestination> forwardDestinations(const Storage& storage, int sourceType,
                                               const QString& sourceChannelId);

// Search results for people who do not yet have a direct conversation.
QVector<ForwardDestination> forwardNewDirectDestinations(const Storage& storage,
    int sourceType, const QVector<const BackendUser*>& users);

// Native server-embeddable canonical permalink. Never use the connection
// hostname or /_redirect/pl/; Mattermost matches the configured SiteURL.
QString nativeForwardPermalink(QString siteUrl, const QString& teamSlug,
                               const QString& postId);

// A server-authorized preview is present only when the embed contains the
// actual post snapshot. Never resolve withheld embeds from this projection.
struct PermalinkPreview {
    QString postId;
    QString channelName;
    QJsonObject post;
};
QVector<PermalinkPreview> authorizedPermalinkPreviews(const QJsonArray& embeds,
                                                     const QString& message = {});

// Only suppress the trailing link for an authorized server permalink embed.
QString textWithPermalinkPreview(const QString& message,
                                const QJsonArray& embeds);

QString forwardedPostText(const QString& comment, const QString& permalink);

// Standalone copy mode has no URL: official clients receive normal Markdown.
QString forwardedCopyText(const QString& comment, const QString& original);
QJsonObject forwardedCopyProps(const QString& postId,
                               const QString& authorId,
                               const QString& teamId);

// Incoming standalone forwards are identified by their post props, not
// by the sending client's local forwarding preference.
struct ForwardedCopyInfo {
    bool isForwarded = false;
    QString originalPostId;
    QString originalAuthorId;
};
ForwardedCopyInfo forwardedCopyInfo(const QJsonValue& props);

} // namespace Mattermost
