#include "backend/PersonSearch.h"
#include "backend/ActiveDirectory.h"
#include "MentionAutocomplete.h"

#include <algorithm>
#include <utility>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include "backend/CustomEmojiService.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendTeam.h"

#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {
namespace {

bool startsAtBoundary(const QString& value,
                      const QString& foldedPrefix,
                      const QString& separators)
{
    if (foldedPrefix.isEmpty()) {
        return true;
    }

    const QString folded = value.toCaseFolded();
    if (folded.startsWith(foldedPrefix)) {
        return true;
    }

    for (int index = 1; index < folded.size(); ++index) {
        if (separators.contains(folded.at(index - 1))
            && folded.mid(index).startsWith(foldedPrefix)) {
            return true;
        }
    }
    return false;
}

} // namespace

static bool matchesSpelling(const BackendUser& user, const QString& foldedPrefix)
{
    if (foldedPrefix.isEmpty()) {
        return true;
    }

    if (startsAtBoundary(user.username, foldedPrefix,
                         QStringLiteral("._-+"))
        || startsAtBoundary(user.first_name, foldedPrefix,
                            QStringLiteral(" "))
        || startsAtBoundary(user.last_name, foldedPrefix,
                            QStringLiteral(" "))
        || startsAtBoundary(user.nickname, foldedPrefix,
                            QStringLiteral(" "))) {
        return true;
    }

    const QString fullName = user.first_name + QLatin1Char(' ') + user.last_name;
    return fullName.toCaseFolded().startsWith(foldedPrefix)
        || startsAtBoundary(user.getDisplayName(false), foldedPrefix, QStringLiteral(" "));
}

bool mentionUserMatchesPrefix(const BackendUser& user, const QString& prefix)
{
    for (const auto& spelling : PersonSearch::local(prefix.trimmed()))
        if (matchesSpelling(user, spelling.toCaseFolded())) return true;
    return false;
}

QVector<const BackendUser*> localMentionUsers(const BackendChannel& channel,
                                              const QString& prefix,
                                              int limit)
{
    QVector<const BackendUser*> result;
    if (limit <= 0) {
        return result;
    }

    result.reserve(limit);
    for (auto it = channel.members.cbegin();
         it != channel.members.cend() && result.size() < limit;
         ++it) {
        const BackendUser* user = it.value().user;
        if (!user || user->username.isEmpty()
            || !mentionUserMatchesPrefix(*user, prefix)) {
            continue;
        }
        result.push_back(user);
    }
    return result;
}


namespace {
constexpr int MentionSearchLimit = 25;
constexpr int MentionPageSize = 8;
constexpr int MentionDelayMs = 180;
constexpr int MentionGroupSearchLimit = 60;
constexpr int ChannelReferenceSearchLimit = 25;
}

ComposerAutocomplete::ComposerAutocomplete(Account& account, BackendChannel& channel, QString teamContext, QString rootId,
    std::function<void()> changed, QObject* parent)
    : QObject(parent), _account(&account), _channel(&channel), _teamContext(std::move(teamContext)),
      _rootId(std::move(rootId)), _changed(std::move(changed))
{
    connect(&account, &Account::sessionChanged, this, [this](Backend*) {
        const auto trigger = _trigger;
        const auto query = _query;
        clear();
        bindSession();
        setQuery(trigger, query);
        if (_changed)
            _changed();
    });
    connect(&account.emojiRegistry(), &EmojiRegistry::customEmojiAdded, this, [this](const QString& name) {
        if (_trigger == QLatin1String(":") && !_query.isEmpty()
            && name.startsWith(_query, Qt::CaseInsensitive) && _changed)
            _changed();
    });
    bindSession();
}

void ComposerAutocomplete::bindSession()
{
    disconnect(_groupsConnection);
    const auto team = teamContextId();
    const QPointer<Backend> transport(session());
#ifdef MATTERLEAST_HAS_DIRECTORY
    disconnect(_directoryConnection);
    if (auto* directory = ActiveDirectory::forSession(transport.data())) {
        _directoryConnection = connect(directory, &ActiveDirectory::changed, this, [this] {
            if (_trigger == QLatin1String("@") && _changed) _changed();
        });
    }
#endif
    if (!transport || team.isEmpty())
        return;
    auto& service = MentionGroupService::instance(*transport);
    const QPointer<ComposerAutocomplete> guard(this);
    const auto refresh = [guard, transport] {
        if (guard && transport && guard->session() == transport.data() && guard->_changed)
            guard->_changed();
    };
    _groupsConnection = connect(&service, &MentionGroupService::groupsChanged, this,
        [guard, transport, refresh, team](const QString& changedTeam) {
            if (changedTeam == team && guard && transport && guard->session() == transport.data())
                MentionGroupService::instance(*transport).ensureTeamGroups(team, refresh);
        });
    service.ensureTeamGroups(team, refresh);
}

Backend* ComposerAutocomplete::session() const
{
    return _account ? _account->backend() : nullptr;
}

QString ComposerAutocomplete::teamContextId() const
{
    return _channel && _channel->team ? _channel->team->id : _teamContext;
}

void ComposerAutocomplete::clear()
{
    setQuery({}, {});
}

void ComposerAutocomplete::setQuery(const QString& trigger, const QString& query)
{
    if (_trigger == trigger && _query == query)
        return;
    _trigger = trigger;
    _query = query;
    const auto generation = ++_generation;
    _remoteInChannel.clear();
    _remoteOutOfChannel.clear();
    _remoteGroups.clear();
    _remoteChannels.clear();
    const QPointer<Backend> transport(session());
    if (!transport || !_channel || query.isEmpty())
        return;
    const QPointer<ComposerAutocomplete> guard(this);
    const auto valid = [guard, transport, generation] {
        return guard && transport && guard->_channel && guard->session() == transport.data()
            && guard->_generation == generation;
    };
    if (trigger == QLatin1String(":")) {
        if (query.size() >= 2)
            QTimer::singleShot(300, this, [guard, valid, transport, query] {
                if (valid())
                    CustomEmojiService::instance(*transport).searchEmojis(query);
            });
    } else if (trigger == QLatin1String("@")) {
        QTimer::singleShot(MentionDelayMs, this, [guard, valid, transport, query] {
            if (!valid()) return;
            guard->searchMentionUsers(guard->_channel->team && !guard->_channel->team->id.isEmpty());
            if (!valid()) return;
            MentionGroupService::instance(*transport).searchReferenceGroups(guard->teamContextId(), query,
                guard->_channel->id, MentionGroupSearchLimit, [guard, valid](QVector<MentionGroup> groups) {
                    if (!valid()) return;
                    guard->_remoteGroups = std::move(groups);
                    if (guard->_changed) guard->_changed();
                });
        });
    } else if (trigger == QLatin1String("~") && !teamContextId().isEmpty()) {
        transport->searchTeamPublicChannels(teamContextId(), query,
            [guard, valid](QJsonArray channels) {
                if (!valid())
                    return;
                for (const auto& value : channels) {
                    const auto object = value.toObject();
                    const auto name = object.value(QStringLiteral("name")).toString();
                    if (name.isEmpty())
                        continue;
                    guard->_remoteChannels.append({name, object.value(QStringLiteral("display_name")).toString(),
                        object.value(QStringLiteral("purpose")).toString()});
                    if (guard->_remoteChannels.size() >= ChannelReferenceSearchLimit)
                        break;
                }
                if (guard->_changed)
                    guard->_changed();
            });
    }
}

void ComposerAutocomplete::searchMentionUsers(bool scoped)
{
    const QPointer<ComposerAutocomplete> guard(this);
    const QPointer<Backend> transport(session());
    const auto valid = [guard, transport, generation = _generation] {
        return guard && transport && guard->_channel && guard->session() == transport.data()
            && guard->_generation == generation;
    };
    if (!valid()) return;
    UserProfileService::instance(*transport).autocompleteUsers(_query,
        scoped ? _channel->team->id : QString(), scoped ? _channel->id : QString(),
        MentionSearchLimit, [this, scoped, valid, transport](UserAutocompleteResult result) {
            if (!valid() || !result.success) return;
            // Unscoped /users/autocomplete also calls its first array "users".
            // Only the scoped response establishes membership.
            if (scoped) {
                _remoteInChannel = std::move(result.inChannel);
                _remoteOutOfChannel = std::move(result.outOfChannel);
            } else {
                _remoteOutOfChannel += result.inChannel;
                _remoteOutOfChannel += result.outOfChannel;
            }

            if (_changed) _changed();
            if (!valid() || _query.size() < 2) return;

            QSet<QString> names;
            for (const auto& user : _remoteInChannel) names.insert(user.username.toCaseFolded());
            for (const auto& user : _remoteOutOfChannel) names.insert(user.username.toCaseFolded());
            if (names.size() >= MentionPageSize || (!scoped && !names.isEmpty())) return;
            for (const auto* user : localMentionUsers(*_channel, _query, MentionPageSize))
                names.insert(user->username.toCaseFolded());
            if (scoped) {
                if (names.size() < MentionPageSize && !names.contains(_query.toCaseFolded()))
                    searchMentionUsers(false);
                return;
            }

            // Only try the exact resolver after both searches missed and typing stopped.
            static const QRegularExpression login(QStringLiteral("^[a-zA-Z][a-zA-Z0-9._-]{1,63}$"));
            if (!names.isEmpty() || !login.match(_query).hasMatch()) return;
            QTimer::singleShot(350, this, [this, valid, transport] {
                if (!valid()) return;
                UserProfileService::instance(*transport).requestUserByUsername(_query,
                    [this, valid](const BackendUser* user) {
                        if (!valid() || !user || user->delete_at) return;
                        _remoteOutOfChannel.push_back({user->id, user->username,
                            user->first_name, user->last_name, user->nickname});
                        if (_changed) _changed();
                    });
            });
        });
}

QVector<ComposerCompletionCandidate> ComposerAutocomplete::candidates(const QString& trigger) const
{
    if (!_channel)
        return {};
    const auto query = trigger == _trigger ? _query : QString();
    if (trigger == QLatin1String(":") && _account) {
        QVector<ComposerCompletionCandidate> result;
        for (const auto& name : _account->emojiRegistry().matchingNames(query, 25))
            result.append({QStringLiteral(":%1:").arg(name), name + QLatin1Char(':'), {}, {}});
        return result;
    }
    if (trigger == QLatin1String("@"))
        return mentionCandidates(query);
    if (trigger == QLatin1String("~"))
        return channelCandidates(query);
    return {};
}

QVector<ComposerCompletionCandidate> ComposerAutocomplete::mentionCandidates(const QString& query) const
{
    using Candidate = ComposerCompletionCandidate;
    QVector<Candidate> candidates;
    QSet<QString> seen;
    const auto appendCandidate = [&candidates, &seen](Candidate candidate) {
        const QString key = candidate.insertText.toCaseFolded();
        if (key.isEmpty() || seen.contains(key)) {
            return;
        }
        seen.insert(key);
        candidates.push_back(std::move(candidate));
    };

    // Both frontends check the literal input again before displaying a row.
    // Make a matching transliteration searchable without changing insertText.
    const auto appendPerson = [&](Candidate candidate) {
        if (!query.isEmpty() && PersonSearch::local(query).size() > 1
            && (PersonSearch::contains(candidate.displayText, query)
                || std::any_of(candidate.filterKeys.cbegin(), candidate.filterKeys.cend(),
                    [&](const QString& key) { return PersonSearch::contains(key, query); })))
            candidate.filterKeys.append(query);
        appendCandidate(std::move(candidate));
    };
    const auto appendUser = [&appendPerson](const BackendUser* user) {
        if (!user || user->username.isEmpty()) {
            return;
        }

        Candidate candidate;
        candidate.displayText = user->getDisplayName();
        if (candidate.displayText.isEmpty()) {
            candidate.displayText = user->username;
        }
        candidate.insertText = user->username;
        candidate.detailText = QStringLiteral("@") + user->username;
        candidate.filterKeys.push_back(user->username);
        if (!user->nickname.isEmpty()) {
            candidate.filterKeys.push_back(user->nickname);
        }
        if (!user->first_name.isEmpty()) {
            candidate.filterKeys.push_back(user->first_name);
        }
        if (!user->last_name.isEmpty()) {
            candidate.filterKeys.push_back(user->last_name);
        }
        if (!user->email.isEmpty()) {
            candidate.filterKeys.push_back(user->email);
        }
        appendPerson(std::move(candidate));
    };

    const auto appendRemoteUser =
        [this, &appendPerson](const UserAutocompleteProfile& user) {
        if (user.username.isEmpty()) {
            return;
        }

        Candidate candidate;
        if (_channel) candidate.displayText = _channel->storage.directoryName(user.id, user.username);
        if (candidate.displayText.isEmpty()) candidate.displayText = user.displayName();
        if (candidate.displayText.isEmpty()) {
            candidate.displayText = user.username;
        }
        candidate.insertText = user.username;
        candidate.detailText = QStringLiteral("@") + user.username;
        candidate.filterKeys.push_back(user.username);
        if (!user.nickname.isEmpty()) {
            candidate.filterKeys.push_back(user.nickname);
        }
        if (!user.firstName.isEmpty()) {
            candidate.filterKeys.push_back(user.firstName);
        }
        if (!user.lastName.isEmpty()) {
            candidate.filterKeys.push_back(user.lastName);
        }
        appendPerson(std::move(candidate));
    };

    // Resolve participants independently of the bounded channel sample.
    // A root summary can cover unloaded replies, while live replies can be
    // newer than the summary. Never enumerate the account directory.
    QSet<QString> participants;
    if (!_rootId.isEmpty()) {
        const auto addParticipant = [&](const QString& id) {
            if (id.isEmpty() || participants.contains(id))
                return;
            participants.insert(id);
            const auto* user = _channel->storage.getUserById(id);
            if (user && !user->delete_at && candidates.size() < MentionSearchLimit
                && mentionUserMatchesPrefix(*user, query))
                appendUser(user);
        };
        if (const auto* root = _channel->postIdToPost.value(_rootId)) {
            addParticipant(root->user_id);
            for (const auto& id : root->threadParticipantUserIds)
                addParticipant(id);
        }
        // Reply identities survive eviction. Bound the fallback work even
        // when thousands of historical bodies are no longer resident.
        int remaining = 512;
        for (const auto& id : _channel->replyIds(_rootId)) {
            if (remaining-- == 0)
                break;
            const auto* reply = _channel->postIdToPost.value(id);
            if (reply && !reply->isDeleted && !reply->delete_at)
                addParticipant(reply->user_id);
        }
        for (const auto* results : {&_remoteInChannel, &_remoteOutOfChannel}) {
            for (const auto& user : *results) {
                if (participants.contains(user.id))
                    appendRemoteUser(user);
            }
        }
    }

    const auto firstChannel = candidates.size();
    for (const auto* user : localMentionUsers(*_channel, query, MentionSearchLimit))
        appendUser(user);
    for (const auto& user : _remoteInChannel)
        appendRemoteUser(user);
    const auto firstOutside = candidates.size();
    for (const auto& user : _remoteOutOfChannel)
        appendRemoteUser(user);

    const auto firstNonUser = candidates.size();
    const auto appendSpecial = [&appendCandidate](const QString& name,
                                                         const QString& detail) {
        Candidate candidate;
        candidate.displayText = QStringLiteral("@") + name;
        candidate.insertText = name;
        candidate.detailText = detail;
        appendCandidate(std::move(candidate));
    };
    if (QStringLiteral("channel").startsWith(query, Qt::CaseInsensitive)) {
        appendSpecial(QStringLiteral("channel"), QCoreApplication::translate("Mattermost::ChatArea", "Notify everyone in this channel"));
    }
    if (QStringLiteral("all").startsWith(query, Qt::CaseInsensitive)) {
        appendSpecial(QStringLiteral("all"), QCoreApplication::translate("Mattermost::ChatArea", "Notify everyone in this channel"));
    }
    if (QStringLiteral("here").startsWith(query, Qt::CaseInsensitive)) {
        appendSpecial(QStringLiteral("here"), QCoreApplication::translate("Mattermost::ChatArea", "Notify online members in this channel"));
    }

    const QString teamId = teamContextId();
    if (!teamId.isEmpty() && session()) {
        auto& groupService = MentionGroupService::instance(*session());
        QVector<const MentionGroup*> groups;
        const QHash<QString, QString> groupIds = groupService.mentionIds(teamId);
        groups.reserve(groupIds.size());
        for (auto it = groupIds.cbegin(); it != groupIds.cend(); ++it) {
            if (const MentionGroup* group = groupService.groupById(teamId, it.value())) {
                const bool matches = query.isEmpty()
                    || group->name.startsWith(query, Qt::CaseInsensitive)
                    || group->displayName.startsWith(query, Qt::CaseInsensitive);
                if (matches) {
                    groups.push_back(group);
                }
            }
        }
        std::sort(groups.begin(), groups.end(),
                  [](const MentionGroup* lhs, const MentionGroup* rhs) {
            return QString::localeAwareCompare(lhs->name, rhs->name) < 0;
        });
        if (groups.size() > MentionSearchLimit) {
            groups.resize(MentionSearchLimit);
        }
        for (const MentionGroup* group : groups) {
            if (!group || group->name.isEmpty()) {
                continue;
            }
            Candidate candidate;
            candidate.displayText = QStringLiteral("@") + group->name;
            candidate.insertText = group->name;
            candidate.detailText = group->displayName;
            if (group->memberCount > 0) {
                const QString countText = QCoreApplication::translate("Mattermost::ChatArea", "%n member(s)", nullptr, group->memberCount);
                candidate.detailText = candidate.detailText.isEmpty()
                    ? countText : candidate.detailText + QStringLiteral(" · ") + countText;
            }
            candidate.filterKeys.push_back(group->displayName);
            appendCandidate(std::move(candidate));
        }
    }

    {
        for (const MentionGroup& group : _remoteGroups) {
            if (group.name.isEmpty()) {
                continue;
            }
            Candidate candidate;
            candidate.displayText = QStringLiteral("@") + group.name;
            candidate.insertText = group.name;
            candidate.detailText = group.displayName;
            if (group.memberCount > 0) {
                const QString countText = QCoreApplication::translate("Mattermost::ChatArea", "%n member(s)", nullptr, group.memberCount);
                candidate.detailText = candidate.detailText.isEmpty()
                    ? countText : candidate.detailText + QStringLiteral(" · ") + countText;
            }
            candidate.filterKeys.push_back(group.displayName);
            appendCandidate(std::move(candidate));
        }
    }

    // Keep exact logins first within their own tier. An explicitly typed
    // broadcast or group name must remain reachable even in a busy channel.
    if (!query.isEmpty()) {
        const auto match = std::find_if(candidates.begin(), candidates.end(),
            [&query](const Candidate& item) {
                return item.insertText.compare(query, Qt::CaseInsensitive) == 0;
            });
        if (match != candidates.end()) {
            const auto index = match - candidates.begin();
            const auto first = index >= firstNonUser ? 0
                             : index >= firstOutside ? firstOutside
                             : index >= firstChannel ? firstChannel : 0;
            std::rotate(candidates.begin() + first, match, match + 1);
        }
    }
    return candidates;
}

QVector<ComposerCompletionCandidate> ComposerAutocomplete::channelCandidates(const QString& query) const
{
    using Candidate = ComposerCompletionCandidate;
    QVector<Candidate> candidates;
    QSet<QString> seen;
    const auto appendCandidate = [&candidates, &seen](
                                     const QString& name,
                                     const QString& displayName,
                                     const QString& purpose) {
        const QString key = name.toCaseFolded();
        if (key.isEmpty() || seen.contains(key)) {
            return;
        }
        seen.insert(key);

        Candidate candidate;
        candidate.displayText = displayName.isEmpty()
            ? QStringLiteral("~") + name : displayName;
        candidate.insertText = name;
        candidate.detailText = QStringLiteral("~") + name;
        candidate.filterKeys.push_back(name);
        if (!displayName.isEmpty()) {
            candidate.filterKeys.push_back(displayName);
        }
        if (!purpose.isEmpty()) {
            candidate.filterKeys.push_back(purpose);
        }
        candidates.push_back(std::move(candidate));
    };

    const QString teamId = teamContextId();
    const BackendTeam* team = _channel->team;
    if (!team && !teamId.isEmpty()) {
        team = _channel->storage.getTeamById(teamId);
    }

    if (team) {
        QVector<const BackendChannel*> localChannels;
        localChannels.reserve(static_cast<int>(team->channels.size()));
        for (const auto& localChannel : team->channels) {
            if (!localChannel || localChannel->name.isEmpty()) {
                continue;
            }
            const bool matches = query.isEmpty()
                || localChannel->name.contains(query, Qt::CaseInsensitive)
                || localChannel->display_name.contains(query, Qt::CaseInsensitive)
                || localChannel->purpose.contains(query, Qt::CaseInsensitive);
            if (matches) {
                localChannels.push_back(localChannel.get());
            }
        }
        std::sort(localChannels.begin(), localChannels.end(),
                  [](const BackendChannel* lhs, const BackendChannel* rhs) {
            const QString lhsName = lhs->display_name.isEmpty()
                ? lhs->name : lhs->display_name;
            const QString rhsName = rhs->display_name.isEmpty()
                ? rhs->name : rhs->display_name;
            return QString::localeAwareCompare(lhsName, rhsName) < 0;
        });
        if (localChannels.size() > ChannelReferenceSearchLimit) {
            localChannels.resize(ChannelReferenceSearchLimit);
        }
        for (const BackendChannel* localChannel : localChannels) {
            appendCandidate(localChannel->name,
                            localChannel->display_name,
                            localChannel->purpose);
        }
    }

    {
        for (const ChannelReferenceResult& remote
             : _remoteChannels) {
            appendCandidate(remote.name, remote.displayName, remote.purpose);
        }
    }


    return candidates;
}

} // namespace Mattermost
