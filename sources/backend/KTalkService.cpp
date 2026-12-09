/**
 * @file KTalkService.cpp
 * @brief Native adapter for a server-provided KTalk Mattermost plugin.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#include "KTalkService.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QUrl>
#include <utility>

#include "backend/Backend.h"
#include "backend/types/BackendPost.h"
#include "backend/NetworkRequest.h"
#include "backend/QByteArrayCreator.h"
#include "backend/ServerUiService.h"
#include "backend/WebappPluginService.h"

namespace Mattermost {
namespace {

constexpr char KTalkMarker[] = "ktalk";
constexpr char MeetingEventSuffix[] = "_ktalk_meeting_started";
constexpr char StartMeetingSuffix[] = "api/v1/meetings";
constexpr char AppBarIconSuffix[] = "public/app-bar-icon.png";

Q_LOGGING_CATEGORY(lcKTalk, "mattermost.ktalk")

bool isKTalkPlugin(const WebappPluginManifest& manifest)
{
    const auto containsMarker = [](const QString& value) {
        return value.contains(QLatin1String(KTalkMarker), Qt::CaseInsensitive);
    };

    return containsMarker(manifest.id)
        || containsMarker(manifest.name)
        || containsMarker(manifest.description)
        || containsMarker(manifest.bundlePath);
}

QString pluginPath(const QString& pluginId, const QString& suffix)
{
    if (pluginId.isEmpty()) {
        return {};
    }
    return QStringLiteral("plugins/") + pluginId + QLatin1Char('/') + suffix;
}

QString meetingStartedEvent(const QString& pluginId)
{
    return pluginId.isEmpty()
        ? QString()
        : QStringLiteral("custom_") + pluginId
            + QLatin1String(MeetingEventSuffix);
}

QString responseError(const QByteArray& data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);
    if (!document.isObject()) {
        return QString::fromUtf8(data).trimmed();
    }

    const QJsonObject object = document.object();
    const QJsonValue error = object.value(QStringLiteral("error"));
    if (error.isString()) {
        return error.toString();
    }
    if (!error.isNull() && !error.isUndefined()) {
        return QString::fromUtf8(
            QJsonDocument(error.toObject()).toJson(QJsonDocument::Compact));
    }
    return object.value(QStringLiteral("message")).toString();
}

QUrl httpUrl(const QString& value)
{
    const QUrl url(value);
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != QLatin1String("https")
            && url.scheme() != QLatin1String("http"))) {
        return {};
    }
    return url;
}

} // namespace

KTalkService& KTalkService::instance(Backend& backend)
{
    auto* integration = backend.findChild<KTalkService*>(
        QString(), Qt::FindDirectChildrenOnly);
    if (!integration) {
        integration = new KTalkService(backend);
    }
    return *integration;
}

KTalkService::KTalkService(Backend& backend)
    : QObject(&backend)
    , backend_(backend)
    , httpConnector_(&backend.networkSession())
{
    auto& plugins = WebappPluginService::instance(backend_);
    connect(&plugins, &WebappPluginService::pluginsChanged,
            this, &KTalkService::refreshAvailability);

    auto& serverUi = ServerUiService::instance(backend_);
    connect(&serverUi, &ServerUiService::customWebSocketEventReceived,
            this,
            [this](const QString& eventName,
                   const QJsonObject& data,
                   const QJsonObject&) {
        handleCustomWebSocketEvent(eventName, data);
    });

    refreshAvailability();
    plugins.ensureLoaded();
}

void KTalkService::refreshAvailability()
{
    const bool wasAvailable = isAvailable();
    const auto& plugins = WebappPluginService::instance(backend_).plugins();
    QString detectedPluginId;
    for (const WebappPluginManifest& manifest : plugins) {
        if (isKTalkPlugin(manifest)) {
            detectedPluginId = manifest.id;
            break;
        }
    }

    if (pluginId_ != detectedPluginId) {
        httpConnector_.reset();
        pluginId_ = detectedPluginId;
        iconRequested_ = false;
        iconData_.clear();
        emit iconChanged();
    }

    const bool available = isAvailable();
    if (wasAvailable != available) {
        emit availabilityChanged(available);
    }

    if (available) {
        qCDebug(lcKTalk) << "Native KTalk integration enabled by server discovery";
    }
}

void KTalkService::requestIcon()
{
    if (iconRequested_ || pluginId_.isEmpty()) {
        return;
    }
    iconRequested_ = true;

    const QString requestedPluginId = pluginId_;
    NetworkRequest request(
        backend_.networkSession(), QString(), pluginPath(requestedPluginId, QLatin1String(AppBarIconSuffix)), true);
    request.setPriority(QNetworkRequest::LowPriority);
    httpConnector_.get(request, HttpResponseCallback(
        [this, requestedPluginId](QVariant status, QByteArray data) {
            if (requestedPluginId != pluginId_) {
                return;
            }
            if (status.toInt() != QNetworkReply::NoError || data.isEmpty()) {
                qCDebug(lcKTalk) << "KTalk icon request failed";
                return;
            }

            iconData_ = std::move(data);
            emit iconChanged();
        }));
}

bool KTalkService::supports(const BackendPost& post)
{
    return post.type == QLatin1String("custom_ktalk_meeting");
}

KTalkService::Meeting KTalkService::meeting(const BackendPost& post)
{
    if (!supports(post) || post.isDeleted || post.delete_at != 0)
        return {};
    const auto props = post.props.toObject();
    return {httpUrl(props.value(QStringLiteral("meeting_link")).toString()),
            props.value(QStringLiteral("meeting_topic")).toString().trimmed(),
            props.value(QStringLiteral("meeting_id")).toString().trimmed(),
            props.value(QStringLiteral("meeting_personal")).toBool()};
}

void KTalkService::startMeeting(const QString& channelId, const QString& rootId,
                                bool callEveryone, Completion completion)
{
    if (channelId.isEmpty() || !isAvailable()) {
        if (completion)
            completion(tr("KTalk integration is not available on this server."));
        return;
    }
    QJsonObject payload {
        {QStringLiteral("channel_id"), channelId},
        {QStringLiteral("topic"), QString()},
        {QStringLiteral("root_id"), rootId},
        {QStringLiteral("call_everyone"), callEveryone},
    };
    const QString activePluginId = pluginId_;
    NetworkRequest request(
        backend_.networkSession(), QString(), pluginPath(activePluginId, QLatin1String(StartMeetingSuffix)));
    httpConnector_.post(request, payload, HttpResponseCallback(
        [this, activePluginId, completion = std::move(completion)](QVariant status,
                                            QByteArray data, const QNetworkReply& reply) {
            if (activePluginId != pluginId_)
                return;
            QString error = responseError(data);
            if (status.toInt() != QNetworkReply::NoError && error.isEmpty()) {
                error = reply.errorString();
                if (error.isEmpty())
                    error = tr("Error occurred while starting the KTalk meeting.");
            }
            if (error.isEmpty())
                qCDebug(lcKTalk) << "KTalk meeting creation accepted";
            if (completion)
                completion(error);
        }));
}

void KTalkService::handleCustomWebSocketEvent(const QString& eventName, const QJsonObject& data)
{
    if (!isAvailable() || eventName != meetingStartedEvent(pluginId_))
        return;
    const auto url = httpUrl(data.value(QStringLiteral("meeting_url")).toString());
    if (url.isEmpty()) {
        qCWarning(lcKTalk) << "KTalk meeting-start event has no valid meeting_url";
        return;
    }
    emit meetingStarted(url);
}

} // namespace Mattermost
