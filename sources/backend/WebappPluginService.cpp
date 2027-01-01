/**
 * @file WebappPluginService.cpp
 * @brief Discovery of active Mattermost webapp plugins.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#include "WebappPluginService.h"

#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QSet>

#include "Backend.h"
#include "NetworkRequest.h"

namespace Mattermost {
namespace {

Q_LOGGING_CATEGORY(lcWebappPlugins, "mattermost.plugins")

} // namespace

WebappPluginService& WebappPluginService::instance(Backend& backend)
{
    auto* service = backend.findChild<WebappPluginService*>(
        QString(), Qt::FindDirectChildrenOnly);
    if (!service) {
        service = new WebappPluginService(backend);
    }
    return *service;
}

WebappPluginService::WebappPluginService(Backend& backend)
    : QObject(&backend)
    , _backend(backend)
    , httpConnector_(&backend.networkSession())
{
}

void WebappPluginService::ensureLoaded()
{
    if (!loaded_)
        refresh();
}

void WebappPluginService::refresh()
{
    if (loading_)
        return;
    loading_ = true;

    NetworkRequest request(_backend.networkSession(), QStringLiteral("plugins/webapp"));
    httpConnector_.get(request, HttpResponseCallback(
        [this](QVariant status, const QJsonDocument& document) {
            if (status.toInt() != QNetworkReply::NoError || !document.isArray()) {
                qCWarning(lcWebappPlugins)
                    << "Failed to retrieve webapp plugin manifests, status="
                    << status.toInt();
                loading_ = false;
                return;
            }

            QVector<WebappPluginManifest> manifests;
            QSet<QString> seenIds;
            for (const QJsonValue& value : document.array()) {
                if (!value.isObject()) {
                    continue;
                }

                const QJsonObject object = value.toObject();
                WebappPluginManifest manifest;
                manifest.id = object.value(QStringLiteral("id")).toString();
                if (manifest.id.isEmpty() || seenIds.contains(manifest.id)) {
                    continue;
                }

                manifest.name = object.value(QStringLiteral("name")).toString();
                manifest.description = object.value(QStringLiteral("description")).toString();
                manifest.bundlePath = object.value(QStringLiteral("webapp")).toObject()
                    .value(QStringLiteral("bundle_path")).toString();

                seenIds.insert(manifest.id);
                manifests.push_back(std::move(manifest));
            }

            plugins_ = std::move(manifests);
            loaded_ = true;

            qCDebug(lcWebappPlugins) << "Discovered" << plugins_.size()
                                    << "active webapp plugins";

            emit pluginsChanged();
            loading_ = false;
        }));
}

void WebappPluginService::clear()
{
    httpConnector_.reset();
    plugins_.clear();
    loaded_ = false;
    loading_ = false;

    emit pluginsChanged();
}

} // namespace Mattermost
