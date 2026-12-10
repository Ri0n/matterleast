// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <QObject>
#include <QPointer>
#include <QVariantMap>
#include <QVariantList>
#include "backend/types/BackendUserProps.h"

namespace Mattermost {
class Account;
class Backend;
class BackendUser;

// One account-qualified, view-owned profile observation and interaction session.
// The model owns no user data or network transport.
class UserProfileModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap details READ details NOTIFY changed)
    Q_PROPERTY(quint64 revision READ revision NOTIFY changed)
    Q_PROPERTY(bool conversationPending READ conversationPending NOTIFY changed)
public:
    using Result = std::function<void(bool, const QString&)>;
    explicit UserProfileModel(QObject* parent = nullptr);
    void open(Account& owner, const QString& userId);
    Q_INVOKABLE void clear();
    Account* account() const;
    const BackendUser* user() const;
    bool online() const;
    bool canOpenConversation() const;
    bool conversationPending() const { return _conversationPending; }
    QVariantMap details() const;
    quint64 revision() const { return _revision; }

    Q_INVOKABLE void setAvailability(const QString& request, const QString& availability);
    Q_INVOKABLE void setCustomStatus(const QString& request, const QString& emoji, const QString& text,
                                     const QString& duration, const QString& expiry);
    Q_INVOKABLE void requestRecentStatuses(const QString& request);
    Q_INVOKABLE void removeRecentStatus(const QString& request, const QVariantMap& row);
    Q_INVOKABLE QVariantList customStatusSuggestions(const QVariantList& recent) const;
    Q_INVOKABLE QString profileExpiry(const QString& localDateTime) const;
    Q_INVOKABLE void requestConversation(const QString& request);
    Q_INVOKABLE void cancelConversation();
    Q_INVOKABLE QString localTime() const;

    // Shared own-status submission policy, also used by the desktop editor.
    static void applyCustomStatus(Backend& session, const BackendUserCustomStatus& status, Result done);

signals:
    void changed();
    void actionFinished(const QString& account, const QString& user, const QString& request,
                        bool success, const QString& error);
    void recentStatusesReceived(const QString& account, const QString& user,
                                 const QString& request, const QVariantList& rows);
    void conversationReady(const QString& account, const QString& channel);
private:
    void bindSession();
    void observeUser();
    void refresh();
    Backend* ownSession() const;
    Result completion(const QString& request);
    void fail(const QString& request, const QString& reason);
    void finishConversation(const QString& request, const QString& channel);
    QPointer<Account> _owner;
    QPointer<Backend> _session;
    QPointer<BackendUser> _observed;
    QObject* _sessionContext = nullptr;
    QString _userId;
    QVariantList _attributes;
    quint64 _revision = 0;
    quint64 _generation = 0;
    quint64 _conversationGeneration = 0;
    bool _conversationPending = false;
};
}
