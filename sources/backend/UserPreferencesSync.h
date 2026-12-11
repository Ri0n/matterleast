#pragma once

#include <functional>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QPair>
#include <QObject>
#include <QQueue>
#include <QTimer>
#include <QVector>

#include "backend/types/BackendUser.h"

namespace Mattermost {
class HTTPConnector;
class NetworkSessionContext;

// One authenticated user's preference stream. All REST/WS ordering,
// request coalescing and transport lifetime fences stay inside this class.
// Consumers own domain projections and, if necessary, durable offline edits.
class UserPreferencesSync final : public QObject
{
    Q_OBJECT
public:
    using Completion = std::function<void(bool)>;
    UserPreferencesSync(NetworkSessionContext& session, HTTPConnector& transport);
    void start(const QString& userId);
    void reset();
    void refresh();
    void ensureLoaded();
    bool loaded() const { return _loaded; }
    QJsonArray snapshot() const;
    void set(const BackendUserPreferences& preference, Completion done = {});
    void setMany(const QVector<BackendUserPreferences>& preferences, Completion done = {});
    void remove(const BackendUserPreferences& preference, Completion done = {});
    // Protocol input, never exposed to application projections as raw WS.
    void receive(const QJsonArray& preferences, bool deleted);

signals:
    void snapshotReceived(const QJsonArray& preferences);
    void changed(const QJsonArray& preferences, bool deleted);
    // Completion of the latest submitted mutation of this key. Older
    // superseded writes still invoke their explicit completion callback.
    void writeFinished(const QString& category, const QString& name,
                       const QJsonValue& value, bool success);

private:
    using Key = QPair<QString, QString>;
    struct Mutation {
        QJsonArray payload;
        bool deleted = false;
        Completion done;
    };
    void enqueue(const QVector<BackendUserPreferences>& preferences, bool deleted, Completion done);
    void pump();
    void fetch();
    void write();
    QJsonArray accepted(const QJsonArray& entries) const;
    void apply(const QJsonArray& entries, bool deleted);
    static Key key(const QJsonObject& object);

    NetworkSessionContext& _session;
    HTTPConnector& _transport;
    QString _userId;
    QMap<Key, QJsonObject> _values;
    QQueue<Mutation> _queue;
    Mutation _active;
    QTimer _retry;
    quint64 _epoch = 0;
    bool _loaded = false;
    bool _reading = false;
    bool _dirty = false;
    bool _refreshRequested = false;
    bool _writing = false;
    bool _conflict = false;
};
}
