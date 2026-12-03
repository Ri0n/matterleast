// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileController.h"

#include <algorithm>
#include <QTimer>
#include <QUrl>

#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/DraftService.h"
#include "backend/PendingPostService.h"
#include "backend/Storage.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendTeam.h"

namespace Mattermost {

MobileController::MobileController(AccountManager& manager) : _manager(manager)
{
    if (!_manager.registerRetirementParticipant(*this))
        qFatal("Cannot register mobile session retirement participant");
    connect(&_manager, &AccountManager::sessionRetirementRequested, this,
        [this](Account* account, Backend* backend) {
            if (_account == account)
                closeChannel(false);
            const QPointer<Account> owner(account);
            const QPointer<Backend> session(backend);
            QTimer::singleShot(0, this, [this, owner, session] {
                if (owner && session)
                    _manager.finishSessionRetirement(owner.data(), session.data());
            });
        });
    const auto catalogChanged = [this](const QString& accountId) {
        if (_account && _account->id() == accountId)
            scheduleChannels();
    };
    connect(&_sidebar, &SidebarChannelSources::catalogReady, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::teamMembershipChanged, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::teamLeft, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::directConversationsChanged, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::sessionChanged, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::channelChanged, this,
        [this, catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::profileResolved, this,
        [this, catalogChanged](const QString& id, const QString&) {
            catalogChanged(id);
            if (accountId() == id)
                _timeline.contentChanged();
        });
    connect(&_sidebar, &SidebarChannelSources::channelLeft, this,
        [this, catalogChanged](const QString& id, const QString& channel) {
            if (accountId() == id && channelId() == channel)
                closeChannel(false);
            catalogChanged(id);
        });
    connect(&_manager, &AccountManager::layoutChanged, this, [this] {
        if (_account && !_account->record())
            bindAccount(nullptr);
    });
}

MobileController::~MobileController()
{
    closeChannel();
    delete _accountContext;
}

QAbstractItemModel* MobileController::accounts() const { return &_manager.listModel(); }
QString MobileController::accountId() const { return _account ? _account->id() : QString(); }
QString MobileController::channelId() const { return _channel ? _channel->id : QString(); }
QString MobileController::channelTitle() const
{
    if (!_channel || !_account)
        return {};
    if (_channel->type == BackendChannel::directChannel)
        return _account->storage()->getUserDisplayNameByUserId(_channel->name);
    return _channel->display_name.isEmpty() ? _channel->name : _channel->display_name;
}
QString MobileController::server() const
{
    return _account && _account->record() ? _account->record()->serverBaseUrl : QString();
}
QString MobileController::loginName() const
{
    return _account && _account->record() ? _account->record()->loginName : QString();
}

bool MobileController::canSend() const
{
    return _channel && _account && _account->backend()
        && _account->state() == AccountConnectionState::Connected
        && !_manager.isRetiring(_account->backend());
}

void MobileController::setStatus(const QString& status, bool busy)
{
    if (_status == status && _busy == busy)
        return;
    _status = status;
    _busy = busy;
    emit statusChanged();
}

void MobileController::login(const QString& address, const QString& user, const QString& password)
{
    if (_busy)
        return;
    if (_manager.invalidCatalog()) {
        setStatus(tr("Account configuration could not be loaded."));
        return;
    }
    BackendLoginData credentials;
    credentials.domain = address.trimmed();
    if (!credentials.domain.contains(QStringLiteral("://")))
        credentials.domain.prepend(QStringLiteral("https://"));
    credentials.username = user.trimmed();
    credentials.password = password;
    if (Account::validateCredentials(credentials) != Account::CredentialError::None) {
        setStatus(tr("Enter a valid server, username and password."));
        return;
    }
    Account* target = nullptr;
    if (_account && !_account->backend() && _account->record()
        && QUrl(server()) == QUrl(credentials.domain)
        && loginName() == credentials.username)
        target = _manager.beginAccountEdit(_account->id());
    if (!target)
        target = _manager.createAccount();
    if (!target)
        return;
    setStatus(tr("Signing in…"), true);
    const QPointer<MobileController> guard(this);
    const QPointer<Account> attempt(target);
    target->login(credentials, {}, [guard, attempt](bool ok, const QString& duplicate) {
        if (!guard || !attempt)
            return;
        auto& manager = guard->_manager;
        const QString selected = ok ? attempt->id() : duplicate;
        if (!ok)
            manager.discardUnconfiguredAccount(attempt.data());
        if (selected.isEmpty()) {
            guard->setStatus(tr("Sign-in failed. Check credentials, connection and server certificate."));
            return;
        }
        guard->setStatus({});
        guard->selectAccount(selected);
        emit guard->loginSucceeded();
    });
}

void MobileController::bindAccount(Account* account)
{
    if (_account == account)
        return;
    closeChannel();
    if (_account)
        _sidebar.detach(_account->id(), false);
    delete _accountContext;
    _accountContext = nullptr;
    _account = account;
    if (account) {
        _accountContext = new QObject(this);
        _sidebar.watchAccount(*account);
        connect(&account->drafts(), &DraftService::draftsChanged, _accountContext,
                [this] { emit draftChanged(); });
        connect(account, &Account::stateChanged, _accountContext, [this] {
            emit accountChanged();
            scheduleChannels();
        });
        connect(account, &Account::sessionChanged, _accountContext, [this](Backend* session) {
            if (session)
                _timeline.retryDemand();
            emit accountChanged();
            scheduleChannels();
        });
        connect(account, &Account::retainedDataClearing, _accountContext, [this] {
            closeChannel(false);
            _channels.clear();
            emit channelsChanged();
        });
        connect(account, &QObject::destroyed, _accountContext, [this] {
            closeChannel(false);
            _account.clear();
            _channels.clear();
            emit accountChanged();
            emit channelsChanged();
        });
    }
    refreshChannels();
    emit accountChanged();
}

void MobileController::selectAccount(const QString& id)
{
    if (!_manager.selectAccount(id))
        return;
    bindAccount(_manager.account(id));
    if (_account && !_account->backend())
        _manager.restoreAccount(id);
}

void MobileController::scheduleChannels()
{
    if (_channelsScheduled)
        return;
    _channelsScheduled = true;
    QTimer::singleShot(0, this, [this] {
        _channelsScheduled = false;
        refreshChannels();
    });
}

void MobileController::refreshChannels()
{
    QVariantList next;
    if (_account) {
        auto& storage = *_account->storage();
        for (auto& entry : storage.teams)
            _sidebar.observeTeam(_account->id(), entry.second);
        const auto& conversations = _account->conversations();
        for (auto* channel : storage.channels) {
            if (!channel || channel->delete_at || storage.channelMembershipUnconfirmed(channel->id))
                continue;
            _sidebar.observeChannel(_account->id(), *channel);
            QString name = channel->display_name;
            if (channel->type == BackendChannel::directChannel)
                name = storage.getUserDisplayNameByUserId(channel->name);
            if (name.isEmpty())
                name = channel->name;
            next.append(QVariantMap{
                {QStringLiteral("id"), channel->id},
                {QStringLiteral("name"), name},
                {QStringLiteral("team"), channel->team ? channel->team->display_name : tr("Direct messages")},
                {QStringLiteral("unread"), conversations.isChannelUnread(*channel)}
            });
        }
        std::sort(next.begin(), next.end(), [](const QVariant& a, const QVariant& b) {
            const auto left = a.toMap();
            const auto right = b.toMap();
            const int team = QString::localeAwareCompare(left.value("team").toString(), right.value("team").toString());
            if (team != 0)
                return team < 0;
            const int name = QString::localeAwareCompare(left.value("name").toString(), right.value("name").toString());
            return name == 0 ? left.value("id").toString() < right.value("id").toString() : name < 0;
        });
    }
    if (next != _channels) {
        _channels = std::move(next);
        emit channelsChanged();
    }
}

void MobileController::openChannel(const QString& id)
{
    if (!_account || id.isEmpty())
        return;
    auto* channel = _account->storage()->getChannelById(id);
    if (!channel || channel->delete_at || _account->storage()->channelMembershipUnconfirmed(id))
        return;
    if (_channel == channel)
        return;
    closeChannel();
    _channel = channel;
    _channelContext = new QObject(this);
    connect(channel, &BackendChannel::onLeave, _channelContext, [this] { closeChannel(false); });
    connect(channel, &QObject::destroyed, _channelContext, [this] { closeChannel(false); });
    connect(channel, &BackendChannel::onUpdated, _channelContext, [this] { emit channelChanged(); });
    connect(channel, &BackendChannel::onPostEdited, _channelContext, [this] { _timeline.contentChanged(); });
    connect(channel, &BackendChannel::onPostDeleted, _channelContext, [this] { _timeline.contentChanged(); });
    _timeline.setSource(_account->createPostSource(*channel, {}, _timeline), &_account->posts());
    setStatus({});
    emit channelChanged();
    emit draftChanged();
    emit accountChanged();
}

void MobileController::closeChannel(bool flush)
{
    if (flush && _account && _channel)
        _account->drafts().flushDraft(_channel->id, {});
    _timeline.setSource(nullptr);
    _channel.clear();
    delete _channelContext;
    _channelContext = nullptr;
    emit channelChanged();
    emit draftChanged();
    emit accountChanged();
}

void MobileController::back()
{
    setStatus({});
    if (_channelContext)
        closeChannel();
    else
        bindAccount(nullptr);
}

QString MobileController::draft() const
{
    DraftEntry entry;
    if (_account && _channel && _account->drafts().findDraft(_channel->id, {}, entry))
        return entry.message;
    return {};
}

bool MobileController::draftSupported() const
{
    DraftEntry entry;
    return !_account || !_channel || !_account->drafts().findDraft(_channel->id, {}, entry)
        || (entry.attachmentPaths.isEmpty() && entry.replyToPostId.isEmpty());
}

void MobileController::saveDraft(const QString& message)
{
    if (_account && _channel && draftSupported())
        _account->drafts().updateDraft(_channel->id, {}, message, {});
}

bool MobileController::send(const QString& message)
{
    if (!canSend() || message.trimmed().isEmpty() || !draftSupported())
        return false;
    auto& outbox = _account->outbox();
    if (outbox.enqueueMessage(*_channel, message, {}, {}, {}, outbox.newPendingPostId()).isEmpty()) {
        setStatus(tr("Message could not be queued. Draft retained."));
        return false;
    }
    _account->drafts().removeDraft(_channel->id, {});
    _timeline.jumpToEnd();
    setStatus({});
    return true;
}

void MobileController::retryPost(const QString& key)
{
    if (_account && _channel && canSend()) {
        const auto* post = _account->outbox().pendingPost(key);
        if (post && post->channelId == _channel->id && post->rootId.isEmpty())
            _account->outbox().retry(key);
    }
}

} // namespace Mattermost
