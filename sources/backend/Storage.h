/**
 * @file Storage.h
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

#pragma once

#include <QMap>
#include <QPointer>
#include <QSet>
#include <QJsonArray>
#include <map>
#include <QSharedPointer>
#include "backend/LocalPostDeleteTracker.h"
#include "backend/PostLengthPolicy.h"
#include "backend/AttachmentUploadService.h"
#include "backend/types/BackendUser.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendDirectChannelsTeam.h"

namespace Mattermost {

class NetworkSessionContext;
class ActiveDirectory;

class Storage {
public:
    explicit Storage(const NetworkSessionContext* session = nullptr, QString localAccountId = {});
    const QString& localAccountId() const { return localAccountId_; }
    QString serverEndpoint() const;
    int maxPostSize() const { return maxPostSize_; }
    AttachmentUploadLimits attachmentLimits() const { return attachmentLimits_; }
    QString directoryName(const QString& id, const QString& username, bool request = true) const;
    void applyClientLimits(const QJsonObject& config);
    // Preserve the server identity after the transport session is retired.
    void attachSession(const NetworkSessionContext* session);
    void detachSession(const NetworkSessionContext* session);
	virtual ~Storage ();
public:
	void reset ();

	BackendTeam* getTeamById (const QString& teamID);
	const BackendTeam* getTeamById (const QString& teamID) const;

	BackendChannel* getChannelById (const QString& channelID);
	const BackendChannel* getChannelById (const QString& channelID) const;
	BackendChannel* getDirectChannelByUserId (const QString& userID) const;

	const std::map<QString, BackendUser>& getAllUsers () const;

	BackendUser* getUserById (const QString& userID);
	const BackendUser* getUserById (const QString& userID) const;
    const BackendUser* getUserByUsername(const QString& username) const;

	/**
	 * Get user's display name by given user ID.
	 * If no user is found, the user ID is returned.
	 * @param userID user ID
	 * @param explainLoginUser if user is same as loginUser, the "(you)" string is appended to the name
	 * @return user display name
	 */
	QString getUserDisplayNameByUserId (const QString& userID, bool explainLoginUser = false) const;

	BackendTeam* addTeam (const QJsonObject& json);
    void reconcileOwnTeams(const QJsonArray& snapshot);
    void reconcileOwnChannels(const QJsonArray& snapshot);
    QJsonObject sidebarCatalog() const;
    // Display only. A cached owner never authorizes session operations.
    const BackendChannel* sidebarPersonalChannel() const;
    bool restoreSidebarCatalog(const QJsonObject& catalog, const QString& savedUserId = {});

    // Materialize one channel from the account-wide catalog, never replacing
    // an existing BackendChannel referenced by a live conversation.
    BackendChannel* addOwnChannel(const QJsonObject& json);
    // Move a converted GM to its destination team without replacing the QObject.
    BackendChannel* applyConvertedGroupChannel(const QJsonObject& json);
	BackendChannel* addChannel (BackendTeam& team, const QJsonObject& json);
	BackendChannel* addTeamChannel (BackendTeam& team, const QJsonObject& json,
                                    bool membershipKnown = true);
    // Neither a permalink nor a disk snapshot proves current membership.
    bool sidebarMembershipPending(const QString& id) const
    {
        return ownChannelIds_.contains(id) && channelMembershipUnconfirmed(id);
    }
    bool channelMembershipUnconfirmed(const QString& id) const { return unconfirmedChannels_.contains(id); }
    bool confirmChannelMembership(const QString& id) { return unconfirmedChannels_.remove(id); }
	BackendChannel* addDirectChannel (const QJsonObject& json);
	BackendChannel* addGroupChannel (const QJsonObject& json);

	BackendUser* addUser (const QJsonObject& json, bool isLoggedInUser = false);

	void eraseTeam (const QString& teamID);

	void eraseChannel (BackendChannel& channel);

	void printTeams ();
public:
    // Per-session transient bookkeeping, not logical Storage contents.
    // BackendChannel intentionally keeps a const Storage reference; consuming
    // a local deletion origin must not require making the model mutable.
    mutable LocalPostDeleteTracker localPostDeleteTracker;

	std::map<QString, BackendTeam>					teams;
	BackendDirectChannelsTeam						directChannels;
	BackendDirectChannelsTeam						groupChannels;
	QMap<QString, BackendChannel*> 					channels;
	QMap<QString, BackendChannel*> 					directChannelsByUser;
	std::map<QString, BackendUser>					users;
	QJsonArray							knownUsers;
	QSet<QString>							knownActiveUsers;
	QSet<QString>							knownDeletedUsers;
	BackendUser*							loginUser;
	BackendUser*							matterpollUser;
	uint32_t							totalUsersCount;
	uint32_t							knownActiveUsersCount;
private:
    friend class ActiveDirectory;
    QPointer<ActiveDirectory> directory_;
    const NetworkSessionContext* session_;
    const QString localAccountId_;
    QString detachedEndpoint_;
    int maxPostSize_ = PostLengthPolicy::FallbackMaxPostSize;
    AttachmentUploadLimits attachmentLimits_;
    QSet<QString> ownChannelIds_;
    QSet<QString> unconfirmedChannels_;
    QString sidebarOwnerId_;
};

} /* namespace Mattermost */
