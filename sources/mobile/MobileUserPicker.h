// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVariantList>
#include <QVariantMap>
#include <memory>
#include "chat-area/ProjectedUserStatusWatch.h"

namespace Mattermost {
class Account;
class Backend;
class BackendChannel;
class UserDiscovery;

// View-local selection; the shared UserDiscovery owns all discovery,
// participant matching and server search. No copy of the profile cache.
class MobileUserPicker final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString accountId READ accountId NOTIFY changed)
    Q_PROPERTY(bool inviting READ inviting NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(QVariantList selected READ selected NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
public:
    explicit MobileUserPicker(QObject* parent = nullptr);
    ~MobileUserPicker() override;
    bool active() const;
    QString accountId() const;
    bool inviting() const { return !_channel.isNull(); }
    bool busy() const { return _busy; }
    QVariantList rows() const { return _rows; }
    QVariantList selected() const;
    QString status() const { return _status; }
    void open(Account& account, BackendChannel* channel = nullptr);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void search(const QString& text);
    Q_INVOKABLE void toggle(const QString& id);
    Q_INVOKABLE void openExisting(const QString& id);
    Q_INVOKABLE void useGroup(const QString& id);
    Q_INVOKABLE void submit();
signals:
    void changed();
    void channelSelected(const QString& accountId, const QString& channelId);
private:
    void rebuild();
    void fail(const QString& error);
    ProjectedUserStatusWatch _statusWatch;
    QPointer<Account> _owner;
    QPointer<Backend> _session;
    QPointer<BackendChannel> _channel;
    QPointer<UserDiscovery> _source;
    std::unique_ptr<QObject> _batch;
    QSet<QString> _selected;
    QSet<QString> _disabled;
    QSet<QString> _candidates;
    QSet<QString> _groups;
    QSet<QString> _openable;
    QVariantList _rows;
    QString _status;
    bool _busy = false;
    bool _rebuilding = false;
    bool _rebuildQueued = false;
    quint64 _generation = 0;
};
}
