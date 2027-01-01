/**
 * @file WebappPluginService.h
 * @brief Discovery of active Mattermost webapp plugins.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <QObject>
#include <QString>
#include <QVector>

#include "HTTPConnector.h"

namespace Mattermost {

class Backend;

/** Metadata returned by GET /api/v4/plugins/webapp. */
struct WebappPluginManifest {
    QString id;
    QString name;
    QString description;
    QString bundlePath;
};

/**
 * Keeps the server-advertised set of active webapp plugins.
 *
 * Native integrations use this as discovery only. We deliberately do not
 * execute arbitrary plugin JavaScript in the Qt client; an integration adapter
 * can instead derive its server paths from the advertised runtime plugin id.
 */
class WebappPluginService final : public QObject
{
    Q_OBJECT
public:
    static WebappPluginService& instance(Backend& backend);

    const QVector<WebappPluginManifest>& plugins() const { return plugins_; }

    /** Load manifests once, coalescing concurrent callers. */
    void ensureLoaded();
    /** Force a fresh manifest snapshot, coalescing with an in-flight load. */
    void refresh();
    /** Cancel requests and forget all state from the current login session. */
    void clear();

signals:
    void pluginsChanged();

private:
    explicit WebappPluginService(Backend& backend);

    Backend& _backend;
    HTTPConnector httpConnector_;
    QVector<WebappPluginManifest> plugins_;
    bool loaded_ = false;
    bool loading_ = false;
};

} // namespace Mattermost
