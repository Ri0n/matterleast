// SPDX-License-Identifier: MIT
#include "PostCollectionPager.h"

#include <algorithm>
#include "Account.h"
#include "PostRepository.h"
#include "RecentMentionsPolicy.h"
#include "Storage.h"

namespace Mattermost {

PostCollectionPager::PostCollectionPager(Account& account) : _account(&account) {}

void PostCollectionPager::reset()
{
    ++_generation;
    _seen.clear();
    _buffer.clear();
    _bufferOffset = 0;
    _nextPage = 0;
    _loading = false;
    _serverHasMore = false;
    _retry = false;
    emit changed();
}

void PostCollectionPager::sessionChanged(bool online)
{
    _retry = _retry || _loading;
    ++_generation;
    _loading = false;
    _online = online;
    emit changed();
}

bool PostCollectionPager::hasMore() const
{
    return (_online && _serverHasMore) || _bufferOffset < _buffer.size();
}

bool PostCollectionPager::canRequest() const
{
    return !_loading && (_bufferOffset < _buffer.size()
        || (_online && (_nextPage == 0 || _serverHasMore || _retry)));
}

void PostCollectionPager::appendPage(const QVector<QJsonObject>& raw)
{
    QVector<QJsonObject> page;
    page.reserve(raw.size());
    for (const auto& post : raw) {
        const auto id = post.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || _seen.contains(id))
            continue;
        _seen.insert(id);
        page.append(post);
    }
    if (!page.isEmpty())
        emit pageReady(page);
}

void PostCollectionPager::appendBuffered()
{
    const int end = std::min(int(_buffer.size()), _bufferOffset + PageSize);
    QVector<QJsonObject> page;
    for (int i = _bufferOffset; i < end; ++i)
        page.append(_buffer.at(i));
    _bufferOffset = end;
    if (_bufferOffset == _buffer.size()) {
        _buffer.clear();
        _bufferOffset = 0;
    }
    const QPointer<PostCollectionPager> guard(this);
    const auto generation = _generation;
    appendPage(page);
    if (guard && guard->_generation == generation)
        emit changed();
}

void PostCollectionPager::loadNext(Kind kind, const QString& teamId, const QString& terms)
{
    if (!canRequest() || !_account || (kind == Kind::Search && terms.trimmed().isEmpty()))
        return;
    if (_bufferOffset < _buffer.size()) {
        appendBuffered();
        return;
    }
    _retry = false;
    _loading = true;
    emit changed();
    const auto generation = _generation;
    const int page = _nextPage;
    QPointer<PostCollectionPager> guard(this);
    auto completed = [guard, generation, page](const PostRepository::CollectionPage& result) {
        if (!guard || generation != guard->_generation)
            return;
        guard->_loading = false;
        if (!result.success) {
            // Repository cancellation may precede the view's session signal.
            if (guard->_account && !guard->_account->posts().online()) {
                guard->_retry = true;
                guard->changed();
                return;
            }
            guard->_serverHasMore = false;
            guard->_retry = true;
            emit guard->changed();
            emit guard->failed();
            return;
        }
        guard->_nextPage = page + 1;
        if (result.completeResultSet) {
            guard->_serverHasMore = false;
            guard->_buffer = result.posts;
            guard->_bufferOffset = 0;
            guard->appendBuffered();
            return;
        }
        const auto before = guard->_seen.size();
        guard->appendPage(result.posts);
        if (!guard || generation != guard->_generation)
            return;
        guard->_serverHasMore = result.hasMore && guard->_seen.size() > before;
        emit guard->changed();
    };
    auto& repository = _account->posts();
    switch (kind) {
    case Kind::Saved:
        repository.loadFlaggedPosts(page, PageSize, std::move(completed));
        break;
    case Kind::RecentMentions:
        if (const auto* user = _account->storage()->loginUser)
            repository.searchRecentMentions(RecentMentionsPolicy::searchTerms(*user),
                                            page, PageSize, std::move(completed));
        else
            completed({});
        break;
    case Kind::Search:
        repository.searchPosts(teamId, terms, page, PageSize, std::move(completed));
        break;
    }
}
}
