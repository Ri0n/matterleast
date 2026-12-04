#include "Backend.h"
#include "NetworkRequest.h"
#include "QByteArrayCreator.h"

#include <utility>

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>

namespace Mattermost {

void Backend::retrieveJoinableTeams(std::function<void(QJsonArray)> callback, std::function<void()> failed)
{
    retrieveJoinableTeamsPage(0, {}, {}, std::move(callback), std::move(failed));
}

void Backend::retrieveJoinableTeamsPage(int page, QJsonArray accumulated, QSet<QString> seen,
    std::function<void(QJsonArray)> callback, std::function<void()> failed)
{
    const auto fail = [callback, failed] {
        if (failed) failed();
        else if (callback) callback({});
    };
    if (_sessionEndingNotified || _networkSession.retired()) {
        fail();
        return;
    }
    NetworkRequest request(_networkSession, QStringLiteral("teams?per_page=200&page=%1").arg(page));
    const QPointer<Backend> guard(this);
    httpConnector.get(request, HttpResponseCallback(
        [guard, page, accumulated = std::move(accumulated), seen = std::move(seen),
            callback = std::move(callback), failed = std::move(failed), fail]
        (const QJsonDocument& doc, const QNetworkReply& reply) mutable {
            if (!guard || guard->_sessionEndingNotified || guard->_networkSession.retired()
                || reply.error() != QNetworkReply::NoError || !doc.isArray()) {
                fail();
                return;
            }
            const auto rows = doc.array();
            const auto before = seen.size();
            for (const auto& value : rows) {
                const auto id = value.toObject().value(QStringLiteral("id")).toString();
                if (id.isEmpty() || seen.contains(id))
                    continue;
                seen.insert(id);
                accumulated.append(value);
            }
            if (rows.size() < 200) {
                if (callback) callback(std::move(accumulated));
                return;
            }
            // Avoid an endless request loop if a proxy/server ignores page.
            if (seen.size() == before) {
                fail();
                return;
            }
            guard->retrieveJoinableTeamsPage(page + 1, std::move(accumulated),
                std::move(seen), std::move(callback), std::move(failed));
        }));
}

void Backend::joinTeam(const QString& teamId, StatusUpdateResult callback)
{
    if (teamId.isEmpty() || !storage.loginUser) {
        if (callback) callback(false, tr("Team is not available."));
        return;
    }
    if (storage.getTeamById(teamId)) {
        if (callback) callback(true, {});
        return;
    }

    QJsonObject payload {
        {QStringLiteral("user_id"), getLoginUser().id},
        {QStringLiteral("team_id"), teamId},
    };
    NetworkRequest request(_networkSession, QStringLiteral("teams/") + teamId
                           + QStringLiteral("/members"));
    const QPointer<Backend> guard(this);
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [guard, teamId, callback = std::move(callback)](const QJsonDocument&, const QNetworkReply& reply) {
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool success = guard && !guard->_networkSession.retired()
                && reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
            // The websocket user-added event normally resolves the new team.
            // Fetch after a confirmed join as a fallback, never after rejection.
            if (guard && success && !guard->storage.getTeamById(teamId))
                guard->retrieveTeam(teamId);
            if (callback)
                callback(success, success || reply.error() == QNetworkReply::OperationCanceledError
                    ? QString() : reply.errorString());
        }));
}

} // namespace Mattermost
