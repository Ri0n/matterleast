#include "UserPreferencesSync.h"

#include <QJsonDocument>
#include <QNetworkReply>
#include <QPointer>
#include <utility>

#include "backend/HTTPConnector.h"
#include "backend/NetworkRequest.h"
#include "backend/NetworkSessionContext.h"
#include "backend/QByteArrayCreator.h"

namespace Mattermost {

UserPreferencesSync::UserPreferencesSync(NetworkSessionContext& session, HTTPConnector& transport)
    : _session(session), _transport(transport)
{
    _retry.setSingleShot(true);
    connect(&_retry, &QTimer::timeout, this, &UserPreferencesSync::refresh);
}

void UserPreferencesSync::start(const QString& userId)
{
    reset();
    _userId = userId;
}

void UserPreferencesSync::reset()
{
    ++_epoch;
    _retry.stop();
    _userId.clear();
    _values.clear();
    _queue.clear();
    _active = {};
    _loaded = _reading = _dirty = _refreshRequested = _writing = _conflict = false;
}

UserPreferencesSync::Key UserPreferencesSync::key(const QJsonObject& object)
{
    return {object.value("category").toString(), object.value("name").toString()};
}

QJsonArray UserPreferencesSync::accepted(const QJsonArray& entries) const
{
    QJsonArray result;
    if (_userId.isEmpty())
        return result;
    for (const auto& entry : entries) {
        const auto object = entry.toObject();
        if (object.value("user_id").toString() == _userId
            && !object.value("category").toString().isEmpty()
            && object.value("name").isString())
            result.append(object);
    }
    return result;
}

QJsonArray UserPreferencesSync::snapshot() const
{
    QJsonArray result;
    for (auto it = _values.cbegin(); it != _values.cend(); ++it)
        result.append(it.value());
    return result;
}

void UserPreferencesSync::refresh()
{
    if (_userId.isEmpty() || _session.retired())
        return;
    _retry.stop();
    if (!_reading)
        _refreshRequested = true;
    pump();
}

void UserPreferencesSync::ensureLoaded()
{
    if (!_loaded)
        refresh();
}

void UserPreferencesSync::pump()
{
    if (_userId.isEmpty() || _session.retired() || _writing)
        return;
    if (!_queue.isEmpty()) {
        write();
    } else if (_refreshRequested && !_reading) {
        fetch();
    }
}

void UserPreferencesSync::fetch()
{
    _refreshRequested = false;
    _reading = true;
    _dirty = false;
    NetworkRequest request(_session, QStringLiteral("users/") + _userId + QStringLiteral("/preferences"));
    _transport.get(request, HttpResponseCallback(
        [guard = QPointer<UserPreferencesSync>(this), epoch = _epoch]
        (const QJsonDocument& doc, const QNetworkReply& reply) {
        if (!guard || guard->_epoch != epoch)
            return;
        guard->_reading = false;
        if (reply.error() != QNetworkReply::NoError || !doc.isArray()) {
            guard->_retry.start(5000);
            return;
        }
        if (guard->_dirty || guard->_writing || !guard->_queue.isEmpty()) {
            // REST has no cursor shared with WS. Never publish a snapshot
            // that could predate an observed mutation; coalesce a fresh read.
            guard->_refreshRequested = true;
            guard->pump();
            return;
        }
        guard->_values.clear();
        for (const auto& entry : guard->accepted(doc.array())) {
            const auto object = entry.toObject();
            guard->_values.insert(key(object), object);
        }
        guard->_loaded = true;
        const auto values = guard->snapshot();
        emit guard->snapshotReceived(values);
        if (guard && guard->_epoch == epoch)
            guard->pump();
    }));
}

void UserPreferencesSync::apply(const QJsonArray& entries, bool deleted)
{
    for (const auto& entry : entries) {
        const auto object = entry.toObject();
        if (deleted)
            _values.remove(key(object));
        else
            _values.insert(key(object), object);
    }
    if (!entries.isEmpty())
        emit changed(entries, deleted);
}

void UserPreferencesSync::receive(const QJsonArray& preferences, bool deleted)
{
    const auto entries = accepted(preferences);
    if (entries.isEmpty())
        return;
    if (_reading)
        _dirty = true;
    if (_writing) {
        for (const auto& entry : entries) {
            const auto object = entry.toObject();
            for (const auto& pending : _active.payload) {
                const auto expected = pending.toObject();
                if (key(object) == key(expected)
                    && (deleted != _active.deleted
                        || (!deleted && object.value("value") != expected.value("value"))))
                    _conflict = true;
            }
        }
    }
    apply(entries, deleted);
}

void UserPreferencesSync::set(const BackendUserPreferences& preference, Completion done)
{
    setMany({preference}, std::move(done));
}

void UserPreferencesSync::setMany(const QVector<BackendUserPreferences>& preferences, Completion done)
{
    enqueue(preferences, false, std::move(done));
}

void UserPreferencesSync::remove(const BackendUserPreferences& preference, Completion done)
{
    enqueue({preference}, true, std::move(done));
}

void UserPreferencesSync::enqueue(const QVector<BackendUserPreferences>& preferences, bool deleted, Completion done)
{
    if (_userId.isEmpty() || _session.retired() || preferences.isEmpty()) {
        if (done)
            done(false);
        return;
    }
    QJsonArray payload;
    for (const auto& preference : preferences)
        payload.append(QJsonObject{{"user_id", _userId}, {"category", preference.category},
                                  {"name", preference.name}, {"value", preference.value}});
    if (!done && payload.size() == 1) {
        // Replaying a durable pending edit while its identical request is
        // queued/in flight is a no-op. A different edit must follow it.
        const auto target = key(payload.first().toObject());
        const auto touches = [&target](const Mutation& mutation) {
            for (const auto& entry : mutation.payload)
                if (key(entry.toObject()) == target)
                    return true;
            return false;
        };
        bool found = false;
        for (auto i = _queue.size(); i > 0; --i) {
            auto& queued = _queue[i - 1];
            if (!touches(queued))
                continue;
            if (queued.payload == payload && queued.deleted == deleted)
                return;
            if (!queued.done && queued.payload.size() == 1) {
                // Coalesce unsent event-only edits of the same key. Keep
                // explicit completion callbacks and multi-key batches intact.
                queued = Mutation{payload, deleted, {}};
                return;
            }
            found = true;
            break;
        }
        if (!found && _writing && _active.payload == payload && _active.deleted == deleted)
            return;
    }
    _queue.enqueue(Mutation{payload, deleted, std::move(done)});
    pump();
}

void UserPreferencesSync::write()
{
    _active = _queue.dequeue();
    _writing = true;
    _conflict = false;
    if (_reading)
        _dirty = true;
    NetworkRequest request(_session, QStringLiteral("users/") + _userId
        + (_active.deleted ? QStringLiteral("/preferences/delete") : QStringLiteral("/preferences")));
    const auto completed = HttpResponseCallback(
        [guard = QPointer<UserPreferencesSync>(this), epoch = _epoch]
        (const QJsonDocument&, const QNetworkReply& reply) {
        if (!guard || guard->_epoch != epoch)
            return;
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
        const auto mutation = guard->_active;
        if (ok && guard->_reading)
            guard->_dirty = true;
        // Acknowledge the exact owned value before publishing its delta.
        // Domain owners can now remove their durable optimistic overlay.
        for (const auto& entry : mutation.payload) {
            const auto object = entry.toObject();
            const auto target = key(object);
            bool superseded = false;
            for (const auto& queued : std::as_const(guard->_queue)) {
                for (const auto& pending : queued.payload) {
                    if (key(pending.toObject()) == target) {
                        superseded = true;
                        break;
                    }
                }
                if (superseded)
                    break;
            }
            if (superseded)
                continue;
            const QJsonValue value = mutation.deleted ? QJsonValue(QJsonValue::Null) : object.value("value");
            emit guard->writeFinished(object.value("category").toString(),
                                      object.value("name").toString(), value, ok);
            if (!guard || guard->_epoch != epoch)
                return;
        }
        if (ok) {
            if (guard->_conflict)
                guard->_refreshRequested = true;
            else
                guard->apply(mutation.payload, mutation.deleted);
        }
        if (!guard || guard->_epoch != epoch)
            return;
        if (mutation.done)
            mutation.done(ok);
        if (!guard || guard->_epoch != epoch)
            return;
        guard->_active = {};
        guard->_writing = false;
        guard->pump();
    });
    if (_active.deleted)
        _transport.post(request, QByteArrayCreator(_active.payload), completed);
    else
        _transport.put(request, QByteArrayCreator(_active.payload), completed);
}

} // namespace Mattermost
