#include "Backend.h"
#include "PostCreateService.h"
#include "NetworkRequest.h"
#include "CustomEmojiService.h"
#include <QNetworkReply>
#include <QDebug>

#include "UserProfileService.h"
#include "WebappPluginService.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"

namespace Mattermost {
namespace {

// Validate the complete authoritative snapshot before destructive reconciliation.
bool validTeamSnapshot(const QJsonArray& teams)
{
    QSet<QString> ids;
    for (const auto& value : teams) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (id.isEmpty() || ids.contains(id))
            return false;
        ids.insert(id);
    }
    return true;
}

bool validChannelSnapshot(const QJsonArray& teams, const QJsonArray& channels)
{
    QSet<QString> teamIds;
    for (const auto& value : teams)
        teamIds.insert(value.toObject().value(QStringLiteral("id")).toString());
    QSet<QString> channelIds;
    for (const auto& value : channels) {
        const auto channel = value.toObject();
        const QString id = channel.value(QStringLiteral("id")).toString();
        const auto type = BackendChannel::getChannelType(channel);
        if (id.isEmpty() || channelIds.contains(id) || type == BackendChannel::unknown)
            return false;
        if ((type == BackendChannel::publicChannel || type == BackendChannel::privateChannel)
            && !teamIds.contains(channel.value(QStringLiteral("team_id")).toString()))
            return false;
        channelIds.insert(id);
    }
    return true;
}

} // namespace

void Backend::startAccountData()
{
    if (_accountDataStarted || !storage.loginUser || storage.loginUser->id.isEmpty())
        return;
    _accountDataStarted = true;
    postCreator().refreshScheduledAvailability();
    UserProfileService::instance(*this).clear();
    auto& webappPlugins = WebappPluginService::instance(*this);
    webappPlugins.clear();
    webappPlugins.refresh();

    emit accountDataStarting();
    retrieveOwnTeams([this](BackendTeam& team) { emit ownTeamDiscovered(team); });
}

void Backend::applyOwnChannelCatalog(const QJsonArray& channels)
{
    for (const QJsonValue& value : channels) {
        const QJsonObject data = value.toObject();
        auto* existing = storage.getChannelById(data.value(QStringLiteral("id")).toString());
        if (existing && existing->type == BackendChannel::groupChannel
            && BackendChannel::getChannelType(data) == BackendChannel::privateChannel) {
            applyConvertedGroupChannel(data);
        }
    }
    storage.reconcileOwnChannels(channels);
}

void Backend::reconcileAfterEventGap()
{
    if (!isLoggedIn || _sessionEndingNotified)
        return;
    // An incomplete bootstrap may still have unguarded catalog requests.
    // Keep the conservative session replacement path for that case.
    if (!_accountCatalogReady) {
        failGapRecovery();
        return;
    }
    _gapRecoveryPending = true;
    const auto generation = ++_gapRecoveryGeneration;
    HTTPConnector::restartSessionTransports(&_networkSession);
    recoverCatalogSnapshot(generation, 0);
}

void Backend::recoverCatalogSnapshot(quint64 generation, int attempt)
{
    if (!isLoggedIn || !_gapRecoveryPending || generation != _gapRecoveryGeneration)
        return;
    const auto revision = _catalogEventRevision;
    const auto retry = [this, generation, attempt] {
        if (generation != _gapRecoveryGeneration || !_gapRecoveryPending)
            return;
        if (attempt >= 2) {
            failGapRecovery();
            return;
        }
        QTimer::singleShot(1000, this, [this, generation, attempt] {
            recoverCatalogSnapshot(generation, attempt + 1);
        });
    };
    NetworkRequest teamsRequest(_networkSession, QStringLiteral("users/me/teams"));
    httpConnector.get(teamsRequest, HttpResponseCallback(
        [this, generation, revision, retry](const QJsonDocument& teams, const QNetworkReply& reply) {
            if (generation != _gapRecoveryGeneration || !_gapRecoveryPending || !isLoggedIn)
                return;
            if (reply.error() != QNetworkReply::NoError || !teams.isArray()
                || !validTeamSnapshot(teams.array()) || revision != _catalogEventRevision) {
                retry();
                return;
            }
            NetworkRequest channelsRequest(_networkSession, QStringLiteral("users/me/channels"));
            httpConnector.get(channelsRequest, HttpResponseCallback(
                [this, generation, revision, retry, teams = teams.array()](
                    const QJsonDocument& channels, const QNetworkReply& channelReply) {
                    if (generation != _gapRecoveryGeneration || !_gapRecoveryPending || !isLoggedIn)
                        return;
                    // Never apply a potentially stale destructive snapshot over a
                    // newer catalog mutation. Retry the pair, not half of it.
                    if (channelReply.error() != QNetworkReply::NoError || !channels.isArray()
                        || !validChannelSnapshot(teams, channels.array())
                        || revision != _catalogEventRevision) {
                        retry();
                        return;
                    }
                    storage.reconcileOwnTeams(teams);
                    for (auto& team : storage.teams)
                        emit ownTeamDiscovered(team.second);
                    applyOwnChannelCatalog(channels.array());
                    _gapRecoveryPending = false;
                    emit realtimeGapCatalogRecovered();
                    emit onAllTeamChannelsPopulated();
                    retrieveUserPreferences();
                    WebappPluginService::instance(*this).refresh();
                    emit onRealtimeRecovered();
                    CustomEmojiService::instance(*this).resetSession();
                    emit onWebSocketConnect();
                }));
        }));
}

void Backend::failGapRecovery()
{
    _gapRecoveryPending = false;
    ++_gapRecoveryGeneration;
    qWarning() << "Could not reconcile account catalog after WebSocket event gap";
    emit realtimeRecoveryFailed();
    if (isLoggedIn)
        prepareForLogout();
}

} // namespace Mattermost
