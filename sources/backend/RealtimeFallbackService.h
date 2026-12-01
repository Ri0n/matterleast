#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

namespace Mattermost {

class Backend;
class BackendChannel;
class PostRepository;

// HTTP fallback: timely history for requested channels; infrequent account activity snapshots.
// The protocol client does not know about active conversations or views.
class RealtimeFallbackService final : public QObject
{
private:
    friend class PostRepository;
    RealtimeFallbackService(Backend& backend, PostRepository& repository);
    void watch(QObject& consumer, BackendChannel& channel);
    void unwatch(QObject* consumer);
    bool hasDemand(const QString& channelId) const;
    void startPolling();
    void stopPolling();
    void pollNow();
    void pollChannel(BackendChannel& channel);
    void pollActivity();
    bool activityPollingAllowed() const;

    struct Watch {
        QPointer<BackendChannel> channel;
        QMetaObject::Connection destroyed;
    };
    Backend& backend;
    PostRepository& repository;
    QTimer pollTimer;
    QTimer activityTimer;
    quint64 activityGeneration = 0;
    bool activityInFlight = false;
    QHash<QObject*, Watch> watches;
    QSet<QString> requestsInFlight;
    bool polling = false;
};

} // namespace Mattermost
