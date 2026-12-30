// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QPointer>
#include <QMap>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include "backend/MentionGroupService.h"

namespace Mattermost {
class Account;
class Backend;

// Frontend-independent, account-scoped group directory and staged editor.
// The view owns this model; services own transport and authoritative caches.
// No dependency on Widgets, Quick or QtQml.
class UserGroupsModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString accountId READ accountId NOTIFY changed)
    Q_PROPERTY(bool editing READ editing NOTIFY changed)
    Q_PROPERTY(bool newGroup READ newGroup NOTIFY changed)
    Q_PROPERTY(bool canEdit READ canEdit NOTIFY changed)
    Q_PROPERTY(bool membersReady READ membersReady NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool saving READ saving NOTIFY changed)
    Q_PROPERTY(QVariantList groups READ groups NOTIFY changed)
    Q_PROPERTY(QVariantMap group READ group NOTIFY changed)
    Q_PROPERTY(QVariantList members READ members NOTIFY changed)
    Q_PROPERTY(QVariantList candidates READ candidates NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    explicit UserGroupsModel(QObject* parent = nullptr);
    bool active() const;
    Account* account() const;
    QString accountId() const;
    bool editing() const { return _editing; }
    bool newGroup() const { return _editing && _group.id.isEmpty(); }
    bool canEdit() const;
    bool membersReady() const { return _membersReady; }
    bool busy() const { return _loading || _saving; }
    bool saving() const { return _saving; }
    QVariantList groups() const;
    QVariantMap group() const;
    QVariantList members() const;
    QVariantList candidates() const;
    QString error() const { return _error; }
    void open(Account& owner);
    bool openMention(Account& owner, const MentionGroup& group);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void searchGroups(const QString& query);
    Q_INVOKABLE bool openGroup(const QString& id);
    Q_INVOKABLE bool createGroup();
    Q_INVOKABLE void loadMembers();
    Q_INVOKABLE void back();
    Q_INVOKABLE void searchUsers(const QString& query);
    Q_INVOKABLE void toggleMember(const QString& id);
    Q_INVOKABLE QString suggestMention(const QString& name) const;
    Q_INVOKABLE void save(const QString& name, const QString& mention);
signals:
    void changed();
    void saved();
private:
    bool bindOwner(Account& owner);
    void fetchGroups();
    void fetchUsers();
    void reset();
    void clearEditor();
    void finishSave(MentionGroupMutationResult result);
    QPointer<Account> _owner;
    QPointer<Backend> _session;
    QMetaObject::Connection _directoryConnection;
    QString memberName(const MentionGroupMember& member) const;
    QTimer _groupTimer, _userTimer;
    quint64 _generation = 0, _userGeneration = 0;
    QString _query, _userQuery, _error;
    QVector<MentionGroup> _groups;
    MentionGroup _group;
    QMap<QString, MentionGroupMember> _members, _candidates;
    QSet<QString> _confirmed;
    bool _editing = false, _membersReady = false, _loading = false, _saving = false;
    bool _mentionOnly = false;
};
}
