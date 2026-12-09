/**
 * @file KTalkService.h
 * @brief Native adapter for a server-provided KTalk Mattermost plugin.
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

#include <functional>
#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include "backend/HTTPConnector.h"

namespace Mattermost {

class Backend;
class BackendPost;

// Session-scoped protocol adapter shared by Widgets and Quick.
class KTalkService final : public QObject
{
    Q_OBJECT
public:
    using Completion = std::function<void(const QString& error, const QUrl& url)>;
    struct Meeting {
        QUrl link;
        QString topic;
        QString id;
        bool personal = false;
    };

    static KTalkService& instance(Backend& backend);
    static bool supports(const BackendPost& post);
    static Meeting meeting(const BackendPost& post);
    bool isAvailable() const { return !pluginId_.isEmpty(); }
    const QByteArray& iconData() const { return iconData_; }
    void requestIcon();
    void startMeeting(const QString& channelId, const QString& rootId,
                      bool callEveryone, Completion completion);

signals:
    void availabilityChanged(bool available);
    void iconChanged();

private:
    explicit KTalkService(Backend& backend);
    void refreshAvailability();
    void finishMeeting(const QString& error, const QUrl& url = {});

    Backend& backend_;
    HTTPConnector httpConnector_;
    QString pluginId_;
    QByteArray iconData_;
    bool iconRequested_ = false;
    Completion pendingMeeting_;
    QTimer meetingDeadline_;
    quint64 meetingGeneration_ = 0;
    QString meetingChannel_, meetingRoot_;
    QUrl eventMeetingUrl_;
    bool meetingAccepted_ = false;
};

} // namespace Mattermost
