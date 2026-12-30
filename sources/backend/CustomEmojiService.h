/*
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

#include <QCache>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>

#include "HTTPConnector.h"

namespace Mattermost {

class Backend;
class EmojiRegistry;

/** Lazily resolves custom emoji names encountered by message rendering. */
class CustomEmojiService final : public QObject
{
    Q_OBJECT
public:
    static CustomEmojiService& instance(Backend& backend);

    void ensureEmoji(const QString& name);
    void resetSession();
    void setRegistry(EmojiRegistry* registry);
    /** Search the server-side custom-emoji catalog and cache matching images. */
    void searchEmojis(const QString& term);

    /**
     * Load the first browse page only when the user opens the Custom picker
     * category. This preserves browsing without eager startup downloads.
     */
    void ensureBrowsePageLoaded();
    void requestBrowsePage(int page);

signals:
    void browsePageReady(int page, const QStringList& names, bool hasMore);
    void browsePageFailed(int page);

private:
    explicit CustomEmojiService(Backend& backend);

    void flushPendingNames();
    void lookupNamesIndividually(const QSet<QString>& names);
    void ensureImage(const QString& id, const QString& name);
    static bool isValidCustomEmojiName(const QString& name);

    Backend& _backend;
    HTTPConnector _httpConnector;
    QSet<QString> _pendingNames;
    QSet<QString> _inFlightNames;
    QCache<QString, char> _missingNames;
    QSet<QString> _searchesInFlight;
    QPointer<EmojiRegistry> _registry;
    bool _flushScheduled = false;
    bool _batchLookupSupported = true;
    QSet<int> _browsePagesInFlight;
    bool _browsePageRequested = false;
    qint64 _bytesSinceDiskPrune = 0;
};

} // namespace Mattermost
