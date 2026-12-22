// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include "long-list/VirtualListModel.h"
#include "chat-area/ProjectedUserStatusWatch.h"
#include <QPointer>

namespace Mattermost {
class Account;
class PublicChannelDirectory;
class ChannelMemberDirectory;
class BackendTeam;
class BackendChannel;

// Fixed-height sparse projection of the existing directories. The source
// alone owns pages, membership, permissions and transport.
class MobileDirectoryModel final : public VirtualListModel
{
    Q_OBJECT
    Q_PROPERTY(int mode READ mode NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool mutating READ mutating NOTIFY changed)
    Q_PROPERTY(bool canAddMembers READ canAddMembers NOTIFY changed)
    Q_PROPERTY(QString accountId READ accountId NOTIFY changed)
    Q_PROPERTY(QString teamId READ teamId NOTIFY changed)
    Q_PROPERTY(QString creationError READ creationError NOTIFY changed)
public:
    enum Mode { None, Channels, Members, Creation };
    explicit MobileDirectoryModel(QObject* parent = nullptr);
    ~MobileDirectoryModel() override;
    int mode() const { return _mode; }
    QString title() const { return _title; }
    QString status() const;
    bool busy() const { return _requestPending || _opening; }
    bool mutating() const { return _opening; }
    bool canAddMembers() const;
    QString accountId() const;
    QString teamId() const;
    QString creationError() const { return _error; }
    Account* owner() const;
    BackendChannel* memberChannel() const;
    void openChannels(Account& owner, BackendTeam& team);
    void openCreation(Account& owner, BackendTeam& team);
    void openMembers(Account& owner, BackendChannel& channel);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void search(const QString& text);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void activate(const QString& key, const QString& id);
    Q_INVOKABLE QString generateName(const QString& displayName) const;
    Q_INVOKABLE bool validName(const QString& name) const;
    Q_INVOKABLE void createChannel(const QString& displayName, const QString& name, const QString& purpose, const QString& topic, bool privateChannel);
    Q_INVOKABLE void setAdmin(const QString& key, const QString& id, bool admin);
    Q_INVOKABLE void removeMember(const QString& key, const QString& id);
signals:
    void changed();
    void channelSelected(const QString& accountId, const QString& channelId);
private:
    int logicalCount() const override;
    int logicalIndex(const QString& key) const override;
    void refresh(Refresh) override;
    void resetProjection();
    void countChanged(int count);
    void finished(int first, int last);
    QVariantMap payload(int index) const;
    ProjectedUserStatusWatch _statusWatch;
    Mode _mode = None;
    QPointer<Account> _owner;
    QPointer<BackendTeam> _team;
    QPointer<BackendChannel> _memberChannel;
    QPointer<PublicChannelDirectory> _channels;
    QPointer<ChannelMemberDirectory> _members;
    QString _title;
    QString _error;
    QString _search;
    LongListCore::Range _lastDemand;
    bool _requestPending = false;
    bool _opening = false;
    quint64 _generation = 0;
    QMetaObject::Connection _creationSessionConnection;
    QMetaObject::Connection _creationTeamConnection;
};
}
