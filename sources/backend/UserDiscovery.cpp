#include "backend/ActiveDirectory.h"
#include "UserDiscovery.h"

#include <algorithm>
#include <utility>
#include "Backend.h"
#include "Storage.h"
#include "types/BackendChannel.h"
#include "types/BackendUser.h"

namespace Mattermost {
namespace {
constexpr int SearchDelayMs = 250;
constexpr int MinimumSearchLength = 2;

QSet<QString> participantSet(const QStringList& ids)
{
    QSet<QString> result;
    for (const QString& id : ids) {
        if (!id.isEmpty()) {
            result.insert(id);
        }
    }
    return result;
}

} // namespace

UserDiscovery::UserDiscovery(Backend& backend, UserSearchOptions options, Mode mode,
                             QObject* parent)
    : QObject(parent), backend(backend), searchOptions(std::move(options)), mode(mode)
{
    searchTimer.setSingleShot(true);
    searchTimer.setInterval(SearchDelayMs);
    connect(&searchTimer, &QTimer::timeout, this, &UserDiscovery::performSearch);
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (mode == Mode::ConversationPicker) {
        if (auto* directory = ActiveDirectory::forSession(&backend)) {
            connect(directory, &ActiveDirectory::changed, this, [this, directory] {
                if (!active_) return;
                if (!directory->searchable()) directoryUsers.clear();
                emit resultsChanged();
            });
        }
    }
#endif
    connect(&backend, &Backend::sessionEnding, this, &UserDiscovery::retire);
    connect(&backend, &QObject::destroyed, this, &UserDiscovery::retire);
}

void UserDiscovery::cancelSearch()
{
    searchTimer.stop();
    ++searchGeneration;
}

void UserDiscovery::deactivate()
{
    if (!active_) return;
    active_ = false;
    cancelSearch();
    lastServerUsers.clear();
    groupMemberWaiters.clear();
    pendingGroupMemberLoads.clear();
    hydratedGroupChannels.clear();
}

void UserDiscovery::retire()
{
    if (!active_) return;
    deactivate();
    emit retired();
}

bool UserDiscovery::matchesSearch(const BackendUser& user) const
{
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (mode == Mode::ConversationPicker && !searchTerm.isEmpty()) {
        if (directoryUsers.contains(user.id)) return true;
        if (auto* directory = ActiveDirectory::get(&backend))
            if (directory->name(directory->loginFor(user)).contains(searchTerm, Qt::CaseInsensitive)) return true;
    }
#endif
    return UserProfileService::matchesUserSearch(user, searchTerm);
}

bool UserDiscovery::matchesSearch(const BackendChannel& channel) const
{
    return searchTerm.isEmpty()
        || channel.display_name.contains(searchTerm, Qt::CaseInsensitive);
}

void UserDiscovery::setSearchText(const QString& text)
{
    if (!active_) return;
    searchTimer.stop();
    directoryUsers.clear();
    searchTerm = text.trimmed();
    ++searchGeneration;

    // Existing conversations react immediately, even for one character.
    // Participant chips constrain GM results. DMs keep ordinary text-search
    // semantics whenever text is present.
    lastServerUsers.clear();
    emit resultsChanged();

    if (searchTerm.size() >= MinimumSearchLength) {
        searchTimer.start();
    }
}

void UserDiscovery::performSearch()
{
    if (!active_) return;
    UserSearchOptions options = searchOptions;
    options.term = searchTerm;
    const auto generation = searchGeneration;
    QPointer<UserDiscovery> guard(this);

    const auto publish = [guard, generation](QVector<const BackendUser*> users) {
        if (!guard || !guard->active_ || generation != guard->searchGeneration) {
            return;
        }

        QStringList userIds;
        userIds.reserve(users.size());
        for (const BackendUser* user : users) {
            if (user) {
                userIds.push_back(user->id);
            }
        }

        UserProfileService::instance(guard->backend).ensureStatuses(
            userIds, [guard, generation, users = std::move(users)]() mutable {
                if (!guard || !guard->active_ || generation != guard->searchGeneration) {
                    return;
                }
                guard->lastServerUsers = std::move(users);
                emit guard->resultsChanged();
            });
    };

    if (mode == Mode::ChannelMembers) {
        UserProfileService::instance(backend).searchChannelMembershipCandidates(
            std::move(options), [guard, generation, publish](ChannelMembershipSearchResult result) {
                if (!guard || !guard->active_ || generation != guard->searchGeneration) return;
                emit guard->membersIdentified(result.memberIds);
                publish(std::move(result.users));
            });
        return;
    }
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (mode == Mode::ConversationPicker) {
        QTimer::singleShot(850 - SearchDelayMs, this, [guard, generation] {
            if (!guard || !guard->active_ || generation != guard->searchGeneration) return;
            auto* directory = ActiveDirectory::get(&guard->backend);
            if (!directory || !directory->searchable()) return;
            const auto valid = [guard, generation, directory, revision = directory->revision()] {
                return guard && guard->active_ && generation == guard->searchGeneration
                    && ActiveDirectory::get(&guard->backend) == directory
                    && directory->revision() == revision && directory->searchable();
            };
            directory->search(guard->searchTerm, [guard, valid](const QStringList& logins) {
                if (!valid() || logins.isEmpty()) return;
                UserProfileService::instance(guard->backend).resolveDirectoryLogins(logins,
                    [guard, valid](QStringList ids) {
                        if (!valid()) return;
                        guard->directoryUsers = std::move(ids);
                        emit guard->resultsChanged();
                    });
            });
        });
    }
#endif
    UserProfileService::instance(backend).searchUsers(options, publish);
}

QStringList UserDiscovery::participantIdsForChannel(
    const BackendChannel& channel) const
{
    QStringList result;
    if (channel.type == BackendChannel::directChannel) {
        if (!channel.name.isEmpty() && channel.name != backend.getLoginUser().id) {
            result.push_back(channel.name);
        }
        return result;
    }

    if (channel.type != BackendChannel::groupChannel) {
        return result;
    }

    const QString selfId = backend.getLoginUser().id;
    for (auto it = channel.members.cbegin(); it != channel.members.cend(); ++it) {
        if (!it.key().isEmpty() && it.key() != selfId) {
            result.push_back(it.key());
        }
    }
    result.sort(Qt::CaseSensitive);
    return result;
}

bool UserDiscovery::exactlyMatches(const QSet<QString>& selected, const QStringList& participants)
{
    return !selected.isEmpty() && participantSet(participants) == selected;
}

void UserDiscovery::ensureGroupParticipants(
    BackendChannel& channel,
    std::function<void()> callback)
{
    if (!active_) return;
    if (channel.type != BackendChannel::groupChannel) {
        if (callback) {
            callback();
        }
        return;
    }

    if (hydratedGroupChannels.contains(channel.id) || !channel.members.isEmpty()) {
        hydratedGroupChannels.insert(channel.id);
        if (callback) {
            callback();
        }
        return;
    }

    if (callback) {
        groupMemberWaiters[channel.id].push_back(std::move(callback));
    }
    if (pendingGroupMemberLoads.contains(channel.id)) {
        return;
    }

    pendingGroupMemberLoads.insert(channel.id);
    const QString channelId = channel.id;
    QPointer<UserDiscovery> guard(this);
    UserProfileService::instance(backend).ensureGroupChannelMembers(
        channel, [guard, channelId] {
            if (!guard || !guard->active_) {
                return;
            }

            guard->pendingGroupMemberLoads.remove(channelId);
            guard->hydratedGroupChannels.insert(channelId);
            const auto waiters = guard->groupMemberWaiters.take(channelId);
            for (const auto& waiter : waiters) {
                if (waiter) {
                    waiter();
                }
            }

            // Participant filtering of GMs needs the authoritative small
            // member set regardless of whether text search is also active.
            if (guard && guard->active_) emit guard->groupParticipantsChanged();
        });
}

UserDiscovery::Projection UserDiscovery::project(const QSet<QString>& selected, const QSet<QString>& disabled)
{
    const bool hasSelectedParticipants = mode == Mode::ConversationPicker
        && !selected.isEmpty();
    const bool participantOnlyFilter = hasSelectedParticipants
        && searchTerm.isEmpty();

    Projection result;
    if (!active_) return result;
    QSet<QString> addedUserIds;
    const QString currentUserId = backend.getLoginUser().id;

    const auto& directChannels = backend.getStorage().directChannelsByUser;
    for (auto it = directChannels.constBegin();
         mode != Mode::ChannelMembers && it != directChannels.constEnd(); ++it) {
        const QString userId = it.key();
        const BackendUser* user = backend.getStorage().getUserById(userId);
        if (!user || user->id == currentUserId) {
            continue;
        }

        if (participantOnlyFilter) {
            if (selected.size() != 1
                || !selected.contains(user->id)) {
                continue;
            }
        } else if (!matchesSearch(*user)) {
            continue;
        }

        result.users.push_back({user, false, it.value() ? it.value()->id : QString()});
        addedUserIds.insert(user->id);
    }

    // Remote user rows are discovery candidates, not existing conversations.
    // Participant-only mode intentionally suppresses them and shows only DMs/GMs
    // containing the chosen participants.
    if (!participantOnlyFilter) {
        auto candidates = lastServerUsers;
        for (const auto& id : directoryUsers) {
            const auto* person = backend.getStorage().getUserById(id);
            if (person && !person->delete_at) candidates.append(person);
        }
        for (const BackendUser* user : candidates) {
            if (!user || user->id == currentUserId
                || addedUserIds.contains(user->id)
                || !matchesSearch(*user)) {
                continue;
            }
            const auto it = directChannels.constFind(user->id);
            result.users.push_back({user, disabled.contains(user->id),
                mode != Mode::ChannelMembers && it != directChannels.cend() && it.value()
                    ? it.value()->id : QString()});
            addedUserIds.insert(user->id);
        }
    }

    QVector<BackendChannel*> groupChannels;
    groupChannels.reserve(
        static_cast<int>(backend.getStorage().groupChannels.channels.size()));
    for (const auto& ownedChannel : backend.getStorage().groupChannels.channels) {
        BackendChannel* channel = ownedChannel.get();
        if (!channel || mode == Mode::ChannelMembers) {
            continue;
        }

        if (hasSelectedParticipants) {
            if (!hydratedGroupChannels.contains(channel->id)
                && channel->members.isEmpty()) {
                ensureGroupParticipants(*channel);
                continue;
            }
            const auto available = participantSet(participantIdsForChannel(*channel));
            bool containsAll = true;
            for (const auto& id : selected) if (!available.contains(id)) { containsAll = false; break; }
            if (!containsAll) {
                continue;
            }
        }
        if (!matchesSearch(*channel)) {
            continue;
        }

        groupChannels.push_back(channel);
    }

    std::sort(groupChannels.begin(), groupChannels.end(),
              [](const BackendChannel* lhs, const BackendChannel* rhs) {
        return lhs->display_name.compare(
            rhs->display_name, Qt::CaseInsensitive) < 0;
    });

    for (const auto* channel : std::as_const(groupChannels))
        result.groups.push_back({channel->id, channel->display_name, participantIdsForChannel(*channel)});
    return result;
}

UserDiscovery::Actions UserDiscovery::actions(const QSet<QString>& selected,
    const QString& conversationId, const QStringList& participants, const QString& userId)
{
    Actions result;
    if (!selected.isEmpty()) {
        result.open = !conversationId.isEmpty() && exactlyMatches(selected, participants);
        result.create = !result.open;
    } else {
        result.open = !conversationId.isEmpty();
        result.create = !result.open && !userId.isEmpty();
    }
    const auto count = selected.isEmpty() ? (userId.isEmpty() ? 0 : 1) : selected.size();
    result.tooMany = count > MaxRemoteGroupParticipants;
    result.canCreate = result.create && count > 0 && !result.tooMany;
    return result;
}

void UserDiscovery::createConversation(QStringList userIds, std::function<void(QString)> done,
                                       std::function<void(const QString&)> failed)
{
    if (!active_ || !done) return;
    userIds.removeAll(backend.getLoginUser().id);
    userIds.removeAll(QString());
    userIds.removeDuplicates();
    if (userIds.isEmpty() || userIds.size() > MaxRemoteGroupParticipants) {
        if (failed) failed(tr("Invalid participant count."));
        return;
    }
    QPointer<UserDiscovery> guard(this);
    const auto complete = [guard, done = std::move(done)](BackendChannel& channel) {
        if (guard && guard->active_) done(channel.id);
    };
    const auto fail = [guard, failed = std::move(failed)](const QString& error) {
        if (guard && guard->active_ && failed) failed(error);
    };
    for (const auto& id : userIds) {
        const auto* user = backend.getStorage().getUserById(id);
        if (!user || user->delete_at) {
            fail(tr("A participant is no longer available."));
            return;
        }
    }
    if (userIds.size() == 1) {
        const auto& id = userIds.first();
        if (auto* existing = backend.getStorage().getDirectChannelByUserId(id)) {
            if (!backend.getStorage().channelMembershipUnconfirmed(existing->id))
                complete(*existing);
            else
                backend.createDirectChannelDetailed(*backend.getStorage().getUserById(id),
                    [complete, fail](BackendChannel* channel, const QString& error) {
                        if (channel) complete(*channel); else fail(error);
                    });
        } else {
            backend.createDirectChannelDetailed(*backend.getStorage().getUserById(id),
                [complete, fail](BackendChannel* channel, const QString& error) {
                    if (channel) complete(*channel); else fail(error);
                });
        }
    } else {
        backend.createGroupChannel(userIds, complete, fail);
    }
}

} // namespace Mattermost
