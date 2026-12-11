#include "Backend.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <utility>

#include "ChannelTopicPolicy.h"
#include "ChannelNamePolicy.h"
#include "types/BackendChannelProperties.h"
#include "QByteArrayCreator.h"
#include "NetworkRequest.h"
#include "types/BackendChannel.h"

namespace Mattermost {

void Backend::editChannelHeader(BackendChannel& channel, const QString& header,
                                StatusUpdateResult callback)
{
    if (!ChannelTopicPolicy::valid(header)) {
        if (callback) {
            callback(false, tr("Channel topic must not exceed 1024 characters."));
        }
        return;
    }

    QJsonObject patch;
    if (ChannelTopicPolicy::changed(channel.header, header))
        patch.insert(QStringLiteral("header"), header);
    patchChannelProperties(channel, patch, std::move(callback));
}

void Backend::editChannelProperties(BackendChannel& channel, const BackendChannelProperties& newProperties,
                                    StatusUpdateResult callback)
{
    const auto name = newProperties.displayName.trimmed();
    if (!validChannelDisplayName(name) || !ChannelTopicPolicy::valid(newProperties.header)) {
        if (callback) callback(false, tr("Enter a channel name and a topic of at most 1024 characters."));
        return;
    }
    QJsonObject patch;
    if (name != channel.display_name)
        patch.insert(QStringLiteral("display_name"), name);
    if (newProperties.header != channel.header)
        patch.insert(QStringLiteral("header"), newProperties.header);
    if (newProperties.purpose != channel.purpose)
        patch.insert(QStringLiteral("purpose"), newProperties.purpose);
    patchChannelProperties(channel, patch, std::move(callback));
}

void Backend::patchChannelProperties(BackendChannel& channel, const QJsonObject& patch,
                                     StatusUpdateResult callback)
{
    if (channel.id.isEmpty() || channel.type == BackendChannel::unknown) {
        if (callback) callback(false, tr("Invalid channel."));
        return;
    }
    if (patch.isEmpty()) {
        if (callback) callback(true, {});
        return;
    }

    const QString channelId = channel.id;
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channelId
                           + QStringLiteral("/patch"));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    // Send only changed fields, never overwrite unrelated server properties.
    QPointer<Backend> backendGuard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    httpConnector.put(request, patch, HttpResponseCallback(
        [backendGuard, channelGuard, channelId, patch, callback = std::move(callback)]
        (const QJsonDocument& response, const QNetworkReply& reply) {
        if (!backendGuard || !channelGuard) return;

        const int status = reply.attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool httpOk = reply.error() == QNetworkReply::NoError
            && status >= 200 && status < 300;

        if (!httpOk) {
            const QString reason = status == 403
                ? QObject::tr("You do not have permission to edit this channel.")
                : response.isObject()
                    ? response.object().value(QStringLiteral("message")).toString()
                    : QString();
            if (callback) {
                callback(false, !reason.isEmpty() ? reason
                    : reply.errorString().isEmpty()
                        ? QObject::tr("Could not update the channel.")
                        : reply.errorString());
            }
            return;
        }

        const auto result = response.object();
        if (!response.isObject() || result.value(QStringLiteral("id")).toString() != channelId) {
            if (callback) callback(false, QObject::tr("The server returned an invalid channel update."));
            return;
        }
        for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
            if (!result.value(it.key()).isString()) {
                if (callback) callback(false, QObject::tr("The server returned an invalid channel update."));
                return;
            }
        }
        if (patch.contains(QStringLiteral("header")))
            channelGuard->header = result.value(QStringLiteral("header")).toString();
        if (patch.contains(QStringLiteral("display_name")))
            channelGuard->display_name = result.value(QStringLiteral("display_name")).toString();
        if (patch.contains(QStringLiteral("purpose")))
            channelGuard->purpose = result.value(QStringLiteral("purpose")).toString();
        emit channelGuard->onUpdated();
        if (callback) callback(true, {});
    }));
}

} // namespace Mattermost
