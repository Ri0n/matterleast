// SPDX-License-Identifier: MIT
#include "MobileCollectionModel.h"
#include "MobileTimelineModel.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/MentionGroupService.h"
#include "backend/types/BackendTeam.h"
#include "backend/DraftService.h"
#include "backend/PostCollectionPager.h"
#include "backend/PostSearchOrder.h"
#include "backend/PostCreateService.h"
#include "application/PostTimeChoice.h"
#include "application/ScheduledPostPresentation.h"
#include "chat-area/post/PostDateBoundaryPresentation.h"
#include <QLocale>
#include <QJsonArray>
#include "backend/Storage.h"
#include "backend/types/BackendPost.h"
#include "backend/types/UserCustomStatus.h"
#include "backend/types/BackendChannel.h"
#include <QDateTime>
#include <QTimer>
#include <QSet>
#include <utility>
#include <algorithm>

namespace Mattermost {

MobileCollectionModel::MobileCollectionModel(QObject* parent) : QAbstractListModel(parent) {}
MobileCollectionModel::~MobileCollectionModel() = default;

int MobileCollectionModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(_rows.size());
}

QVariant MobileCollectionModel::data(const QModelIndex& index, int role) const
{
    return index.isValid() && index.row() >= 0 && index.row() < _rows.size() && role == RowRole
        ? QVariant(_rows.at(index.row())) : QVariant();
}

QHash<int, QByteArray> MobileCollectionModel::roleNames() const
{
    return {{RowRole, QByteArrayLiteral("rowData")}};
}

QVariantMap MobileCollectionModel::entry(const QString& key) const
{
    for (const auto& row : _rows)
        if (row.value(QStringLiteral("key")).toString() == key)
            return row;
    return {};
}

QString MobileCollectionModel::title() const
{
    return titleForMode(_mode);
}

QString MobileCollectionModel::titleForMode(Mode mode)
{
    switch (mode) {
    case Saved: return tr("Saved");
    case Drafts: return tr("Drafts");
    case RecentMentions: return tr("Recent mentions");
    case Search: return tr("Search messages");
    case Pinned: return tr("Pinned messages");
    default: return {};
    }
}

QString MobileCollectionModel::status() const
{
    if (_mode == None) return {};
    if (_mode == Search && _terms.isEmpty()) return tr("Enter search terms");
    if (_failed) return tr("Could not load messages. Retry.");
    if (loading()) return tr("Loading…");
    if (!online() && _mode != Drafts) return tr("Offline");
    if (_rows.isEmpty()) {
        if (_mode == Drafts && pendingDraftRemovalCount())
            return tr("Confirm deletion in the header or undo to restore drafts.");
        return _mode == Drafts ? tr("No drafts") : tr("No messages");
    }
    return {};
}

bool MobileCollectionModel::loading() const { return _pinnedLoading || (_pager && _pager->loading()); }
bool MobileCollectionModel::online() const { return _session && _account; }

bool MobileCollectionModel::scheduledAvailable() const
{
    return _mode == Drafts && _session && _session->postCreator().scheduledPostsAvailable();
}

void MobileCollectionModel::openScheduled()
{
    openScheduledFor({}, {});
}

void MobileCollectionModel::openScheduledFor(const QString& channel, const QString& root)
{
    if (!scheduledAvailable()) return;
    cancelDraftRemovals();
    _scheduledChannel = channel;
    _scheduledRoot = root;
    _scheduledOpen = true;
    reloadScheduled();
}

void MobileCollectionModel::closeScheduled()
{
    ++_scheduledGeneration;
    _scheduledOpen = _scheduledBusy = _scheduledDirty = false;
    _scheduledRows.clear();
    _scheduledChannel.clear();
    _scheduledRoot.clear();
    _scheduledError.clear();
    emit scheduledChanged();
}

void MobileCollectionModel::reloadScheduled()
{
    if (!_scheduledOpen || !scheduledAvailable()) return;
    if (_scheduledBusy) { _scheduledDirty = true; return; }
    const auto generation = ++_scheduledGeneration;
    const QPointer<MobileCollectionModel> guard(this);
    const QPointer<Backend> session(_session);
    _scheduledBusy = true;
    _scheduledError.clear();
    emit scheduledChanged();
    if (!guard || !session || generation != _scheduledGeneration) return;
    session->postCreator().retrieveScheduledPosts([guard, session, generation](const QJsonArray& rows, const QString& error) {
        if (!guard || !session || guard->_session != session || generation != guard->_scheduledGeneration)
            return;
        if (error.isEmpty() || !rows.isEmpty()) {
            guard->_scheduledRows.clear();
            QDate previousDay;
            for (const auto& value : rows) {
                const auto post = value.toObject();
                if (!guard->_scheduledChannel.isEmpty()
                    && post.value(QStringLiteral("channel_id")).toString() != guard->_scheduledChannel)
                    continue;
                if (!guard->_scheduledRoot.isEmpty()
                    && post.value(QStringLiteral("root_id")).toString() != guard->_scheduledRoot)
                    continue;
                if (!guard->_account) break;
                BackendPost snapshot(scheduledPostPresentation(post), *guard->_account->storage());
                const auto time = snapshot.getCreationTime();
                const auto day = time.date();
                QVariantMap row{{QStringLiteral("wire"), post.toVariantMap()},
                    {QStringLiteral("id"), snapshot.id},
                    {QStringLiteral("presentation"), guard->postRow(snapshot)},
                    {QStringLiteral("dayLabel"), day != previousDay
                        ? PostDateBoundaryPresentation::label(day) : QString()}};
                previousDay = day;
                guard->_scheduledRows.append(row);
            }
        }
        guard->_scheduledBusy = false;
        guard->_scheduledError = error;
        const bool dirty = std::exchange(guard->_scheduledDirty, false);
        emit guard->scheduledChanged();
        if (guard && dirty) guard->reloadScheduled();
    });
}

QVariantMap MobileCollectionModel::scheduledEntry(const QString& id) const
{
    for (const auto& row : _scheduledRows)
        if (row.toMap().value(QStringLiteral("id")).toString() == id)
            return row.toMap().value(QStringLiteral("wire")).toMap();
    return {};
}

void MobileCollectionModel::finishScheduledMutation(bool success, const QString& error)
{
    _scheduledBusy = false;
    _scheduledError = error;
    const bool dirty = std::exchange(_scheduledDirty, false);
    const QPointer<MobileCollectionModel> guard(this);
    emit scheduledChanged();
    if (!guard) return;
    emit scheduledMutationFinished(success);
    if (guard && (success || dirty)) reloadScheduled();
}

bool MobileCollectionModel::rescheduleScheduled(const QString& id, const QString& choice)
{
    const auto row = scheduledEntry(id);
    const auto time = PostTimeChoice::resolve(choice);
    if (!_scheduledOpen || _scheduledBusy || !scheduledAvailable() || row.isEmpty()
        || !time.isValid() || time <= QDateTime::currentDateTime()) return false;
    const auto post = row;
    const auto generation = ++_scheduledGeneration;
    const QPointer<MobileCollectionModel> guard(this);
    const QPointer<Backend> session(_session);
    _scheduledBusy = true;
    _scheduledError.clear();
    emit scheduledChanged();
    if (!guard || !session || generation != _scheduledGeneration) return false;
    session->postCreator().updateScheduledPost(QJsonObject::fromVariantMap(post), post.value(QStringLiteral("message")).toString(), time.toMSecsSinceEpoch(),
        [guard, generation](bool ok, const QString& error) {
            if (guard && generation == guard->_scheduledGeneration) guard->finishScheduledMutation(ok, error);
        });
    return true;
}

bool MobileCollectionModel::cancelScheduled(const QString& id)
{
    if (!_scheduledOpen || _scheduledBusy || !scheduledAvailable() || scheduledEntry(id).isEmpty()) return false;
    const auto generation = ++_scheduledGeneration;
    const QPointer<MobileCollectionModel> guard(this);
    const QPointer<Backend> session(_session);
    _scheduledBusy = true;
    _scheduledError.clear();
    emit scheduledChanged();
    if (!guard || !session || generation != _scheduledGeneration) return false;
    session->postCreator().deleteScheduledPost(id, [guard, generation](bool ok, const QString& error) {
        if (guard && generation == guard->_scheduledGeneration) guard->finishScheduledMutation(ok, error);
    });
    return true;
}
bool MobileCollectionModel::canLoad() const
{
    return _pager && _mode != Drafts && (_mode != Search || !_terms.isEmpty())
        && _pager->canRequest();
}

void MobileCollectionModel::clear()
{
    _statusWatch.reset();
    const bool wasSearch = _mode == Search;
    _pendingDraftRemovals.clear();
    closeScheduled();
    disconnect(_scheduledConnection);
    disconnect(_scheduledAvailability);
    ++_pinnedGeneration;
    _pinnedLoading = false;
    _pinnedChannel.clear();
    _pinnedChannelId.clear();
    disconnect(_flagConnection);
    _connections.reset();
    _pager.reset();
    _session.clear();
    _account.clear();
    _mode = None;
    _terms.clear();
    _searchTeamId.clear();
    _failed = false;
    beginResetModel();
    _rows.clear();
    endResetModel();
    if (wasSearch) {
        emit searchScopesChanged();
        emit savedSearchesChanged();
    }
    emit changed();
}

void MobileCollectionModel::open(Account& account, Mode mode, const QString& terms, const QString& teamId)
{
    clear();
    _account = &account;
    _mode = mode;
    if (mode == Search) {
        _terms = terms.trimmed();
        _searchTeamId = teamId;
    }
    _connections = std::make_unique<QObject>();
    if (mode == Search) {
        connect(&account, &Account::savedSearchesChanged, _connections.get(),
                [this] { emit savedSearchesChanged(); });
        emit searchScopesChanged();
        emit savedSearchesChanged();
    }
    if (mode != Drafts) {
        _pager = std::make_unique<PostCollectionPager>(account);
        connect(_pager.get(), &PostCollectionPager::pageReady, this, &MobileCollectionModel::appendPosts);
        connect(_pager.get(), &PostCollectionPager::changed, this, &MobileCollectionModel::changed);
        connect(_pager.get(), &PostCollectionPager::failed, this, [this] {
            _failed = true;
            emit changed();
        });
    } else {
        connect(&account.drafts(), &DraftService::draftsChanged, _connections.get(),
                [this] { refreshDrafts(); }, Qt::QueuedConnection);
    }
    connect(&account, &Account::sessionChanged, _connections.get(),
            [this](Backend* session) { bindSession(session); });
    // The first bind already requests the first network page. Do not reset
    // and issue a duplicate request while the same page is in flight.
    bindSession(account.backend());
    if (_mode == Drafts)
        refresh();
}

void MobileCollectionModel::openPinned(Account& account, BackendChannel& channel)
{
    clear();
    _account = &account;
    _mode = Pinned;
    _pinnedChannel = &channel;
    _pinnedChannelId = channel.id;
    _connections = std::make_unique<QObject>();
    connect(&channel, &BackendChannel::onPinnedPostsReceived, _connections.get(),
            [this] { refreshPinnedRows(); });
    connect(&channel, &BackendChannel::onLeave, _connections.get(), [this] { clear(); });
    connect(&channel, &QObject::destroyed, _connections.get(), [this] { clear(); });
    connect(&account, &Account::sessionChanged, _connections.get(),
            [this](Backend* session) { bindSession(session); });
    refreshPinnedRows();
    bindSession(account.backend());
}

void MobileCollectionModel::refreshPinnedRows()
{
    if (_mode != Pinned || !_account || !_pinnedChannel)
        return;
    QVector<QVariantMap> rows;
    for (const auto& post : _pinnedChannel->pinnedPosts) {
        if (post && !post->id.isEmpty() && post->channel_id == _pinnedChannelId
            && !post->isDeleted && !post->hidden)
            rows.append(postRow(*post));
    }
    replaceRows(rows);
    emit changed();
}

void MobileCollectionModel::bindSession(Backend* session)
{
    disconnect(_flagConnection);
    disconnect(_scheduledConnection);
    disconnect(_scheduledAvailability);
    closeScheduled();
    _session = session;
    if (session && _mode == Drafts) {
        _scheduledConnection = connect(session, &Backend::scheduledPostsChanged, this, &MobileCollectionModel::reloadScheduled);
        _scheduledAvailability = connect(session, &Backend::scheduledPostsAvailabilityChanged, this, &MobileCollectionModel::changed);
    }
    if (_mode == Pinned) {
        ++_pinnedGeneration;
        _pinnedLoading = false;
        if (session) {
            if (_pinnedChannel && _pinnedChannel->team)
                MentionGroupService::instance(*session).ensureTeamGroups(_pinnedChannel->team->id);
            refresh();
        } else emit changed();
        return;
    }
    if (session && _mode == Saved) {
        _flagConnection = connect(session, &Backend::onFlaggedPostChanged, this,
            [this](const QString& id, bool flagged) {
                if (!flagged) {
                    for (int i = 0; i < _rows.size(); ++i) {
                        if (_rows.at(i).value(QStringLiteral("key")).toString() != id)
                            continue;
                        beginRemoveRows({}, i, i);
                        _rows.removeAt(i);
                        endRemoveRows();
                        emit changed();
                        break;
                    }
                } else if (entry(id).isEmpty() && !loading()) {
                    QTimer::singleShot(0, this, [this] {
                        if (_mode == Saved && !loading()) refresh();
                    });
                }
            });
    }
    if (_pager) {
        _pager->sessionChanged(session != nullptr);
        if (session && (_pager->retryPending() || _rows.isEmpty()))
            loadMore();
    }
    emit changed();
}

void MobileCollectionModel::refresh()
{
    if (!_account || _mode == None)
        return;
    if (_mode == Pinned) {
        refreshPinnedRows();
        if (!_session || !_pinnedChannel || _pinnedLoading)
            return;
        _failed = false;
        _pinnedLoading = true;
        const auto generation = ++_pinnedGeneration;
        emit changed();
        const QPointer<MobileCollectionModel> guard(this);
        _session->retrieveChannelPinnedPosts(*_pinnedChannel, [guard, generation](bool success) {
            if (!guard || guard->_pinnedGeneration != generation)
                return;
            guard->_pinnedLoading = false;
            guard->_failed = !success;
            emit guard->changed();
        });
        return;
    }
    if (_mode == Drafts) {
        refreshDrafts();
        if (online()) _account->drafts().syncAllTeams();
        return;
    }
    _failed = false;
    _statusWatch.reset();
    beginResetModel();
    _rows.clear();
    endResetModel();
    _pager->reset();
    loadMore();
    emit changed();
}

QVariantList MobileCollectionModel::searchScopes() const
{
    QVariantList scopes{QVariantMap{{"id", QString()}, {"label", tr("All teams")}}};
    if (!_account || _mode != Search)
        return scopes;
    QVector<const BackendTeam*> teams;
    for (const auto& entry : _account->storage()->teams)
        if (!entry.second.delete_at)
            teams.append(&entry.second);
    std::sort(teams.begin(), teams.end(), [](const BackendTeam* a, const BackendTeam* b) {
        return QString::localeAwareCompare(a->display_name, b->display_name) < 0;
    });
    for (const auto* team : teams)
        scopes.append(QVariantMap{{"id", team->id}, {"label", team->display_name}});
    return scopes;
}

QVariantList MobileCollectionModel::savedSearches() const
{
    QVariantList result;
    if (_account && _mode == Search)
        for (const auto& search : _account->savedSearches())
            result.append(QVariantMap{{"id", search.id}, {"name", search.name},
                                      {"terms", search.terms}, {"teamId", search.teamId}});
    return result;
}

bool MobileCollectionModel::saveSearchFavorite(const QString& teamId, const QString& terms, const QString& name)
{
    if (!_account || _mode != Search)
        return false;
    return _account->saveSearch(teamId, terms, name);
}

bool MobileCollectionModel::removeSearchFavorite(const QString& id)
{
    return _account && _mode == Search && _account->removeSavedSearch(id);
}

void MobileCollectionModel::search(const QString& terms, const QString& teamId)
{
    if (_mode != Search || !_account
        || (!teamId.isEmpty() && !_account->storage()->getTeamById(teamId)))
        return;
    _terms = terms.trimmed();
    _searchTeamId = teamId;
    refresh();
}

void MobileCollectionModel::loadMore()
{
    if (!canLoad())
        return;
    _failed = false;
    const auto kind = _mode == Saved ? PostCollectionPager::Kind::Saved
        : _mode == RecentMentions ? PostCollectionPager::Kind::RecentMentions
                                  : PostCollectionPager::Kind::Search;
    _pager->loadNext(kind, _searchTeamId, _terms);
}

QString MobileCollectionModel::origin(const QString& channel, const QString& root) const
{
    QString label;
    if (const auto* current = _account->storage()->getChannelById(channel)) {
        label = current->type == BackendChannel::directChannel
            ? _account->storage()->getUserDisplayNameByUserId(current->name)
            : (current->display_name.isEmpty() ? current->name : current->display_name);
    }
    if (label.isEmpty()) label = tr("Channel %1").arg(channel.left(8));
    if (!root.isEmpty()) label += tr(" · thread");
    return label;
}

QVariantMap MobileCollectionModel::postRow(const BackendPost& post) const
{
    auto row = MobileTimelineModel::postPayload(post, _account->storage()->loginUser
        ? _account->storage()->loginUser->id : QString(), _account->storage());
    row.insert(QStringLiteral("key"), post.id);
    row.insert(QStringLiteral("createAt"), QVariant::fromValue<qulonglong>(post.create_at));
    row.insert(QStringLiteral("origin"), origin(post.channel_id, post.root_id));
    row.insert(QStringLiteral("channel"), post.channel_id);
    row.insert(QStringLiteral("root"), post.root_id);
    row.insert(QStringLiteral("draft"), false);

    return row;
}

void MobileCollectionModel::appendPosts(const QVector<QJsonObject>& raw)
{
    if (!_account)
        return;
    QVector<QVariantMap> rows;
    QSet<QString> teams;
    rows.reserve(raw.size());
    for (const auto& object : raw) {
        BackendPost post(object, *_account->storage());
        if (post.id.isEmpty()) continue;
        auto row = postRow(post);
        rows.append(row);
        const auto* channel = _account->storage()->getChannelById(post.channel_id);
        if (channel && channel->team)
            teams.insert(channel->team->id);
    }
    if (_session)
        for (const auto& team : teams)
            MentionGroupService::instance(*_session).ensureTeamGroups(team);
    if (rows.isEmpty()) return;
    if (_mode == Search) {
        for (auto& row : rows) {
            const auto position = std::lower_bound(_rows.cbegin(), _rows.cend(), row,
                [](const QVariantMap& lhs, const QVariantMap& rhs) {
                    return PostSearchOrder::precedes(
                        lhs.value("createAt").toULongLong(), lhs.value("key").toString(),
                        rhs.value("createAt").toULongLong(), rhs.value("key").toString());
                });
            const int index = int(position - _rows.cbegin());
            beginInsertRows({}, index, index);
            _rows.insert(index, std::move(row));
            endInsertRows();
        }
        refreshAuthorStatuses();
        return;
    }
    const int first = int(_rows.size());
    beginInsertRows({}, first, first + int(rows.size()) - 1);
    _rows += rows;
    endInsertRows();
    refreshAuthorStatuses();
}

void MobileCollectionModel::refreshDrafts()
{
    if (_mode != Drafts || !_account)
        return;
    const auto drafts = _account->drafts().drafts();
    QSet<QString> hidden;
    // A server update or deletion may arrive while a draft is hidden.
    // Never delete a newer revision merely because its key is unchanged.
    for (auto it = _pendingDraftRemovals.begin(); it != _pendingDraftRemovals.end();) {
        const auto match = std::find_if(drafts.cbegin(), drafts.cend(), [&it](const DraftEntry& draft) {
            return draft.key() == it->first && draft.updateAt == it->second;
        });
        if (match == drafts.cend())
            it = _pendingDraftRemovals.erase(it);
        else {
            hidden.insert(it->first);
            ++it;
        }
    }
    QVector<QVariantMap> rows;
    for (const auto& draft : drafts) {
        if (hidden.contains(draft.key()))
            continue;
        QString message = draft.message;
        if (!draft.attachmentPaths.isEmpty()) message += tr("\n[Attachments]");
        rows.append({{QStringLiteral("key"), draft.key()},
                     {QStringLiteral("channel"), draft.channelId},
                     {QStringLiteral("root"), draft.rootId},
                     {QStringLiteral("origin"), origin(draft.channelId, draft.rootId)},
                     {QStringLiteral("draft"), true},
                     {QStringLiteral("recovered"), draft.isRecovered()},
                     {QStringLiteral("message"), message},
                     {QStringLiteral("author"), draft.isRecovered() ? tr("Recovered draft") : tr("Draft")},
                     {QStringLiteral("authorId"), QString()},
                     {QStringLiteral("avatarDigest"), QString()},
                     {QStringLiteral("outgoing"), true},
                     {QStringLiteral("timestamp"), QDateTime::fromMSecsSinceEpoch(draft.updateAt).toLocalTime().toString(QStringLiteral("HH:mm"))}});
    }
    replaceRows(rows);
    emit changed();
}

void MobileCollectionModel::replaceRows(const QVector<QVariantMap>& rows)
{
    QSet<QString> wanted;
    for (const auto& row : rows) wanted.insert(row.value(QStringLiteral("key")).toString());
    for (int i = int(_rows.size()) - 1; i >= 0; --i) {
        if (wanted.contains(_rows.at(i).value(QStringLiteral("key")).toString())) continue;
        beginRemoveRows({}, i, i);
        _rows.removeAt(i);
        endRemoveRows();
    }
    for (int i = 0; i < rows.size(); ++i) {
        const auto& row = rows.at(i);
        int old = i;
        while (old < _rows.size() && _rows.at(old).value(QStringLiteral("key")) != row.value(QStringLiteral("key"))) ++old;
        if (old == _rows.size()) {
            beginInsertRows({}, i, i);
            _rows.insert(i, row);
            endInsertRows();
        } else {
            if (old != i) {
                beginMoveRows({}, old, old, {}, i);
                _rows.move(old, i);
                endMoveRows();
            }
            if (_rows.at(i) != row) {
                _rows[i] = row;
                emit dataChanged(index(i), index(i), {RowRole});
            }
        }
    }
    refreshAuthorStatuses();
}

void MobileCollectionModel::refreshAuthorStatuses()
{
    QSet<const BackendUser*> authors;
    if (_account) {
        for (int i = 0; i < _rows.size(); ++i) {
            auto& row = _rows[i];
            const auto id = row.value(QStringLiteral("authorId")).toString();
            if (id.isEmpty()) continue;
            const auto* author = _account->storage()->getUserById(id);
            if (author) authors.insert(author);
            const auto name = author ? UserCustomStatus::name(*author) : QString();
            const auto text = author ? UserCustomStatus::text(*author) : QString();
            if (row.value(QStringLiteral("authorStatusName")).toString() == name
                && row.value(QStringLiteral("authorStatusText")).toString() == text)
                continue;
            row.insert(QStringLiteral("authorStatusName"), name);
            row.insert(QStringLiteral("authorStatusText"), text);
            emit dataChanged(index(i), index(i), {RowRole});
        }
    }
    _statusWatch.update(authors, [this] { refreshAuthorStatuses(); }, false);
}

bool MobileCollectionModel::removePinned(const QString& key)
{
    if (_mode != Pinned || !online() || !_pinnedChannel || entry(key).isEmpty())
        return false;
    _session->setPostPinned(key, _pinnedChannelId, false);
    return true;
}

bool MobileCollectionModel::stageDraftRemoval(const QString& accountId, const QString& key)
{
    if (_mode != Drafts || _scheduledOpen || !_account || _account->id() != accountId
        || key.isEmpty() || entry(key).isEmpty())
        return false;
    DraftEntry draft;
    if (!_account->drafts().findDraftByKey(key, draft))
        return false;
    _pendingDraftRemovals.append(qMakePair(key, draft.updateAt));
    refreshDrafts();
    return true;
}

void MobileCollectionModel::undoDraftRemoval()
{
    if (_pendingDraftRemovals.isEmpty())
        return;
    _pendingDraftRemovals.removeLast();
    refreshDrafts();
}

void MobileCollectionModel::cancelDraftRemovals()
{
    if (_pendingDraftRemovals.isEmpty())
        return;
    _pendingDraftRemovals.clear();
    refreshDrafts();
}

void MobileCollectionModel::commitDraftRemovals()
{
    if (_mode != Drafts || _scheduledOpen || !_account || _pendingDraftRemovals.isEmpty())
        return;
    const QPointer<Account> owner = _account;
    const auto pending = std::exchange(_pendingDraftRemovals, {});
    for (const auto& removal : pending) {
        if (!owner || _account != owner || _mode != Drafts)
            break;
        DraftEntry current;
        if (owner->drafts().findDraftByKey(removal.first, current) && current.updateAt == removal.second)
            owner->drafts().removeDraftByKey(removal.first);
    }
    refreshDrafts();
}

bool MobileCollectionModel::removeSaved(const QString& key)
{
    if (_mode != Saved || !online() || entry(key).isEmpty())
        return false;
    _session->setPostSaved(key, false);
    return true;
}

}
