/**
 * @file Storage.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Jan 8, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "Storage.h"
#include "ActiveDirectory.h"
#include <algorithm>
#include <utility>
#include "backend/NetworkSessionContext.h"
#include "log.h"

namespace Mattermost {

Storage::Storage (const NetworkSessionContext* session, QString localAccountId)
:loginUser (nullptr)
,matterpollUser (nullptr)
,totalUsersCount (0)
,knownActiveUsersCount (0)
,session_(session)
,localAccountId_(std::move(localAccountId))
{
}

Storage::~Storage () = default;

QString Storage::serverEndpoint() const
{
    return session_ ? session_->host() : detachedEndpoint_;
}

void Storage::attachSession(const NetworkSessionContext* session)
{
    session_ = session;
}

void Storage::detachSession(const NetworkSessionContext* session)
{
    if (!session_ || session_ != session)
        return;
    detachedEndpoint_ = session_->host();
    session_ = nullptr;
}

void Storage::applyClientLimits(const QJsonObject& config)
{
    // A missing or invalid field is not evidence of a changed server limit.
    if (config.contains(QStringLiteral("MaxPostSize")))
        maxPostSize_ = PostLengthPolicy::maxPostSize(config.value(QStringLiteral("MaxPostSize")));
    bool ok = false;
    const auto bytes = config.value(QStringLiteral("MaxFileSize")).toVariant().toString().toLongLong(&ok);
    if (ok && bytes > 0)
        attachmentLimits_.maxBytes = bytes;
    const auto enabled = config.value(QStringLiteral("EnableFileAttachments")).toVariant().toString();
    if (enabled == QLatin1String("true") || enabled == QLatin1String("false"))
        attachmentLimits_.enabled = enabled == QLatin1String("true");
}

void Storage::reset ()
{
    directory_.clear();
    maxPostSize_ = PostLengthPolicy::FallbackMaxPostSize;
    attachmentLimits_ = {};
    localPostDeleteTracker.clear();
    ownChannelIds_.clear();
    unconfirmedChannels_.clear();
    sidebarOwnerId_.clear();
	teams.clear();

	directChannels.channels.clear();
	directChannels.members.clear();
	directChannelsByUser.clear();
	groupChannels.channels.clear();
	groupChannels.members.clear();

	channels.clear();
	users.clear();
    knownUsers = QJsonArray();
    knownActiveUsers.clear();
    knownDeletedUsers.clear();
	loginUser = nullptr;
	matterpollUser = nullptr;
	totalUsersCount = 0;
    knownActiveUsersCount = 0;
}

const BackendUser* Storage::getUserById (const QString& userID) const
{
	auto it = users.find (userID);

	if (it == users.end()) {
		return nullptr;
	}

	return &it->second;
}


const BackendUser* Storage::getUserByUsername(const QString& username) const
{
    if (username.isEmpty())
        return nullptr;
    for (const auto& entry : users)
        if (!entry.second.cachedSidebarProfile
            && entry.second.username.compare(username, Qt::CaseInsensitive) == 0)
            return &entry.second;
    return nullptr;
}

QString Storage::directoryName(const QString& id, const QString& username, bool request) const
{
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (!directory_ || !directory_->enabled() || id.isEmpty()) return {};
    if (const auto* user = getUserById(id))
        return directory_->displayName(*user, request);
    // Autocomplete and group replies may contain only an ID and a login.
    const auto binding = directory_->manualLogin(id);
    const auto login = binding.isEmpty() ? username : binding;
    if (request) directory_->request(login);
    return directory_->name(login);
#else
    Q_UNUSED(id)
    Q_UNUSED(username)
    Q_UNUSED(request)
    return {};
#endif
}

QString Storage::getUserDisplayNameByUserId (const QString& userID, bool explainLoginUser) const
{
	const BackendUser* user = getUserById (userID);
	QString ret = user ? user->getDisplayName() : userID;

	if (explainLoginUser && user == loginUser) {
		ret += " (you)";
	}

	return ret;
}

BackendUser* Storage::getUserById (const QString& userID)
{
	auto it = users.find (userID);

	if (it == users.end()) {
		return nullptr;
	}

	return &it->second;
}

BackendTeam* Storage::getTeamById (const QString& teamID)
{
	auto it = teams.find (teamID);

	if (it == teams.end()) {
		return nullptr;
	}

	return &it->second;
}

const BackendTeam* Storage::getTeamById (const QString& teamID) const
{
	auto it = teams.find (teamID);

	if (it == teams.end()) {
		return nullptr;
	}

	return &it->second;
}


BackendChannel* Storage::getChannelById (const QString& channelID)
{
	auto it = channels.find (channelID);

	if (it == channels.end()) {
		return nullptr;
	}

	return *it;
}

const BackendChannel* Storage::getChannelById (const QString& channelID) const
{
    const auto it = channels.find(channelID);
    return it == channels.end() ? nullptr : *it;
}

BackendChannel* Storage::getDirectChannelByUserId (const QString& userID) const
{
	auto it = directChannelsByUser.find (userID);

	if (it == directChannelsByUser.end()) {
		return nullptr;
	}

	if ((*it)->type != BackendChannel::directChannel) {
		return nullptr;
	}

	return *it;
}

const std::map<QString, BackendUser>& Storage::getAllUsers () const
{
	return users;
}

BackendTeam* Storage::addTeam (const QJsonObject& json)
{
	QString teamId (json.value("id").toString());

	auto it = teams.find (teamId);

	//team already exists.
	if (it != teams.end()) {
		return nullptr;
	} else {
		return &teams.emplace (teamId, json).first->second;
	}
}

void Storage::reconcileOwnTeams(const QJsonArray& snapshot)
{
    QSet<QString> seen;
    for (const auto& entry : snapshot) {
        const auto json = entry.toObject();
        const QString id = json.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;
        seen.insert(id);
        if (auto* team = getTeamById(id))
            team->updateMetadata(json);
        else
            addTeam(json);
    }
    QStringList removed;
    for (const auto& entry : teams)
        if (!seen.contains(entry.first))
            removed.append(entry.first);
    for (const QString& id : removed) {
        auto* team = getTeamById(id);
        for (const auto& channel : team->channels)
            emit channel->onLeave();
        emit team->onLeave();
        eraseTeam(id);
    }
}

void Storage::reconcileOwnChannels(const QJsonArray& snapshot)
{
    QSet<QString> seen;
    for (const auto& entry : snapshot) {
        const auto json = entry.toObject();
        const QString id = json.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || seen.contains(id)) continue;
        auto* channel = addOwnChannel(json);
        if (!channel) continue;
        seen.insert(id);
        channel->updateMetadata(json);
    }
    // Only remove former catalog memberships, not channels cached through
    // independent public-channel browsing or permalink lookup.
    const auto removed = ownChannelIds_ - seen;
    ownChannelIds_ = seen;
    for (const QString& id : removed) {
        if (auto* channel = getChannelById(id)) {
            emit channel->onLeave();
            eraseChannel(*channel);
        }
    }
}

// Persist only sidebar-relevant metadata. In particular, never serialize
// authentication fields, post bodies, membership roles or avatar bytes.
QJsonObject Storage::sidebarCatalog() const
{
    QJsonArray teamData, channelData, userData;
    QStringList peerIds;
    for (const auto& entry : teams) {
        const auto& team = entry.second;
        if (!team.delete_at)
            teamData.append(QJsonObject{{"id", team.id}, {"name", team.name},
                {"display_name", team.display_name}, {"type", team.type},
                {"create_at", double(team.create_at)}, {"update_at", double(team.update_at)}});
    }
    for (const auto* channel : channels) {
        if (!channel || channel->delete_at || channelMembershipUnconfirmed(channel->id)
            || (channel->team && channel->team->delete_at))
            continue;
        const QString type = channel->type == BackendChannel::publicChannel ? QStringLiteral("O")
            : channel->type == BackendChannel::privateChannel ? QStringLiteral("P")
            : channel->type == BackendChannel::directChannel ? QStringLiteral("D")
            : channel->type == BackendChannel::groupChannel ? QStringLiteral("G") : QString();
        if (type.isEmpty())
            continue;
        if (channel->type == BackendChannel::directChannel && loginUser
            && channel->name != loginUser->id)
            peerIds.append(channel->name);
        QJsonObject data{{"id", channel->id}, {"type", type},
            {"team_id", channel->team ? channel->team->id : QString()},
            {"name", channel->name}, {"display_name", channel->display_name},
            {"create_at", double(channel->create_at)}, {"update_at", double(channel->update_at)},
            {"extra_update_at", channel->extra_update_at},
            {"last_post_at", double(channel->last_post_at)},
            {"last_root_post_at", double(channel->last_root_post_at)},
            {"total_msg_count", channel->total_msg_count}};
        if (channel->has_total_msg_count_root)
            data.insert("total_msg_count_root", channel->total_msg_count_root);
        channelData.append(data);
    }
    peerIds.removeDuplicates();
    for (const auto& id : std::as_const(peerIds)) {
        const auto* user = getUserById(id);
        if (!user)
            continue;
        const auto& status = user->props.customStatus;
        userData.append(QJsonObject{{"id", id}, {"username", user->username},
            {"first_name", user->first_name}, {"last_name", user->last_name},
            {"nickname", user->nickname}, {"update_at", double(user->update_at)},
            {"delete_at", double(user->delete_at)},
            {"last_picture_update", double(user->last_picture_update)},
            {"cached_status", user->status},
            {"props", QJsonObject{{"customStatus", QJsonObject{{"emoji", status.emoji},
                {"text", status.text}, {"duration", status.duration}, {"expiresAt", status.expiresAt}}}}}});
    }
    return {{"teams", teamData}, {"channels", channelData}, {"users", userData}};
}

const BackendChannel* Storage::sidebarPersonalChannel() const
{
    const auto& id = loginUser ? loginUser->id : sidebarOwnerId_;
    return id.isEmpty() ? nullptr : getDirectChannelByUserId(id);
}

bool Storage::restoreSidebarCatalog(const QJsonObject& catalog, const QString& savedUserId)
{
    // A provisional catalog has no login user. Never synthesize one from disk.
    const QString ownerId = loginUser ? loginUser->id : savedUserId;
    if (ownerId.isEmpty() || !teams.empty() || !channels.isEmpty()
        || !catalog.value("teams").isArray() || !catalog.value("channels").isArray()
        || !catalog.value("users").isArray())
        return false;
    const auto teamData = catalog.value("teams").toArray();
    const auto channelData = catalog.value("channels").toArray();
    const auto userData = catalog.value("users").toArray();
    const auto validIds = [](const QJsonArray& rows, QSet<QString>& ids) {
        for (const auto& row : rows) {
            const auto id = row.toObject().value("id").toString();
            if (id.isEmpty() || ids.contains(id))
                return false;
            ids.insert(id);
        }
        return true;
    };
    QSet<QString> teamIds, channelIds, userIds;
    if (!validIds(teamData, teamIds) || !validIds(channelData, channelIds)
        || !validIds(userData, userIds) || userIds.contains(ownerId))
        return false;
    for (const auto& row : channelData) {
        const auto data = row.toObject();
        const auto type = BackendChannel::getChannelType(data);
        const auto teamId = data.value("team_id").toString();
        // DMs and groups are owned outside the team. An unexpected team
        // pointer here would dangle if that team disappeared on refresh.
        const bool standalone = type == BackendChannel::directChannel || type == BackendChannel::groupChannel;
        if (type == BackendChannel::unknown || (standalone ? !teamId.isEmpty() : !teamIds.contains(teamId)))
            return false;
        if (type == BackendChannel::directChannel) {
            const auto peer = data.value("name").toString();
            if (peer.isEmpty() || peer.contains(QLatin1String("__")))
                return false;
            userIds.remove(peer);
        }
    }
    if (!userIds.isEmpty())
        return false;
    for (const auto& row : userData) {
        const auto data = row.toObject();
        const auto id = data.value("id").toString();
        if (!getUserById(id)) {
            auto* user = addUser(data);
            user->status = data.value("cached_status").toString();
            user->cachedSidebarProfile = true;
        }
    }
    sidebarOwnerId_ = ownerId;
    reconcileOwnTeams(teamData);
    // Cached direct names are already peer IDs and group labels are final.
    // Live reconciliation must still remove missing channels and confirm
    // membership before navigation, sending or read receipts.
    for (const auto& row : channelData) {
        const auto data = row.toObject();
        const auto type = BackendChannel::getChannelType(data);
        const auto id = data.value("id").toString();
        if (type == BackendChannel::directChannel || type == BackendChannel::groupChannel) {
            auto& bucket = type == BackendChannel::directChannel ? directChannels : groupChannels;
            auto* channel = new BackendChannel(*this, data);
            bucket.channels.emplace_back(channel);
            channels[id] = channel;
            if (type == BackendChannel::directChannel) {
                directChannelsByUser[channel->name] = channel;
                if (auto* peer = getUserById(channel->name))
                    directChannels.members.push_back(peer);
            }
        } else if (!addOwnChannel(data)) {
            continue;
        }
        ownChannelIds_.insert(id);
        unconfirmedChannels_.insert(id);
    }
    return true;
}

BackendChannel* Storage::addOwnChannel(const QJsonObject& json)
{
    const QString id = json.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return nullptr;
    if (BackendChannel* existing = getChannelById(id)) {
        confirmChannelMembership(id);
        return existing;
    }

    const auto channelType = BackendChannel::getChannelType(json);
    if (channelType == BackendChannel::directChannel)
        return loginUser ? addDirectChannel(json) : nullptr;
    if (channelType == BackendChannel::groupChannel)
        return loginUser ? addGroupChannel(json) : nullptr;
    if (channelType != BackendChannel::publicChannel
        && channelType != BackendChannel::privateChannel)
        return nullptr;

    BackendTeam* team = getTeamById(json.value(QStringLiteral("team_id")).toString());
    return team ? addTeamChannel(*team, json) : nullptr;
}

BackendChannel* Storage::applyConvertedGroupChannel(const QJsonObject& json)
{
    const QString id = json.value(QStringLiteral("id")).toString();
    const QString teamId = json.value(QStringLiteral("team_id")).toString();
    BackendChannel* channel = getChannelById(id);
    BackendTeam* team = getTeamById(teamId);
    if (id.isEmpty() || teamId.isEmpty() || !channel || !team
        || BackendChannel::getChannelType(json) != BackendChannel::privateChannel)
        return nullptr;
    if (channel->type == BackendChannel::privateChannel && channel->team == team)
        return channel; // HTTP, WebSocket and catalog snapshots may overlap.
    if (channel->type != BackendChannel::groupChannel
        || json.value(QStringLiteral("name")).toString().isEmpty()
        || json.value(QStringLiteral("display_name")).toString().isEmpty())
        return nullptr;

    auto& groups = groupChannels.channels;
    const auto owner = std::find_if(groups.begin(), groups.end(),
        [channel](const auto& entry) { return entry.get() == channel; });
    if (owner == groups.end())
        return nullptr;
    // The same channel ID keeps its post cache, members, pending requests and
    // live views. Transfer ownership rather than constructing another object.
    team->channels.emplace_back(std::move(*owner));
    groups.erase(owner);
    channel->team = team;
    channel->type = BackendChannel::privateChannel;
    channel->name = json.value(QStringLiteral("name")).toString();
    channel->display_name = json.value(QStringLiteral("display_name")).toString();
    channel->header = json.value(QStringLiteral("header")).toString();
    channel->purpose = json.value(QStringLiteral("purpose")).toString();
    channel->update_at = std::max(channel->update_at,
        static_cast<uint64_t>(json.value(QStringLiteral("update_at")).toVariant().toULongLong()));
    if (json.contains(QStringLiteral("scheme_id")))
        channel->scheme_id = json.value(QStringLiteral("scheme_id")).toVariant();
    channel->referenceCount = 1;
    return channel;
}

BackendChannel* Storage::addChannel (BackendTeam& team, const QJsonObject& json)
{
	uint32_t channelType = BackendChannel::getChannelType (json);

	switch (channelType) {
	case BackendChannel::directChannel:
		return addDirectChannel (json);
	case BackendChannel::groupChannel:
		return addGroupChannel (json);
	default:
		return addTeamChannel (team, json);
	}
}

BackendChannel* Storage::addTeamChannel (BackendTeam& team, const QJsonObject& json,
                                         bool membershipKnown)
{
	// Only team channels belong here. Never store an error object as a channel.
	const uint32_t channelType = BackendChannel::getChannelType(json);
	if ((channelType != BackendChannel::publicChannel
	     && channelType != BackendChannel::privateChannel)
	    || json.value("id").toString().isEmpty()) {
		LOG_DEBUG("Storage::addTeamChannel: invalid channel response");
		return nullptr;
	}

    const QString id = json.value(QStringLiteral("id")).toString();
    if (auto* existing = getChannelById(id)) {
        if (membershipKnown) confirmChannelMembership(id);
        return existing;
    }
    if (!membershipKnown) unconfirmedChannels_.insert(id);
    BackendChannel* newChannel = new BackendChannel (*this, json);

	team.channels.emplace_back (newChannel);
	channels[newChannel->id] = team.channels.back().get();
	return newChannel;
}

BackendChannel* Storage::addDirectChannel (const QJsonObject& json)
{
	/**
	 * The Mattermost server adds all direct channels to all teams (wtf?), so
	 * a direct channel may appear multiple times. We create only one channel
	 * instance for such duplicate channels and they are displayed only once
	 */
	const QString channelId = json.value("id").toString();
	if (channelId.isEmpty()
	    || BackendChannel::getChannelType(json) != BackendChannel::directChannel
	    || json.value("name").toString().isEmpty()) {
		LOG_DEBUG("Storage::addDirectChannel: invalid channel response");
		return nullptr;
	}

	BackendChannel* existingChannel = getChannelById (channelId);

	/**
	 * Check if the channel is already added
	 */
	if (existingChannel) {
		++existingChannel->referenceCount;
		return existingChannel;
	}

	BackendChannel* newChannel = new BackendChannel (*this, json);

	/*
	 * get pointer to the other participant in the direct channel
	 */

	//the channel name contains the userIDs of it's participants
	QStringList allUserIds = newChannel->name.split("__");

	//allUserIds the logged-in user from this list
	allUserIds.removeAll (loginUser->id);

	QString userID;

	//if the list is empty, the user has a chat with himself
	if (allUserIds.isEmpty()) {
		userID = loginUser->id;
	} else {
	//the remote user ID is the remaining id
		userID = allUserIds.first();
	}

	//set the user ID as a channel name in order to be able to access it
	newChannel->name = userID;

	//get pointer to the user
	BackendUser* user = getUserById (userID);

	//set user's name as a channel display name
	if (user) {
		newChannel->display_name = user->serverDisplayName();
		directChannels.members.push_back (user);
	} else {
		LOG_DEBUG ("Channel " << newChannel->id) << ": user name not found";
		newChannel->display_name = userID;
	}

	directChannelsByUser[userID] = newChannel;

	directChannels.channels.emplace_back (newChannel);
	channels[newChannel->id] = directChannels.channels.back().get();
	return newChannel;
}

BackendChannel* Storage::addGroupChannel (const QJsonObject& json)
{
	/**
	 * The Mattermost server adds all group channels to all teams (wtf?), so
	 * a group channel may appear multiple times. We create only one channel
	 * instance for such duplicate channels and they are displayed only once
	 */
	QString channelId = json.value("id").toString();

	BackendChannel* existingChannel = getChannelById (channelId);

	/**
	 * Check if the channel is already added
	 */
	if (existingChannel) {
		++existingChannel->referenceCount;
		return existingChannel;
	}

	BackendChannel* newChannel = new BackendChannel (*this, json);

	//the channel display name contains comma-separated lists of usernames of it's participants
	QStringList allUserNames = newChannel->display_name.split(",");

	for (auto& it: allUserNames) {
		it = it.trimmed();
	}

	//remove the logged-in user from the list of names
	allUserNames.removeAll (loginUser->username);

	newChannel->display_name = allUserNames.join(QStringLiteral(", "));

	groupChannels.channels.emplace_back (newChannel);
	channels[newChannel->id] = groupChannels.channels.back().get();
	return newChannel;
}

BackendUser* Storage::addUser (const QJsonObject& json, bool isLoggedInUser)
{
	QString userId (json.value("id").toString());

	auto it = users.find (userId);

	BackendUser* user;

	if (it != users.end()) {
		user = &it->second;
		QString updatedProperties;
		user->updateFrom(BackendUser(json), updatedProperties);
		if (!updatedProperties.isEmpty()) {
			LOG_DEBUG("Updated cached user " << userId << ":\n" << updatedProperties);
		}
	} else {
		user = &users.emplace (userId, json).first->second;
        user->ownerStorage = this;
	}

	if (isLoggedInUser) {
		loginUser = user;
		user->isLoginUser = true;
	}

	if (user->username == "matterpoll") {
		matterpollUser = user;
	}

    // The direct channel may have been admitted before the peer profile.
    // Keep its canonical local label in sync for every presentation.
    if (auto* direct = getDirectChannelByUserId(userId)) {
        if (!directChannels.members.contains(user))
            directChannels.members.append(user);
        const auto name = user->serverDisplayName();
        if (!name.isEmpty() && direct->display_name != name) {
            direct->display_name = name;
            emit direct->onUpdated();
        }
    }
	return user;
}

void Storage::eraseTeam (const QString& teamID)
{
	auto teamIt = teams.find (teamID);

	if (teamIt != teams.end()) {
		auto& team = teamIt->second;
		for (auto& it: team.channels) {

			ownChannelIds_.remove(it->id);
            unconfirmedChannels_.remove(it->id);
			LOG_DEBUG ("Team Channel: " << it->id);
			auto channelIt = channels.find (it->id);
			if (channelIt != channels.end()) {
				LOG_DEBUG ("Erase Channel: " << channelIt.key() << " " << channelIt.value() << " " << channelIt.value()->name);
				channels.erase (channelIt);
			}
		}
		LOG_DEBUG ("Erase Team: " << teamIt->first << " " << team.name);
		teams.erase (teamIt);
	}
}

void Storage::eraseChannel (BackendChannel& channel)
{
    ownChannelIds_.remove(channel.id);
    unconfirmedChannels_.remove(channel.id);
    if (!channel.team) {
        auto& collection = channel.type == BackendChannel::directChannel
            ? directChannels : groupChannels;
        if (channel.type == BackendChannel::directChannel) {
            directChannelsByUser.remove(channel.name);
            if (auto* user = getUserById(channel.name))
                collection.members.removeAll(user);
        }
        channels.remove(channel.id);
        auto& owned = collection.channels;
        owned.erase(std::remove_if(owned.begin(), owned.end(),
            [&channel](const auto& entry) { return entry.get() == &channel; }), owned.end());
        return;
    }
	auto& teamChannels = channel.team->channels;

	for (auto it = teamChannels.begin(); it != teamChannels.end(); ++it) {
		if (it->get() == &channel) {
			auto channelIt = channels.find (it->get()->id);

			if (channelIt != channels.end()) {
				LOG_DEBUG ("Erase Channel: " << channelIt.key() << " " << channelIt.value() << " " << channelIt.value()->name);
				channels.erase (channelIt);
			}

			teamChannels.erase (it);
			return;
		}
	}
}

void Storage::printTeams ()
{
	qDebug() << teams.size() << " teams";
	for (auto& teamIt: teams) {
		auto& team = teamIt.second;
		qDebug() << "Team " << team.id << " " << team.display_name << ":";
		for (auto& channel: team.channels) {
			qDebug() << "\tChannel: " << channel->id << channel.get();
		}
	}
}

} /* namespace Mattermost */

