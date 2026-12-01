#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

namespace Mattermost {

class Backend;
class BackendChannel;

// Optional HTTP fallback for explicitly subscribed channel consumers.
// The protocol client does not know about active conversations or views.
class RealtimeFallbackService final : public QObject
{
    Q_OBJECT
public:
    static void setDemand(Backend& backend, QObject& consumer,
                          BackendChannel& channel, bool enabled);

private:
    explicit RealtimeFallbackService(Backend& backend);
    void watch(QObject& consumer, BackendChannel& channel);
    void unwatch(QObject* consumer);
    void startPolling();
    void stopPolling();
    void pollNow();
    void pollChannel(BackendChannel& channel);

    struct Watch {
        QPointer<BackendChannel> channel;
        QMetaObject::Connection destroyed;
    };
    Backend& backend;
    QTimer pollTimer;
    QHash<QObject*, Watch> watches;
    QSet<QString> requestsInFlight;
    bool polling = false;
};

} // namespace Mattermost
