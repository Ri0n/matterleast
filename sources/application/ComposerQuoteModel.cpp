// SPDX-License-Identifier: MIT
#include "ComposerQuoteModel.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"

namespace Mattermost {

void ComposerQuoteModel::clear()
{
    ++_generation;
    if (_owner)
        disconnect(_owner.data(), nullptr, this, nullptr);
    if (_channel)
        disconnect(_channel.data(), nullptr, this, nullptr);
    _lease.reset();
    _owner.clear();
    _channel.clear();
    _postId.clear();
    _attempted = _pending = false;
}

const BackendPost* ComposerQuoteModel::post() const
{
    const auto* body = _lease.get();
    return _owner && _channel && body && body->id == _postId
        && body->channel_id == _channel->id && !body->isDeleted ? body : nullptr;
}

void ComposerQuoteModel::setTarget(Account& owner, BackendChannel& channel, const QString& id)
{
    if (id.isEmpty() || &channel.storage != owner.storage()) {
        clear();
        return;
    }
    if (_owner != &owner || _channel != &channel || _postId != id) {
        clear();
        _owner = &owner;
        _channel = &channel;
        _postId = id;
        const auto invalidate = [this] { clear(); emit changed(); };
        connect(&owner, &Account::retainedDataClearing, this, invalidate);
        connect(&owner, &QObject::destroyed, this, invalidate);
        connect(&channel, &QObject::destroyed, this, invalidate);
        connect(&owner, &Account::sessionChanged, this, &ComposerQuoteModel::retry);
        connect(&owner, &Account::stateChanged, this, [this] {
            if (_owner && _owner->posts().online() && !_pending && !post())
                retry();
        });
    }
    resolve();
}

bool ComposerQuoteModel::adoptResident()
{
    if (!_owner || !_channel)
        return false;
    const auto* body = _channel->postIdToPost.value(_postId, nullptr);
    if (!body || body->id != _postId || body->channel_id != _channel->id || body->isDeleted) {
        _lease.reset();
        return false;
    }
    if (_lease.get() != body)
        _lease = _owner->posts().leasePost(*body);
    return bool(_lease);
}

void ComposerQuoteModel::retry()
{
    ++_generation;
    _attempted = _pending = false;
    const auto* before = post();
    resolve();
    if (before != post())
        emit changed();
}

void ComposerQuoteModel::resolve()
{
    if (!_owner || !_channel || _postId.isEmpty())
        return;
    if (adoptResident() || _attempted)
        return;
    // The repository also supports disk-cache resolution without a session.
    // Avoid reissuing a failed request on every composer keystroke.
    _attempted = _pending = true;
    const auto generation = _generation;
    const auto id = _postId;
    const QPointer<ComposerQuoteModel> guard(this);
    _owner->posts().loadPost(id, [guard, generation, id](const PostRepository::PostResult& result) {
        if (!guard || guard->_generation != generation)
            return;
        guard->_pending = false;
        if (result.success && guard->_channel && result.postId == id
            && result.channelId == guard->_channel->id && guard->adoptResident())
            emit guard->changed();
    });
}

} // namespace Mattermost
