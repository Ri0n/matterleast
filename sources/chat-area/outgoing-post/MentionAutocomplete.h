#pragma once

#include <QString>
#include <QStringList>
#include <QObject>
#include <QPointer>
#include <functional>
#include "backend/UserProfileService.h"
#include "backend/MentionGroupService.h"
#include <QVector>

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendUser;

/**
 * Return the small synchronous @mention candidate set that is safe to rebuild
 * on every keystroke. This deliberately inspects channel membership only; the
 * server autocomplete endpoint owns discovery outside the channel.
 */
QVector<const BackendUser*> localMentionUsers(const BackendChannel& channel,
                                              const QString& prefix,
                                              int limit);

bool mentionUserMatchesPrefix(const BackendUser& user, const QString& prefix);

// The owning team wins. Only DM/GM conversations may borrow an explicit
// context from this account, never a guessed team from another view.
QString mentionTeamFor(const BackendChannel& channel, const QString& context);

struct ComposerCompletionCandidate {
    QString displayText;
    QString insertText;
    QString detailText;
    QStringList filterKeys;
};

// A view-owned asynchronous query, shared by Widgets and Quick. It retains no
// Backend across replacement, and stores only bounded result snapshots.
class ComposerAutocomplete final : public QObject {
public:
    ComposerAutocomplete(Account& account, BackendChannel& channel, QString teamContext, QString rootId,
                         std::function<void()> changed, QObject* parent);
    QString teamContextId() const;
    void setTeamContext(const QString& team);
    void setQuery(const QString& trigger, const QString& query);
    void clear();
    QVector<ComposerCompletionCandidate> candidates(const QString& trigger) const;
private:
    struct ChannelReferenceResult {
        QString name;
        QString displayName;
        QString purpose;
    };
    void rebind();
    void bindSession();
    void searchMentionUsers(bool scoped);
    Backend* session() const;
    QVector<ComposerCompletionCandidate> mentionCandidates(const QString& query) const;
    QVector<ComposerCompletionCandidate> channelCandidates(const QString& query) const;
    QPointer<Account> _account;
    QPointer<BackendChannel> _channel;
    QString _teamContext;
    QString _rootId;
    QString _trigger;
    QString _query;
    quint64 _generation = 0;
    QMetaObject::Connection _groupsConnection;
    QVector<UserAutocompleteProfile> _remoteInChannel;
    QVector<UserAutocompleteProfile> _remoteOutOfChannel;
    QVector<MentionGroup> _remoteGroups;
    QVector<ChannelReferenceResult> _remoteChannels;
    std::function<void()> _changed;
};

} // namespace Mattermost
