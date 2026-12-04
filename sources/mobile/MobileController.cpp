// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileController.h"

#include "channel-tree/SidebarItem.h"
#include "channel-tree/FollowingNavigation.h"
#include "channel-tree/SidebarManualOrder.h"
#include <QTimer>
#include <QUrl>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QUuid>
#include <QScopedValueRollback>
#include <QDateTime>
#include <QSet>
#include <algorithm>

#include "backend/AccountManager.h"
#include "backend/AttachmentService.h"
#include "backend/CustomEmojiService.h"
#include "reactions/ReactionUsageTracker.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/ThreadFollowService.h"
#include "backend/PostRepository.h"
#include "backend/PostCreateService.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "chat-area/outgoing-post/ComposerMarkdown.h"
#include "chat-area/outgoing-post/VoiceMessageRecorder.h"
#include "chat-area/outgoing-post/VoiceRecordingPolicy.h"
#include <QPermissions>
#include "chat-area/outgoing-post/MentionAutocomplete.h"
#include "widgets/TextCompletionRange.h"
#include "chat-area/post/PostPermalinkService.h"
#include "chat-area/post/PostForwardPolicy.h"
#include "chat-area/post/PostStructuredProjection.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendPoll.h"
#include "backend/types/UserCustomStatus.h"
#include "backend/types/BackendNewPollData.h"
#include "chat-area/ChannelPostSource.h"
#include "navigation/ViewNavigationSession.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ConversationReference.h"
#include <QGuiApplication>
#include <QClipboard>
#include "backend/DraftService.h"
#include "backend/PendingPostService.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/CustomStatusPresets.h"
#include "backend/ServerUiService.h"
#include "backend/ServerDialogSubmission.h"
#include <QJsonDocument>
#include "graphics/AvatarService.h"
#include "graphics/AvatarImage.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendTeam.h"

namespace Mattermost {
namespace {
bool isInlineImagePath(const QString& path)
{
    return QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension)
        .name().startsWith(QLatin1String("image/"));
}

QVariantMap quickEmojiPresentation(const Emoji& emoji)
{
    const auto path = EmojiRegistry::presentationImagePath(emoji);
    QUrl image;
    if (!path.isEmpty())
        image = path.startsWith(QLatin1String(":/")) ? QUrl(QStringLiteral("qrc") + path)
            : path.startsWith(QLatin1String("qrc:/")) ? QUrl(path) : QUrl::fromLocalFile(path);
    return {{QStringLiteral("name"), emoji.name},
            {QStringLiteral("glyph"), path.isEmpty() ? emoji.unicodeString : QString()},
            {QStringLiteral("image"), image},
            {QStringLiteral("raster"), path.isEmpty() && !emoji.unicodeString.isEmpty()
                ? QUrl(QStringLiteral("image://reaction-glyphs/")
                    + QString::fromLatin1(emoji.unicodeString.toUtf8().toHex())) : QUrl()}};
}
}

MobileController::MobileController(AccountManager& manager)
    : _manager(manager)
    , _queueSources(nullptr, _queueModel, [this] { scheduleQueueRefresh(); },
        [this](const QString&, const BackendUser&) { ++_avatarRevision; emit avatarsChanged(); })
{
    _voice = new VoiceMessageRecorder(this);
    connect(_voice, &VoiceMessageRecorder::elapsedChanged, this, [this](qint64 elapsed) {
        _voiceElapsed = elapsed;
        emit voiceChanged();
    });
    connect(_voice, &VoiceMessageRecorder::completed, this, [this](const QString& path, const QString& error) {
        const auto context = _voiceContext;
        _voiceContext.clear();
        _voiceElapsed = 0;
        emit voiceChanged();
        if (context.isEmpty() || !_channel || context != composerContext()) {
            AttachmentUploadService::removeManagedLocalFile(path);
            return;
        }
        if (!error.isEmpty()) {
            setStatus(error);
            return;
        }
        if (path.isEmpty())
            return;
        auto entry = currentDraft();
        entry.attachmentPaths.append(path);
        updateComposerDraft(entry);
        if (!currentDraft().attachmentPaths.contains(path)) {
            AttachmentUploadService::removeManagedLocalFile(path);
            setStatus(tr("Could not retain the recording."));
            return;
        }
        // Same behavior as desktop: finalize first, hand off to the outbox
        // only after the durable draft owns the file. A failed enqueue leaves
        // the recording in the composer so it can be retried.
        if (canSend())
            send(currentDraft().message, context);
    });
    _applicationActive = QGuiApplication::applicationState() == Qt::ApplicationActive;
    _notificationTimer.setSingleShot(true);
    _notificationTimer.setInterval(6000);
    connect(&_notificationTimer, &QTimer::timeout, this, &MobileController::clearNotification);
    _conversationNoticeTimer.setSingleShot(true);
    _conversationNoticeTimer.setInterval(6000);
    connect(&_conversationNoticeTimer, &QTimer::timeout, this, &MobileController::clearConversationNotice);
    const auto openDiscovered = [this](const QString& account, const QString& channel) {
        // Copy signal arguments before clearing the picker, which owns their
        // originating account/source projection.
        const QString ownerId = account, channelId = channel;
        _directory.clear();
        _userPicker.clear();
        if (bindVisibleAccount(ownerId)) openChannel(channelId);
    };
    connect(&_directory, &MobileDirectoryModel::channelSelected, this, openDiscovered);
    connect(&_userPicker, &MobileUserPicker::channelSelected, this, openDiscovered);
    _readCheckpointTimer.setSingleShot(true);
    _readCheckpointTimer.setInterval(1000);
    connect(&_readCheckpointTimer, &QTimer::timeout, this, &MobileController::flushReadCheckpoint);
    if (!_manager.registerRetirementParticipant(*this))
        qFatal("Cannot register mobile session retirement participant");
    connect(&_manager, &AccountManager::sessionRetirementRequested, this,
        [this](Account* account, Backend* backend) {
            if (backend) clearSessionNotification(*backend);
            if (_account == account) {
                cancelVoice();
                resetReadCheckpoint();
                if (!_manager.retainsAccountData(*account))
                    closeChannel(false);
                else {
                    // Account-owned sources retain their cache and geometry.
                    // No transport-dependent view is kept across retirement.
                    saveViewportBookmark();
                    emit accountChanged();
                }
            }
            const QPointer<Account> owner(account);
            const QPointer<Backend> session(backend);
            QTimer::singleShot(0, this, [this, owner, session] {
                if (owner && session)
                    _manager.finishSessionRetirement(owner.data(), session.data());
            });
        });
    _sidebarProxy.setSourceModel(&_sidebarModel);
    _sidebarProxy.setFilterRole(SidebarItem::ConversationSearchExcludedRole);
    _sidebarProxy.setFilterRegularExpression(QStringLiteral("^(false|0)?$"));
    _sidebar.bindActivity(_sidebarModel);
    const auto catalogChanged = [this](const QString& accountId) {
        if (_visibleAccountIds.contains(accountId))
            scheduleChannels();
    };
    connect(&_sidebar, &SidebarChannelSources::accountRemoved, this, [this] { scheduleChannels(); });
    connect(&_sidebar, &SidebarChannelSources::catalogReady, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::categoriesChanged, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::teamMembershipChanged, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::teamLeft, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::directConversationsChanged, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::channelActivityChanged, this,
        [this, catalogChanged](const QString& id, const QString&) {
            catalogChanged(id);
            scheduleQueueRefresh();
        });
    connect(&_sidebar, &SidebarChannelSources::channelActivityReset, this,
        [this, catalogChanged](const QString& id) {
            catalogChanged(id);
            scheduleQueueRefresh();
        });
    connect(&_sidebar, &SidebarChannelSources::sessionChanged, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::channelChanged, this,
        [this, catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::userAvatarChanged, this,
        [this](const QString& id, const QString&) {
            if (_visibleAccountIds.contains(id)) {
                ++_avatarRevision;
                emit avatarsChanged();
                if (accountId() == id)
                    _timeline.contentChanged();
            }
        });
    connect(&_sidebar, &SidebarChannelSources::profileResolved, this,
        [this, catalogChanged](const QString& id, const QString&) {
            catalogChanged(id);
            if (_visibleAccountIds.contains(id)) {
                ++_avatarRevision;
                emit avatarsChanged();
                if (accountId() == id)
                    _timeline.contentChanged();
            }
        });
    connect(&_sidebar, &SidebarChannelSources::channelLeft, this,
        [this, catalogChanged](const QString& id, const QString& channel) {
            if (accountId() == id && channelId() == channel)
                closeChannel(false);
            catalogChanged(id);
        });
    // The catalog can gain its first account during login or migration,
    // independently of an explicit layout edit.
    connect(&_manager.listModel(), &QAbstractItemModel::rowsInserted, this, &MobileController::accountsChanged);
    connect(&_manager.listModel(), &QAbstractItemModel::rowsRemoved, this, &MobileController::accountsChanged);
    connect(&_manager.listModel(), &QAbstractItemModel::modelReset, this, &MobileController::accountsChanged);
    connect(&_manager, &AccountManager::activeViewChanged, &_userGroups, &MobileUserGroups::clear);
    connect(&_manager, &AccountManager::layoutChanged, this, &MobileController::accountsChanged);
    connect(&_manager, &AccountManager::layoutChanged, this, &MobileController::historyChanged);
    connect(this, &MobileController::accountChanged, this, &MobileController::historyChanged);
    connect(this, &MobileController::draftChanged, this, &MobileController::historyChanged);
    connect(&_manager, &AccountManager::layoutChanged, this, [this] {
        if (_account && !_account->record())
            bindAccount(nullptr);
        else if (_account)
            scheduleChannels();
    });
}

MobileController::~MobileController()
{
    closeChannel();
    closeCollection();
    _queueSources.setAccounts({});
    delete _accountContext;
}

QAbstractItemModel* MobileController::workspace() const { return _manager.workspaceTreeModel(); }

void MobileController::restoreWorkspaceSelection()
{
    // ApplicationStartup owns connection restoration. Binding the view must
    // not issue a second explicit restore or override the saved active view.
    bindAccount(_manager.account(_manager.selectedAccountId()));
    recordHistoryLocation();
}

void MobileController::openWorkspace(const QString& viewId, const QString& accountId)
{
    saveHistoryLocation();
    if (_channel && _channelViewId != viewId)
        closeChannel();
    if (!_manager.activateView(viewId))
        return;
    if (!accountId.isEmpty() && !_manager.selectAccount(accountId))
        return;
    restoreWorkspaceSelection();
}

void MobileController::toggleServerConnection(const QString& viewId, const QString& accountId)
{
    const auto* account = _manager.account(accountId);
    if (!account)
        return;
    if (account->state() == AccountConnectionState::Connected) {
        _manager.disconnectAccount(accountId);
    } else if (account->state() == AccountConnectionState::Disconnected
               || account->state() == AccountConnectionState::Unavailable) {
        if (_manager.activateView(viewId))
            _manager.restoreAccount(accountId);
    }
}

QVariantMap MobileController::serverDetails(const QString& accountId) const
{
    const auto* record = _manager.layout().account(accountId);
    if (!record)
        return {};
    return {{QStringLiteral("alias"), record->name},
            {QStringLiteral("server"), record->serverBaseUrl},
            {QStringLiteral("login"), record->loginName}};
}

void MobileController::saveServerAlias(const QString& accountId, const QString& alias)
{
    if (_manager.layout().account(accountId) && !alias.trimmed().isEmpty())
        _manager.saveAccountAlias(accountId, alias.trimmed());
}
bool MobileController::hasAccounts() const { return !_manager.empty(); }
QString MobileController::accountId() const { return _account ? _account->id() : QString(); }
QString MobileController::channelId() const { return _channel ? _channel->id : QString(); }
QString MobileController::channelTitle() const
{
    if (!_channel || !_account)
        return {};
    const QString title = _channel->type == BackendChannel::directChannel
        ? _account->storage()->getUserDisplayNameByUserId(_channel->name)
        : (_channel->display_name.isEmpty() ? _channel->name : _channel->display_name);
    return _rootId.isEmpty() ? title : tr("Thread · %1").arg(title);
}
QString MobileController::channelProfileId() const
{
    return _channel && _rootId.isEmpty() && _channel->type == BackendChannel::directChannel
        ? _channel->name : QString();
}

bool MobileController::channelMuted() const
{
    return _account && _channel && _account->conversations().isChannelMuted(*_channel);
}

bool MobileController::canCopyChannelReference() const
{
    return _account && _channel && _account->backend()
        && !ConversationReference::copyText(*_account->backend(), *_channel).isEmpty();
}

QString MobileController::favoriteTeamContext() const
{
    if (!_account || !_channel) return {};
    const auto team = _channel->team ? _channel->team->id : _composerTeamContext;
    const auto* state = _account->conversations().teamState(team);
    return state && state->categoryByType(QStringLiteral("favorites")) ? team : QString();
}

QVariantMap MobileController::channelDetails() const
{
    if (!_channel || !_account) return {};
    const auto team = favoriteTeamContext();
    const bool teamChannel = _channel->team && (_channel->type == BackendChannel::publicChannel
        || _channel->type == BackendChannel::privateChannel);
    return {{"context", postActionContext()}, {"title", channelTitle()},
        {"topic", _channel->header}, {"purpose", _channel->purpose},
        {"canEdit", canSend() && _rootId.isEmpty()}, {"canLeave", canSend() && teamChannel && _rootId.isEmpty()},
        {"canFavorite", canSend() && !team.isEmpty() && _rootId.isEmpty()},
        {"canConvert", canSend() && _rootId.isEmpty() && _channel->type == BackendChannel::groupChannel},
        {"favorite", !team.isEmpty() && _account->conversations().isChannelFavorite(*_channel, team)}};
}

void MobileController::saveChannelTopic(const QString& context, const QString& request, const QString& topic)
{
    if (context != postActionContext() || !canSend() || !_rootId.isEmpty()) {
        emit channelActionFinished(context, request, false, tr("Conversation is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    session->editChannelHeader(*_channel, topic, [guard, session, context, request](bool success, const QString& error) {
        if (guard && session && guard->_account && guard->_account->backend() == session.data()
            && guard->postActionContext() == context)
            emit guard->channelActionFinished(context, request, success, error);
    });
}

void MobileController::setChannelFavorite(const QString& context, const QString& request, bool favorite)
{
    const auto team = favoriteTeamContext();
    if (context != postActionContext() || !canSend() || !_rootId.isEmpty() || team.isEmpty()) {
        emit channelActionFinished(context, request, false, tr("Favorites are unavailable in this team."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    _account->conversations().setChannelFavorite(team, channelId(), favorite,
        [guard, session, context, request](bool success) {
            if (guard && session && guard->_account && guard->_account->backend() == session.data()
                && guard->postActionContext() == context)
                emit guard->channelActionFinished(context, request, success, success ? QString() : guard->tr("Could not update Favorites."));
        });
}

void MobileController::requestConversionTeams(const QString& context, const QString& request)
{
    if (!canSend() || context != postActionContext() || !_rootId.isEmpty()
        || _channel->type != BackendChannel::groupChannel) {
        emit conversionTeamsReceived(context, request, {}, tr("Group conversation is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    session->retrieveGroupConversionTeams(channelId(),
        [guard, session, context, request](const QJsonArray& teams, const QString& error) {
            if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
                || guard->postActionContext() != context)
                return;
            QVariantList rows;
            for (const auto& value : teams) {
                const auto team = value.toObject();
                const auto id = team.value("id").toString();
                if (guard->_account->storage()->getTeamById(id))
                    rows.append(QVariantMap{{"id", id}, {"label", team.value("display_name").toString()}});
            }
            emit guard->conversionTeamsReceived(context, request, rows, error);
        });
}

void MobileController::convertCurrentGroup(const QString& context, const QString& request,
    const QString& team, const QString& name, const QString& display)
{
    if (!canSend() || context != postActionContext() || !_rootId.isEmpty()
        || _channel->type != BackendChannel::groupChannel) {
        emit channelActionFinished(context, request, false, tr("Group conversation is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    session->convertGroupMessageToChannel(channelId(), team, name, display,
        [guard, session, context, request](bool success, const QString& error) {
            if (guard && session && guard->_account && guard->_account->backend() == session.data()
                && guard->postActionContext() == context)
                emit guard->channelActionFinished(context, request, success, error);
        });
}

void MobileController::leaveCurrentChannel(const QString& context, const QString& request)
{
    if (context != postActionContext() || !canSend() || !_rootId.isEmpty()
        || !_channel->team || (_channel->type != BackendChannel::publicChannel
                                && _channel->type != BackendChannel::privateChannel)) {
        emit channelActionFinished(context, request, false, tr("Conversation is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    session->leaveChannel(*_channel, [guard, session, context, request](bool success, const QString& error) {
        if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
            || guard->postActionContext() != context) return;
        emit guard->channelActionFinished(context, request, success, error);
        if (success && guard->postActionContext() == context) {
            // Close the current presentation after the confirmed response;
            // the common WebSocket/catalog reconciliation owns membership.
            guard->closeChannel();
        }
    });
}

void MobileController::toggleChannelMuted()
{
    if (canSend())
        _account->conversations().setChannelMuted(*_channel, !channelMuted());
}

bool MobileController::canToggleThreadFollowing() const
{
    return canSend() && !_rootId.isEmpty() && _threadFollowKnown && !_threadFollowBusy
        && _threadFollowSession && _threadFollowSession == _account->backend();
}

void MobileController::resetThreadFollow()
{
    ++_threadFollowGeneration;
    disconnect(_threadFollowConnection);
    _threadFollowConnection = {};
    _threadFollowSession.clear();
    _threadFollowTeam.clear();
    _threadFollowKnown = false;
    _threadFollowBusy = false;
    _threadFollowing = false;
    emit threadFollowChanged();
}

void MobileController::bindThreadFollow()
{
    if (!canSend() || _rootId.isEmpty() || !_channelContext) {
        if (_threadFollowSession || _threadFollowKnown || _threadFollowBusy)
            resetThreadFollow();
        return;
    }
    auto* session = _account->backend();
    QString team = _channel->team ? _channel->team->id : _composerTeamContext;
    if (!_channel->team) {
        const auto* entry = _account->following().findEntry(channelId(), _rootId);
        if (entry && !entry->teamId.isEmpty())
            team = entry->teamId;
    }
    if (team.isEmpty() || !_account->storage()->getTeamById(team)) {
        resetThreadFollow();
        return;
    }
    if (_threadFollowSession == session && _threadFollowTeam == team)
        return;
    resetThreadFollow();
    _threadFollowSession = session;
    _threadFollowTeam = team;
    _threadFollowBusy = true;
    const auto root = _rootId;
    const auto generation = ++_threadFollowGeneration;
    auto& service = ThreadFollowService::instance(*session);
    _threadFollowConnection = connect(&service, &ThreadFollowService::followingChanged, _channelContext,
        [this, team, root](const QString& changedTeam, const QString& changedRoot, bool following) {
            if (changedTeam != team || changedRoot != root)
                return;
            if (!_threadFollowKnown) {
                // An authoritative event supersedes the initial query.
                ++_threadFollowGeneration;
                _threadFollowBusy = false;
            }
            _threadFollowKnown = true;
            _threadFollowing = following;
            emit threadFollowChanged();
        });
    const QPointer<MobileController> guard(this);
    service.queryFollowing(team, root, [guard, generation](bool following) {
        if (!guard || guard->_threadFollowGeneration != generation)
            return;
        guard->_threadFollowKnown = true;
        guard->_threadFollowing = following;
        guard->_threadFollowBusy = false;
        emit guard->threadFollowChanged();
    });
    emit threadFollowChanged();
}

void MobileController::toggleThreadFollowing()
{
    if (!canToggleThreadFollowing())
        return;
    _threadFollowBusy = true;
    const auto generation = ++_threadFollowGeneration;
    const bool desired = !_threadFollowing;
    const QPointer<MobileController> guard(this);
    emit threadFollowChanged();
    ThreadFollowService::instance(*_threadFollowSession).setFollowing(_threadFollowTeam, _rootId, desired,
        [guard, generation, desired](bool success) {
            if (!guard || guard->_threadFollowGeneration != generation)
                return;
            guard->_threadFollowBusy = false;
            if (success)
                guard->_threadFollowing = desired;
            else
                guard->setStatus(guard->tr("Could not change thread subscription."));
            emit guard->threadFollowChanged();
        });
}

void MobileController::copyChannelReference()
{
    if (canCopyChannelReference())
        QGuiApplication::clipboard()->setText(
            ConversationReference::copyText(*_account->backend(), *_channel));
}

void MobileController::refreshUnreadEdge()
{
    if (!_account || !_channel)
        return;
    const auto* entry = _account->following().findEntry(_channel->id, _rootId);
    const quint64 count = _rootId.isEmpty()
        ? _account->conversations().channelUnreadMessageCount(*_channel, true)
        : quint64(entry ? qMax(0, entry->unreadReplies) : 0);
    _timeline.setUnreadState(count, entry ? entry->firstUnreadPostId : QString());
}

QString MobileController::server() const
{
    return _account && _account->record() ? _account->record()->serverBaseUrl : QString();
}
QString MobileController::loginName() const
{
    return _account && _account->record() ? _account->record()->loginName : QString();
}

QString MobileController::ownProfileId() const
{
    const auto* self = _account ? _account->storage()->loginUser : nullptr;
    return self ? self->id : QString();
}

QVariantMap MobileController::userProfile(const QString& account, const QString& user, quint64 revision) const
{
    Q_UNUSED(revision);
    if (!_account || accountId() != account || user.isEmpty())
        return {};
    auto* profile = _account->storage()->getUserById(user);
    if (!profile)
        return {};
    const auto& custom = profile->props.customStatus;
    return {{QStringLiteral("id"), profile->id},
        {QStringLiteral("name"), profile->getDisplayName()},
        {QStringLiteral("username"), profile->username},
        {QStringLiteral("nickname"), profile->nickname},
        {QStringLiteral("position"), profile->position},
        {QStringLiteral("email"), profile->email},
        {QStringLiteral("presence"), profile->status},
        {QStringLiteral("emoji"), UserCustomStatus::name(*profile)},
        {QStringLiteral("statusText"), UserCustomStatus::text(*profile)},
        {QStringLiteral("duration"), UserCustomStatus::isExpired(*profile) ? QString() : custom.duration},
        {QStringLiteral("expiry"), UserCustomStatus::isExpired(*profile) ? QString() : custom.expiresAt},
        {QStringLiteral("own"), _account->storage()->loginUser == profile},
        {QStringLiteral("canOpenConversation"), !profile->delete_at
            && (_account->storage()->getDirectChannelByUserId(user) || _account->backend())},
        {QStringLiteral("online"), _account->backend()
            && _account->state() == AccountConnectionState::Connected
            && !_manager.isRetiring(_account->backend())}};
}

void MobileController::closeUserProfile()
{
    delete _profileContext.data();
    _profileContext = nullptr;
    _profileConversationRequest.clear();
}

void MobileController::requestUserProfile(const QString& account, const QString& user)
{
    closeUserProfile();
    if (!_account || accountId() != account || user.isEmpty())
        return;
    _profileContext = new QObject(this);
    const QPointer<QObject> context(_profileContext);
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> transport(_account->backend());
    const auto refresh = [guard, context] {
        if (guard && context) {
            ++guard->_profileRevision;
            emit guard->profilesChanged();
        }
    };
    const auto observe = [guard, owner, context, user, refresh](const BackendUser* profile) {
        if (!profile || !guard || !owner || !context || guard->_account != owner
            || owner->storage()->getUserById(user) != profile)
            return;
        connect(profile, &BackendUser::onStatusChanged, context.data(), refresh);
        connect(profile, &BackendUser::onCustomStatusChanged, context.data(), refresh);
        connect(profile, &QObject::destroyed, context.data(), refresh, Qt::QueuedConnection);
        refresh();
    };
    if (auto* stored = owner->storage()->getUserById(user))
        observe(stored);
    if (!transport || _manager.isRetiring(transport.data()))
        return;
    auto& service = UserProfileService::instance(*transport);
    connect(&service, &UserProfileService::profileResolved, context.data(),
        [user, refresh](const QString& id) { if (id == user) refresh(); });
    const bool cached = owner->storage()->getUserById(user) != nullptr;
    service.ensureUser(user, [guard, owner, transport, context, user, cached, observe](const BackendUser* profile) {
        if (!profile || !guard || !owner || !transport || !context || guard->_account != owner
            || owner->backend() != transport.data())
            return;
        if (!cached)
            observe(profile);
        UserProfileService::instance(*transport).ensureStatuses({user});
    });
}

void MobileController::setProfileAvailability(const QString& account, const QString& user,
    const QString& request, const QString& availability)
{
    if (!_account || accountId() != account || user.isEmpty() || user != ownProfileId()
        || !_account->backend() || _account->state() != AccountConnectionState::Connected
        || _manager.isRetiring(_account->backend())) {
        emit profileActionFinished(account, user, request, false, tr("Profile is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> session(_account->backend());
    session->setOwnAvailability(availability,
        [guard, owner, session, account, user, request](bool success, const QString& error) {
            if (guard && owner && session && guard->_account == owner
                && owner->backend() == session.data() && guard->ownProfileId() == user)
                emit guard->profileActionFinished(account, user, request, success, error);
        });
}

void MobileController::setProfileCustomStatus(const QString& account, const QString& user,
    const QString& request, const QString& emoji, const QString& text,
    const QString& duration, const QString& expiry)
{
    if (!_account || accountId() != account || user.isEmpty() || user != ownProfileId()
        || !_account->backend() || _account->state() != AccountConnectionState::Connected
        || _manager.isRetiring(_account->backend())) {
        emit profileActionFinished(account, user, request, false, tr("Profile is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> session(_account->backend());
    const auto completed = [guard, owner, session, account, user, request](bool success, const QString& error) {
        if (guard && owner && session && guard->_account == owner
            && owner->backend() == session.data() && guard->ownProfileId() == user)
            emit guard->profileActionFinished(account, user, request, success, error);
    };
    if (emoji.trimmed().isEmpty() && text.trimmed().isEmpty()) {
        session->clearOwnCustomStatus(completed);
    } else {
        if (duration == QLatin1String("date_and_time")) {
            const auto date = QDateTime::fromString(expiry, Qt::ISODate);
            if (!date.isValid() || date <= QDateTime::currentDateTimeUtc()) {
                completed(false, tr("Choose a future date and time."));
                return;
            }
        }
        session->setOwnCustomStatus(emoji, text, duration, expiry, completed);
    }
}

void MobileController::requestRecentStatuses(const QString& account, const QString& user, const QString& request)
{
    if (!_account || accountId() != account || user.isEmpty() || user != ownProfileId()
        || !_account->backend() || _manager.isRetiring(_account->backend()))
        return;
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> session(_account->backend());
    session->retrieveRecentCustomStatuses([guard, owner, session, account, user, request](
        QVector<BackendUserCustomStatus> statuses) {
        if (!guard || !owner || !session || guard->_account != owner
            || owner->backend() != session.data() || guard->ownProfileId() != user)
            return;
        QVariantList rows;
        for (const auto& status : statuses)
            rows.append(QVariantMap{{"emoji", status.emoji}, {"text", status.text},
                                    {"duration", status.duration}, {"expiry", status.expiresAt}});
        emit guard->recentStatusesReceived(account, user, request, rows);
    });
}

void MobileController::removeRecentStatus(const QString& account, const QString& user,
    const QString& request, const QVariantMap& row)
{
    if (!_account || accountId() != account || user.isEmpty() || user != ownProfileId()
        || !_account->backend() || _account->state() != AccountConnectionState::Connected
        || _manager.isRetiring(_account->backend())) {
        emit profileActionFinished(account, user, request, false, tr("Profile is no longer available."));
        return;
    }
    BackendUserCustomStatus status;
    status.emoji = row.value("emoji").toString();
    status.text = row.value("text").toString();
    status.duration = row.value("duration").toString();
    status.expiresAt = row.value("expiry").toString();
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> session(_account->backend());
    session->removeRecentCustomStatus(status, [guard, owner, session, account, user, request](bool success, const QString& error) {
        if (guard && owner && session && guard->_account == owner
            && owner->backend() == session.data() && guard->ownProfileId() == user)
            emit guard->profileActionFinished(account, user, request, success, error);
    });
}

QVariantList MobileController::customStatusSuggestions(const QVariantList& recent) const
{
    QVector<BackendUserCustomStatus> statuses;
    for (const auto& item : recent) {
        BackendUserCustomStatus status;
        status.text = item.toMap().value("text").toString();
        statuses.append(status);
    }
    QVariantList result;
    for (const auto& preset : customStatusPresets()) {
        const auto& status = preset.status;
        if (!isRecentCustomStatusPreset(status, statuses))
            result.append(QVariantMap{{"emoji", status.emoji}, {"text", status.text}, {"duration", status.duration}});
    }
    return result;
}

QString MobileController::profileExpiry(const QString& localDateTime) const
{
    const auto parsed = QDateTime::fromString(localDateTime, QStringLiteral("yyyy-MM-dd HH:mm"));
    if (!parsed.isValid() || parsed.toString(QStringLiteral("yyyy-MM-dd HH:mm")) != localDateTime
        || parsed <= QDateTime::currentDateTime())
        return {};
    return parsed.toUTC().toString(Qt::ISODateWithMs);
}

void MobileController::cancelProfileConversation(const QString& request)
{
    if (_profileConversationRequest == request)
        _profileConversationRequest.clear();
}

void MobileController::openProfileConversation(const QString& account, const QString& user, const QString& request)
{
    if (!_account || accountId() != account || user.isEmpty() || request.isEmpty()) {
        emit profileActionFinished(account, user, request, false, tr("Profile is no longer available."));
        return;
    }
    if (auto* channel = _account->storage()->getDirectChannelByUserId(user)) {
        if (!channel->delete_at && !_account->storage()->channelMembershipUnconfirmed(channel->id)) {
            const auto id = channel->id;
            emit profileActionFinished(account, user, request, true, {});
            openChannel(id);
            return;
        }
    }
    auto* profile = _account->storage()->getUserById(user);
    auto* backend = _account->backend();
    if (!profile || profile->delete_at || !backend || _account->state() != AccountConnectionState::Connected
        || _manager.isRetiring(backend)) {
        emit profileActionFinished(account, user, request, false, tr("Conversation is not available offline."));
        return;
    }
    _profileConversationRequest = request;
    const auto generation = _navigationGeneration;
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> session(backend);
    backend->createDirectChannelDetailed(*profile,
        [guard, owner, session, generation, account, user, request](BackendChannel* channel, const QString& error) {
            if (!guard || !owner || !session || guard->_account != owner || owner->backend() != session.data()
                || guard->_navigationGeneration != generation || guard->_profileConversationRequest != request)
                return;
            guard->_profileConversationRequest.clear();
            if (!channel) {
                emit guard->profileActionFinished(account, user, request, false,
                    error.isEmpty() ? guard->tr("Could not open conversation.") : error);
                return;
            }
            const auto id = channel->id;
            emit guard->profileActionFinished(account, user, request, true, {});
            guard->openChannel(id);
        });
}

QObject* MobileController::attachmentService() const
{
    return _account ? &_account->attachments() : nullptr;
}

QUrl MobileController::avatarSource(const QString& userId, const QString& digest, quint64 revision)
{
    Q_UNUSED(digest);
    return accountAvatarSource(accountId(), userId, revision);
}

QUrl MobileController::accountAvatarSource(const QString& account, const QString& userId, quint64 revision)
{
    Q_UNUSED(revision);
    auto* owner = _sidebar.account(account);
    if (!owner || userId.isEmpty())
        return {};
    auto* user = owner->storage()->getUserById(userId);
    if (!user) {
        if (auto* backend = owner->backend())
            UserProfileService::instance(*backend).ensureUser(userId);
        return {};
    }
    _sidebar.observeUser(account, *user);
    AvatarService::forAccount(*owner)->ensureAvatar(*user);
    if (avatarPixmap(user->avatar).isNull())
        return {};
    return QUrl(QStringLiteral("image://avatars/") + account + QLatin1Char('/')
        + user->id + QLatin1Char('/') + user->avatar.contentDigest());
}

bool MobileController::canSend() const
{
    return _channel && _account && _account->backend()
        && _account->state() == AccountConnectionState::Connected
        && !_manager.isRetiring(_account->backend());
}

bool MobileController::notificationDestinationVisible(const Backend& session, const QString& channel,
                                                        const QString& root) const
{
    return _applicationActive && _notificationViewVisible && _account && _channel
        && _account->backend() == &session && channelId() == channel && _rootId == root;
}

void MobileController::receiveNotification(const QString& title, const QString& body,
                                           const NotificationTarget& target)
{
    // This is a foreground presentation adapter. Android background/push
    // delivery is a separate capability, not an always-running socket.
    if (!_applicationActive || !target.callId.isEmpty()) return;
    QString accountLabel;
    if (target.isValid()) {
        const auto* session = qobject_cast<Backend*>(target.accountSession.data());
        const auto* owner = _manager.accountForBackend(session);
        if (!owner || owner->backend() != session || _manager.isRetiring(session)) return;
        if (owner->record()) accountLabel = owner->record()->name;
    } else if (target.accountSession || !target.postId.isEmpty() || !target.channelId.isEmpty()) {
        return;
    }
    _notificationTarget = target;
    _notification = {{"token", QString::number(++_notificationSerial)}, {"title", title.left(240)},
        {"body", QuotedReplyFormat::compactText(QuotedReplyFormat::stripFallback(body), false)},
        {"account", accountLabel}, {"actionable", target.isValid()}};
    _notificationTimer.start();
    emit notificationChanged();
}

void MobileController::clearNotification()
{
    _notificationTimer.stop();
    _notificationTarget = {};
    if (_notification.isEmpty()) return;
    _notification.clear();
    emit notificationChanged();
}

void MobileController::clearSessionNotification(const QObject& session)
{
    if (_notificationTarget.accountSession.data() == &session) clearNotification();
}

void MobileController::dismissNotification(const QString& token)
{
    if (_notification.value(QStringLiteral("token")).toString() == token)
        clearNotification();
}

void MobileController::activateNotification(const QString& token)
{
    if (!_applicationActive || token.isEmpty()
        || _notification.value(QStringLiteral("token")).toString() != token)
        return;
    const auto target = _notificationTarget;
    clearNotification();
    auto* session = qobject_cast<Backend*>(target.accountSession.data());
    auto* owner = _manager.accountForBackend(session);
    if (!target.isValid() || !owner || owner->backend() != session || _manager.isRetiring(session))
        return;
    const auto ownerId = owner->id();
    // Hidden accounts of the active profile can notify. An explicit tap may
    // enter a view containing that account, but never change to a different
    // connection profile or route a post ID to a replacement Backend.
    QString profileId, viewId;
    for (const auto& view : _manager.layout().views) {
        if (view.id == _manager.activeViewId()) {
            profileId = view.profileId;
            if (view.accountIds.contains(ownerId)) viewId = view.id;
            break;
        }
    }
    if (viewId.isEmpty() && !profileId.isEmpty()) {
        for (const auto& view : _manager.layout().views) {
            if (view.profileId == profileId && view.accountIds.contains(ownerId)) {
                viewId = view.id;
                break;
            }
        }
    }
    if (viewId.isEmpty()) return;
    const QPointer<Backend> guard(session);
    const QPointer<Account> ownerGuard(owner);
    openWorkspace(viewId, ownerId);
    if (!guard || !ownerGuard || _account != ownerGuard || ownerGuard->backend() != guard.data()
        || !_account->posts().online() || _manager.isRetiring(guard.data()))
        return;
    cancelReferenceNavigation();
    cancelQueueNavigation();
    _collectionTarget.clear();
    _collectionDraftRoot.clear();
    _collectionRecoveredKey.clear();
    _referenceTarget = target.postId;
    _account->navigation().openPost(target.postId);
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
    if (_account == account) {
        refreshChannels();
        refreshQueue();
        return;
    }
    saveHistoryLocation();
    closeUserProfile();
    closeChannel();
    closeCollection();
    cancelQueueNavigation();
    delete _accountContext;
    _accountContext = nullptr;
    _account = account;
    _composerTeamContext.clear();
    ++_emojiRevision;
    if (account) {
        _accountContext = new QObject(this);
        connect(&account->emojiRegistry(), &EmojiRegistry::customEmojiAdded, _accountContext,
                [this] { ++_emojiRevision; emit emojisChanged(); });
        connect(&account->navigation(), &AppNavigationService::channelRequested, _accountContext,
            [this](const QString& channel, const QString& post, const QString& root,
                   const QStringList& ids, bool oldest, bool newest, bool) {
                if (!_account)
                    return;
                const bool collectionRequest = !_collectionTarget.isEmpty() && post == _collectionTarget
                    && _collection.mode() != MobileCollectionModel::None;
                const bool queueRequest = !_queueTargetChannel.isEmpty() && channel == _queueTargetChannel;
                const bool referenceRequest = !_referenceTarget.isEmpty() && post == _referenceTarget;
                if (!collectionRequest && !queueRequest && !referenceRequest)
                    return;
                _referenceTarget.clear();
                const auto draftRoot = collectionRequest ? _collectionDraftRoot : QString();
                const auto recoveredKey = collectionRequest ? _collectionRecoveredKey : QString();
                _collectionTarget.clear();
                _collectionDraftRoot.clear();
                _collectionRecoveredKey.clear();
                _queueTargetChannel.clear();
                ++_queueGeneration;
                if (!draftRoot.isEmpty()) {
                    openConversation(channel, draftRoot);
                    if (!recoveredKey.isEmpty())
                        activateRecoveredDraft(recoveredKey);
                    return;
                }
                openConversation(channel, root, post.isEmpty());
                if (post.isEmpty() || channelId() != channel || _rootId != root || !_timeline.source())
                    return;
                cancelViewportRestore();
                const NavigationTabsModel::ViewportAnchor anchor{post, false, 0};
                auto* source = _timeline.source();
                if (auto* channelSource = qobject_cast<ChannelPostSource*>(source->authoritativeSource())) {
                    if (!ids.isEmpty())
                        channelSource->adoptNavigationContext(post, ids, oldest, newest);
                } else {
                    source->ensurePostIndex(post);
                }
                _timeline.beginViewportRestore(anchor);
                if (!_timeline.tryRestoreViewport())
                    restoreViewportBookmark(anchor);
            });
        // Catalog synchronization and delayed keychain loading can emit
        // only draftsChanged(), without a per-conversation signal.
        connect(&account->drafts(), &DraftService::draftsChanged, _accountContext,
                [this] {
                    if (_channel && !_updatingComposerDraft) {
                        refreshComposerQuote();
                        emit draftChanged();
                    }
                });
        connect(account, &Account::stateChanged, _accountContext, [this] {
            bindThreadFollow();
            emit accountChanged();
            scheduleChannels();
        });
        connect(account, &Account::sessionChanged, _accountContext, [this](Backend* session) {
            bindServerUi();
            bindThreadFollow();
            resetReadCheckpoint();
            if (session) {
                _timeline.retryDemand();
                // New transport may have a different unread snapshot.
                _timeline.resetReadObservation({}, true);
                refreshUnreadEdge();
                if (_timeline.source())
                    _timeline.source()->authoritativeSource()->setTypingRequested(_applicationActive);
                if (const auto anchor = _timeline.pendingViewportBookmark())
                    restoreViewportBookmark(*anchor);
                _quoteLoadId.clear();
                refreshComposerQuote();
                emit draftChanged();
            }
            emit accountChanged();
            emit typingChanged();
            scheduleChannels();
        });
        connect(account, &Account::retainedDataClearing, _accountContext, [this] {
            closeChannel(false);
            closeCollection();
            cancelQueueNavigation();
            scheduleQueueRefresh();
            scheduleChannels();
        });
        connect(account, &QObject::destroyed, _accountContext, [this] {
            closeChannel(false);
            closeCollection();
            cancelQueueNavigation();
            _account.clear();
            refreshChannels();
            refreshQueue();
            emit accountChanged();
        });
    }
    bindServerUi();
    refreshChannels();
    refreshQueue();
    emit accountChanged();
    emit emojisChanged();
}

void MobileController::selectAccount(const QString& id)
{
    if (!_manager.selectAccount(id))
        return;
    bindAccount(_manager.account(id));
    recordHistoryLocation();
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

void MobileSidebarProxy::selectTeam(const TeamKey& team)
{
    if (_selectedTeam == team)
        return;
    _selectedTeam = team;
    invalidateFilter();
}

bool MobileSidebarProxy::filterAcceptsRow(int row, const QModelIndex& parent) const
{
    if (!QSortFilterProxyModel::filterAcceptsRow(row, parent))
        return false;
    const auto index = sourceModel()->index(row, 0, parent);
    const int kind = index.data(SidebarItem::KindRole).toInt();
    if (kind == SidebarItem::Team)
        return TeamKey{index.data(SidebarItem::AccountIdRole).toString(),
                       index.data(SidebarItem::TeamIdRole).toString()} == _selectedTeam;
    if (kind == SidebarItem::AccountRoot)
        return index.data(SidebarItem::AccountIdRole).toString() == _selectedTeam.first;
    return true; // Keep the shared DM/GM branch in merged Views.
}

QList<MobileSidebarProxy::TeamKey> MobileController::sidebarTeamKeys() const
{
    QList<MobileSidebarProxy::TeamKey> keys;
    for (const auto& account : _visibleAccountIds) {
        const auto* owner = _sidebar.account(account);
        if (!owner)
            continue;
        for (const auto& entry : owner->storage()->teams) {
            if (!entry.second.delete_at && _sidebarModel.teamRows().contains({account, entry.first}))
                keys.append({account, entry.first});
        }
    }
    return keys;
}

QString MobileController::sidebarTeamTitle() const
{
    const auto key = _sidebarProxy.selectedTeam();
    const auto* row = _sidebarModel.teamRows().value(key);
    if (!row)
        return {};
    const auto* owner = _sidebar.account(key.first);
    return _visibleAccountIds.size() > 1 && owner && owner->record()
        ? owner->record()->name + QStringLiteral(" · ") + row->text() : row->text();
}

QString MobileController::sidebarTeamIdentity() const
{
    const auto& key = _sidebarProxy.selectedTeam();
    return key.first + QLatin1Char('/') + key.second;
}

QModelIndex MobileController::sidebarTeamRootIndex() const
{
    // In a single-account View the toolbar already names the team.
    // In a merged View retain the root so the global DM/GM branch stays visible.
    if (_visibleAccountIds.size() != 1)
        return {};
    const auto* row = _sidebarModel.teamRows().value(_sidebarProxy.selectedTeam());
    return row ? _sidebarProxy.mapFromSource(_sidebarModel.indexForNode(row)) : QModelIndex{};
}

int MobileController::sidebarTeamCount() const
{
    return sidebarTeamKeys().size();
}

int MobileController::sidebarTeamPosition() const
{
    return sidebarTeamKeys().indexOf(_sidebarProxy.selectedTeam()) + 1;
}

void MobileController::synchronizeSidebarTeam()
{
    const auto keys = sidebarTeamKeys();
    MobileSidebarProxy::TeamKey desired{accountId(), _composerTeamContext};
    if (!keys.contains(desired)) {
        const auto current = _sidebarProxy.selectedTeam();
        if (current.first == accountId() && keys.contains(current))
            desired = current;
        else {
            const auto first = std::find_if(keys.cbegin(), keys.cend(), [this](const auto& key) {
                return key.first == accountId();
            });
            desired = first != keys.cend() ? *first
                : keys.isEmpty() ? MobileSidebarProxy::TeamKey{} : keys.first();
        }
    }
    _sidebarProxy.selectTeam(desired);
    if (desired.first == accountId() && !_channel)
        _composerTeamContext = desired.second;
    emit sidebarTeamChanged();
}

bool MobileController::switchSidebarTeam(bool forward)
{
    if (!_account || _channel || _collection.mode() != MobileCollectionModel::None
        || _queueMode != 0 || busy() || voiceBusy() || importingFiles())
        return false;
    const auto keys = sidebarTeamKeys();
    if (keys.size() < 2)
        return false;
    const int current = keys.indexOf(_sidebarProxy.selectedTeam());
    if (current < 0)
        return false;
    const auto target = keys.at((current + (forward ? 1 : keys.size() - 1)) % keys.size());
    saveHistoryLocation();
    if (target.first != accountId() && !bindVisibleAccount(target.first))
        return false;
    _composerTeamContext = target.second;
    synchronizeSidebarTeam();
    recordHistoryLocation();
    return true;
}

QVariantMap MobileController::sidebarTeamTarget() const
{
    const auto* row = _sidebarModel.teamRows().value(_sidebarProxy.selectedTeam());
    return row ? sidebarCategoryTarget(_sidebarProxy.mapFromSource(_sidebarModel.indexForNode(row)))
        : QVariantMap{};
}

void MobileController::clearSidebar()
{
    auto* root = _sidebarModel.rootNode();
    _sharedConversations = nullptr;
    while (root->childCount())
        delete root->takeChild(root->childCount() - 1);
    _sidebarProxy.selectTeam({});
    emit sidebarTeamChanged();
    emit channelsChanged();
}

void MobileController::syncVisibleAccounts()
{
    QStringList desired;
    QHash<QString, QString> labels;
    SidebarQueueSources::Accounts accounts;
    if (_account) {
        for (const auto& view : _manager.layout().views) {
            if (view.id != _manager.activeViewId())
                continue;
            for (const auto& id : view.accountIds) {
                auto* owner = _manager.account(id);
                const auto* record = _manager.layout().account(id);
                if (!owner || !record)
                    continue;
                desired.append(id);
                labels.insert(id, record->name);
                accounts.insert(id, owner);
            }
            break;
        }
    }
    for (const auto& id : _sidebar.ids()) {
        if (accounts.value(id) != _sidebar.account(id) || !accounts.contains(id)) {
            if (auto* owner = _sidebar.account(id))
                owner->conversations().setConversationSearchTerm({});
            _sidebar.detach(id, false);
        }
    }
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        _sidebar.watchAccount(*it.value());
        it.value()->conversations().setConversationSearchTerm(_conversationSearch);
    }
    _queueSources.setAccounts(accounts);
    if (desired != _visibleAccountIds) {
        const auto previous = _sidebarModel.teamRows().keys();
        for (const auto& key : previous) {
            if (desired.contains(key.first))
                continue;
            auto* node = _sidebarModel.teamRows().value(key);
            if (node && node->parentNode())
                delete node->parentNode()->takeChild(node->parentNode()->indexOfChild(node));
        }
        _visibleAccountIds = desired;
        const auto roots = reconcileSidebarAccountRoots(_sidebarModel, desired, labels, tr("Direct Messages"));
        _sharedConversations = roots.sharedConversations;
    } else {
        updateSidebarAccountLabels(_sidebarModel, labels);
    }
    if (desired.isEmpty()) {
        _conversationSearch.clear();
        clearSidebar();
    }
}

bool MobileController::bindVisibleAccount(const QString& id)
{
    if (!_visibleAccountIds.contains(id))
        return false;
    auto* owner = _manager.account(id);
    if (!owner || !_manager.selectAccount(id))
        return false;
    bindAccount(owner);
    return _account == owner;
}

void MobileController::refreshChannels()
{
    syncVisibleAccounts();
    if (_visibleAccountIds.isEmpty())
        return;
    const auto previous = _sidebarModel.teamRows().keys();
    for (const auto& key : previous) {
        auto* owner = _sidebar.account(key.first);
        const auto* team = owner ? owner->storage()->getTeamById(key.second) : nullptr;
        if (team && !team->delete_at)
            continue;
        auto* node = _sidebarModel.teamRows().value(key);
        if (node && node->parentNode())
            delete node->parentNode()->takeChild(node->parentNode()->indexOfChild(node));
    }
    const SidebarTeamState emptyState;
    const bool merged = _visibleAccountIds.size() > 1;
    for (const auto& id : _visibleAccountIds) {
        auto* owner = _sidebar.account(id);
        if (!owner)
            continue;
        auto& storage = *owner->storage();
        for (auto& entry : storage.teams) {
            auto& team = entry.second;
            if (team.delete_at)
                continue;
            auto* row = ensureSidebarTeam(_sidebarModel, id, team.id, team.display_name).first;
            if (!row)
                continue;
            _sidebar.observeTeam(id, team);
            const auto* state = owner->conversations().teamState(team.id);
            _sidebar.reconcileTeam(id, *row, state ? *state : emptyState, merged, _channel.data(),
                {{SidebarItem::PersonalDestination, tr("Personal")},
                 {SidebarItem::SavedDestination, tr("Saved")},
                 {SidebarItem::DraftsDestination, tr("Drafts")},
                 {SidebarItem::RecentMentionsDestination, tr("Recent Mentions")}});
        }
    }
    if (_sharedConversations) {
        bool alphabetical = false;
        for (const auto& view : _manager.layout().views) {
            if (view.id == _manager.activeViewId()) {
                alphabetical = view.directMessagesSorting == QLatin1String("alpha");
                break;
            }
        }
        _sidebar.reconcileMerged(*_sharedConversations, _visibleAccountIds, alphabetical, _channel.data());
    }
    synchronizeSidebarTeam();
    emit channelsChanged();
}

void MobileController::setConversationSearch(const QString& term)
{
    if (_conversationSearch == term)
        return;
    _conversationSearch = term;
    for (const auto& id : _visibleAccountIds)
        if (auto* owner = _sidebar.account(id))
            owner->conversations().setConversationSearchTerm(term);
    scheduleChannels();
}

bool MobileController::setMergedDirectSorting(const QString& view, const QString& sorting)
{
    if (!_account || view != _manager.activeViewId() || !_sharedConversations
        || _channel || _queueMode != 0 || _collection.mode() != MobileCollectionModel::None
        || (sorting != QLatin1String("alpha") && sorting != QLatin1String("recent")))
        return false;
    auto layout = _manager.layout();
    for (auto& entry : layout.views) {
        if (entry.id != view || entry.accountIds.size() < 2)
            continue;
        if (entry.directMessagesSorting == sorting)
            return true;
        entry.directMessagesSorting = sorting;
        QString error;
        if (!_manager.applyLayoutEdits(layout, &error)) {
            setStatus(error.isEmpty() ? tr("Could not save conversation sorting.") : error);
            return false;
        }
        refreshChannels();
        return true;
    }
    return false;
}

QVariantMap MobileController::sidebarCategoryTarget(const QModelIndex& index) const
{
    const auto* row = _sidebarModel.node(_sidebarProxy.mapToSource(index));
    if (!row)
        return {};
    const auto kind = row->data(SidebarItem::KindRole).toInt();
    if (kind == SidebarItem::SharedConversations && row == _sharedConversations && _account) {
        for (const auto& view : _manager.layout().views)
            if (view.id == _manager.activeViewId() && view.accountIds.size() > 1)
                return {{"account", accountId()}, {"view", view.id}, {"mergedSorting", true},
                        {"label", row->text()}, {"sorting", view.directMessagesSorting}};
        return {};
    }
    if (kind != SidebarItem::Team && kind != SidebarItem::Category && kind != SidebarItem::Channel)
        return {};
    const auto account = row->data(SidebarItem::AccountIdRole).toString();
    const auto team = row->data(SidebarItem::TeamIdRole).toString();
    auto* owner = _sidebar.account(account);
    if (!owner || !owner->backend() || owner->state() != AccountConnectionState::Connected
        || _manager.isRetiring(owner->backend()))
        return {};
    const auto* state = owner->conversations().teamState(team);
    const auto* category = kind == SidebarItem::Category && state
        ? state->category(row->data(SidebarItem::IdRole).toString()) : nullptr;
    if (kind == SidebarItem::Category && !state)
        return {};
    if (kind == SidebarItem::Category && !category)
        return {};
    const auto channel = kind == SidebarItem::Channel
        ? row->data(SidebarItem::ChannelIdRole).toString() : QString();
    const auto* conversation = owner->storage()->getChannelById(channel);
    if (kind == SidebarItem::Channel && !conversation)
        return {};
    return {{"account", account}, {"team", team}, {"channel", channel},
        {"canHide", conversation && owner->conversations().canHideDirectConversation(*conversation)},
        {"canLeaveTeam", kind == SidebarItem::Team && owner->storage()->loginUser
            && owner->storage()->getTeamById(team)},
        {"canCreateCategory", kind != SidebarItem::Channel && state},
        {"category", category ? category->id : QString()},
        {"label", row->data(Qt::DisplayRole).toString()},
        {"custom", category && category->isCustom()}, {"muted", category && category->muted},
        {"sorting", category ? category->effectiveSorting() : QString()},
        {"muteAllowed", category && category->supportsMute()},
        {"manualAllowed", category && category->supportsManualSort()},
        {"canMoveUp", category && state->order.indexOf(category->id) > 0},
        {"canMoveDown", category && state->order.indexOf(category->id) >= 0
            && state->order.indexOf(category->id) + 1 < state->order.size()}};
}

QVariantList MobileController::sidebarCategoryTeams(const QString& account, const QString& channel) const
{
    QVariantList result;
    auto* owner = _sidebar.account(account);
    const auto* conversation = owner ? owner->storage()->getChannelById(channel) : nullptr;
    if (!conversation)
        return result;
    for (const auto& entry : owner->storage()->teams) {
        const auto& team = entry.second;
        if (!team.delete_at && (!conversation->team || conversation->team->id == team.id)
            && owner->conversations().teamState(team.id))
            result.append(QVariantMap{{"id", team.id}, {"label", team.display_name}});
    }
    return result;
}

QVariantList MobileController::sidebarCategoryOptions(const QString& account, const QString& team,
                                                       const QString& channel) const
{
    QVariantList result;
    auto* owner = _sidebar.account(account);
    const auto* conversation = owner ? owner->storage()->getChannelById(channel) : nullptr;
    const auto* state = owner ? owner->conversations().teamState(team) : nullptr;
    if (!conversation || !state || (conversation->team && conversation->team->id != team))
        return result;
    const bool direct = conversation->type == BackendChannel::directChannel
        || conversation->type == BackendChannel::groupChannel;
    for (const auto& id : state->order) {
        const auto* category = state->category(id);
        if (!category || (category->type == QLatin1String("channels") && direct)
            || (category->type == QLatin1String("direct_messages") && !direct))
            continue;
        const auto label = category->type == QLatin1String("favorites") ? tr("Favorites")
            : category->type == QLatin1String("channels") ? tr("Channels")
            : category->type == QLatin1String("direct_messages") ? tr("Direct Messages")
            : category->displayName;
        const bool current = category->channelIds.contains(channel);
        QString previous, next;
        // A combined DM/GM branch has view-owned sorting, not a team's
        // category order. Never offer an invisible positional move there.
        const bool merged = _visibleAccountIds.size() > 1;
        if (current && category->supportsManualSort()
            && category->effectiveSorting() == QLatin1String("manual")
            && _conversationSearch.isEmpty() && !(merged && direct)) {
            auto visible = owner->conversations().visibleChannelIds(*category, false,
                owner == _account ? _channel.data() : nullptr);
            if (merged) {
                for (auto it = visible.begin(); it != visible.end();) {
                    const auto* entry = owner->storage()->getChannelById(*it);
                    if (entry && (entry->type == BackendChannel::directChannel
                                  || entry->type == BackendChannel::groupChannel))
                        it = visible.erase(it);
                    else
                        ++it;
                }
            } else if (owner->storage()->loginUser) {
                const auto* personal = owner->storage()->getDirectChannelByUserId(
                    owner->storage()->loginUser->id);
                if (personal) visible.removeAll(personal->id);
            }
            const auto position = visible.indexOf(channel);
            if (position > 0) previous = visible.at(position - 1);
            if (position >= 0 && position + 1 < visible.size()) next = visible.at(position + 1);
        }
        result.append(QVariantMap{{"id", id}, {"label", label}, {"current", current},
            {"removable", current && (category->isCustom() || category->type == QLatin1String("favorites"))},
            {"previous", previous}, {"next", next}});
    }
    return result;
}

void MobileController::performSidebarCategoryAction(const QString& account, const QString& team,
    const QString& category, const QString& channel, const QString& action,
    const QString& value, const QString& request)
{
    auto* owner = _sidebar.account(account);
    auto* session = owner ? owner->backend() : nullptr;
    auto* teamObject = owner ? owner->storage()->getTeamById(team) : nullptr;
    const auto* state = owner ? owner->conversations().teamState(team) : nullptr;
    if (!_visibleAccountIds.contains(account) || !owner || !session
        || owner->state() != AccountConnectionState::Connected || _manager.isRetiring(session)
        || (action != QLatin1String("hide") && (!teamObject || teamObject->delete_at
            || (action != QLatin1String("leaveTeam") && !state)))) {
        emit sidebarCategoryActionFinished(request, false, tr("Conversation or team is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Account> accountGuard(owner);
    const QPointer<Backend> sessionGuard(session);
    const auto view = _manager.activeViewId();
    const auto finish = [guard, accountGuard, sessionGuard, account, view, request]
        (bool success, const QString& error) {
        if (guard && accountGuard && sessionGuard && guard->_manager.activeViewId() == view
            && guard->_sidebar.account(account) == accountGuard.data()
            && accountGuard->backend() == sessionGuard.data())
            emit guard->sidebarCategoryActionFinished(request, success,
                success ? QString() : error.isEmpty() ? guard->tr("Sidebar operation failed.") : error);
    };
    const auto done = [finish](bool success) { finish(success, {}); };
    auto& conversations = owner->conversations();
    if (action == QLatin1String("hide")) {
        auto* target = owner->storage()->getChannelById(channel);
        if (target)
            conversations.hideDirectConversation(*target, done);
        else
            done(false);
        return;
    }
    if (action == QLatin1String("leaveTeam")) {
        if (channel.isEmpty() && category.isEmpty() && owner->storage()->loginUser)
            session->removeUserFromTeam(*teamObject, owner->storage()->loginUser->id, finish);
        else
            done(false);
        return;
    }
    if (action == QLatin1String("removeCategory") || action == QLatin1String("channelUp")
        || action == QLatin1String("channelDown")) {
        const auto options = sidebarCategoryOptions(account, team, channel);
        const auto source = std::find_if(options.cbegin(), options.cend(), [](const QVariant& entry) {
            return entry.toMap().value("current").toBool();
        });
        if (source == options.cend()) {
            done(false);
            return;
        }
        const auto row = source->toMap();
        if (action == QLatin1String("removeCategory")) {
            if (row.value("removable").toBool())
                conversations.removeChannelFromCustomCategory(team, channel, done);
            else
                done(false);
        } else {
            const bool down = action == QLatin1String("channelDown");
            const auto neighbor = row.value(down ? "next" : "previous").toString();
            const auto sourceId = row.value("id").toString();
            if (neighbor.isEmpty() || !conversations.moveChannelRelative(team, sourceId, sourceId,
                channel, neighbor, down, true, owner == _account ? channelId() : QString(), done))
                done(false);
        }
        return;
    }
    const auto* selected = state->category(category);
    if (action == QLatin1String("create") && !value.trimmed().isEmpty()) {
        conversations.createCategory(team, value, [done](const SidebarCategory&) { done(true); },
                                     category, [done] { done(false); });
    } else if (action == QLatin1String("delete") && selected && selected->isCustom()) {
        conversations.deleteCategory(team, category, done);
    } else if (action == QLatin1String("read") && selected) {
        conversations.markCategoryRead(team, category, done);
    } else if (selected && (action == QLatin1String("up") || action == QLatin1String("down"))) {
        const auto& order = state->order;
        const int from = order.indexOf(category);
        const bool down = action == QLatin1String("down");
        const int to = from + (down ? 1 : -1);
        if (from < 0 || to < 0 || to >= order.size()
            || !conversations.moveCategoryRelative(team, category, order.at(to), down, done))
            done(false);
    } else if (selected && action == QLatin1String("sort")) {
        if (value != QLatin1String("alpha") && value != QLatin1String("recent")
            && (value != QLatin1String("manual") || !selected->supportsManualSort())) {
            done(false);
            return;
        }
        auto updated = *selected;
        if (value == QLatin1String("manual") && updated.sorting != value)
            updated.channelIds = sidebarManualOrder(updated.channelIds,
                conversations.visibleChannelIds(*selected, false, owner == _account ? _channel.data() : nullptr));
        updated.sorting = value;
        conversations.updateCategory(updated, [done](const SidebarCategory&) { done(true); },
                                      [done] { done(false); });
    } else if (selected && ((action == QLatin1String("mute") && selected->supportsMute())
            || (action == QLatin1String("rename") && selected->isCustom() && !value.trimmed().isEmpty()))) {
        auto updated = *selected;
        if (action == QLatin1String("mute"))
            updated.muted = value == QLatin1String("true");
        else
            updated.displayName = value.trimmed();
        conversations.updateCategory(updated, [done](const SidebarCategory&) { done(true); },
                                     [done] { done(false); });
    } else if (action == QLatin1String("move")) {
        const auto options = sidebarCategoryOptions(account, team, channel);
        const auto valid = std::any_of(options.cbegin(), options.cend(), [&value](const QVariant& option) {
            return option.toMap().value("id").toString() == value;
        });
        if (valid)
            conversations.moveChannelToCategory(team, channel, value, done);
        else
            done(false);
    } else {
        done(false);
    }
}

void MobileController::setCategoryCollapsed(const QModelIndex& index, bool collapsed)
{
    auto* row = _sidebarModel.node(_sidebarProxy.mapToSource(index));
    if (!row || row->data(SidebarItem::KindRole).toInt() != SidebarItem::Category)
        return;
    const auto id = row->data(SidebarItem::AccountIdRole).toString();
    if (auto* owner = _sidebar.account(id))
        owner->conversations().setCategoryCollapsed(
            row->data(SidebarItem::TeamIdRole).toString(),
            row->data(SidebarItem::IdRole).toString(), collapsed);
}

void MobileController::activateSidebar(const QModelIndex& index)
{
    const auto* row = _sidebarModel.node(_sidebarProxy.mapToSource(index));
    if (!row)
        return;
    const int kind = row->data(SidebarItem::KindRole).toInt();
    if (kind != SidebarItem::Channel && kind != SidebarItem::VirtualDestination)
        return;
    const auto account = row->data(SidebarItem::AccountIdRole).toString();
    const auto channel = row->data(SidebarItem::ChannelIdRole).toString();
    const auto team = row->data(SidebarItem::TeamIdRole).toString();
    const auto destination = row->data(SidebarItem::DestinationRole).toInt();
    if (!bindVisibleAccount(account))
        return;
    if (!team.isEmpty())
        _composerTeamContext = team;
    if (kind == SidebarItem::Channel) {
        openChannel(channel);
        return;
    }
    if (destination == SidebarItem::SavedDestination) { openCollection(MobileCollectionModel::Saved); return; }
    if (destination == SidebarItem::DraftsDestination) { openCollection(MobileCollectionModel::Drafts); return; }
    if (destination == SidebarItem::RecentMentionsDestination) { openCollection(MobileCollectionModel::RecentMentions); return; }
    if (destination != SidebarItem::PersonalDestination)
        return;
    auto* self = _account->storage()->loginUser;
    if (!self)
        return;
    if (auto* channel = _account->storage()->getDirectChannelByUserId(self->id)) {
        openChannel(channel->id);
        return;
    }
    auto* backend = _account->backend();
    if (!backend || _creatingPersonal)
        return;
    _creatingPersonal = true;
    const auto generation = ++_navigationGeneration;
    const QPointer<MobileController> guard(this);
    const QPointer<Account> owner(_account);
    const QPointer<Backend> session(backend);
    setStatus(tr("Opening Personal…"));
    backend->createDirectChannelDetailed(*self,
        [guard, owner, session, generation](BackendChannel* channel, const QString& error) {
            if (!guard || !owner || !session || guard->_navigationGeneration != generation
                || guard->_account != owner || owner->backend() != session)
                return;
            guard->_creatingPersonal = false;
            if (!channel) {
                guard->setStatus(error.isEmpty() ? tr("Could not open Personal.") : error);
                return;
            }
            guard->_sidebar.refreshPersonalRows(guard->_sidebarModel, owner->id());
            guard->openChannel(channel->id);
        });
}

void MobileController::requestJoinableTeams(const QString& account, const QString& request)
{
    auto* owner = _sidebar.account(account);
    auto* session = owner ? owner->backend() : nullptr;
    if (!session || owner->state() != AccountConnectionState::Connected || _manager.isRetiring(session)) {
        emit joinableTeamsReceived(request, {}, tr("Account is offline."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Account> accountGuard(owner);
    const QPointer<Backend> transport(session);
    const auto view = _manager.activeViewId();
    const auto active = [guard, accountGuard, transport, account, view] {
        return guard && accountGuard && transport && guard->_manager.activeViewId() == view
            && guard->_sidebar.account(account) == accountGuard.data() && accountGuard->backend() == transport.data();
    };
    session->retrieveJoinableTeams([guard, accountGuard, active, request](const QJsonArray& array) {
        if (!active())
            return;
        QVariantList rows;
        for (const auto& value : array) {
            const auto team = value.toObject();
            const auto id = team.value("id").toString();
            if (id.isEmpty() || team.value("delete_at").toDouble() != 0
                || accountGuard->storage()->getTeamById(id)
                || !team.value("allow_open_invite").toBool())
                continue;
            rows.append(QVariantMap{{"id", id}, {"label", team.value("display_name").toString()},
                                    {"description", team.value("description").toString()}});
        }
        emit guard->joinableTeamsReceived(request, rows, {});
    }, [guard, active, request] {
        if (active())
            emit guard->joinableTeamsReceived(request, {}, guard->tr("Could not retrieve teams."));
    });
}

void MobileController::joinSelectedTeam(const QString& account, const QString& team, const QString& request)
{
    auto* owner = _sidebar.account(account);
    auto* session = owner ? owner->backend() : nullptr;
    if (!session || owner->state() != AccountConnectionState::Connected || _manager.isRetiring(session) || team.isEmpty()) {
        emit teamJoinFinished(request, false, tr("Team is not available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Account> accountGuard(owner);
    const QPointer<Backend> transport(session);
    const auto view = _manager.activeViewId();
    session->joinTeam(team, [guard, accountGuard, transport, account, view, request](bool success, const QString& error) {
        if (guard && accountGuard && transport && guard->_manager.activeViewId() == view
            && guard->_sidebar.account(account) == accountGuard.data() && accountGuard->backend() == transport.data())
            emit guard->teamJoinFinished(request, success, error);
    });
}

QVariantList MobileController::directoryTeams() const
{
    QVariantList rows;
    for (const auto& id : _visibleAccountIds) {
        const auto* account = _manager.account(id);
        if (!account || !account->backend() || _manager.isRetiring(account->backend()))
            continue;
        for (const auto& entry : account->storage()->teams) {
            const auto& team = entry.second;
            if (team.delete_at) continue;
            const auto label = _visibleAccountIds.size() > 1 && account->record()
                ? account->record()->name + QStringLiteral(" · ") + team.display_name
                : team.display_name;
            rows.append(QVariantMap{{"account", id}, {"team", team.id}, {"label", label}});
        }
    }
    return rows;
}

void MobileController::openPublicDirectory(const QString& account, const QString& team)
{
    auto* owner = _visibleAccountIds.contains(account) ? _manager.account(account) : nullptr;
    if (!owner || !owner->backend() || _manager.isRetiring(owner->backend())) {
        _directory.clear();
        return;
    }
    auto* target = owner->storage()->getTeamById(team);
    if (target && !target->delete_at)
        _directory.openChannels(*owner, *target);
    else
        _directory.clear();
}

QVariantList MobileController::pickerAccounts() const
{
    QVariantList rows;
    for (const auto& id : _visibleAccountIds) {
        const auto* owner = _manager.account(id);
        if (owner && owner->backend() && owner->record() && !_manager.isRetiring(owner->backend()))
            rows.append(QVariantMap{{"id", id}, {"label", owner->record()->name}});
    }
    return rows;
}

void MobileController::openUserGroups(const QString& account)
{
    auto* owner = _visibleAccountIds.contains(account) ? _manager.account(account) : nullptr;
    if (owner && owner->backend() && owner->state() == AccountConnectionState::Connected
        && !_manager.isRetiring(owner->backend()) && !_channel && _queueMode == 0
        && _collection.mode() == MobileCollectionModel::None)
        _userGroups.open(*owner);
    else
        _userGroups.clear();
}

void MobileController::openConversationPicker(const QString& account)
{
    auto* owner = _visibleAccountIds.contains(account) ? _manager.account(account) : nullptr;
    if (owner && owner->backend() && !_manager.isRetiring(owner->backend()))
        _userPicker.open(*owner);
    else
        _userPicker.clear();
}

void MobileController::openInvitePicker()
{
    if (canSend() && _channel && _directory.canAddMembers())
        _userPicker.open(*_account, _channel.data());
}

void MobileController::openMemberDirectory()
{
    if (canSend() && _channel)
        _directory.openMembers(*_account, *_channel);
}

void MobileController::openChannel(const QString& id)
{
    cancelReferenceNavigation();
    cancelQueueNavigation();
    openConversation(id, {});
}

void MobileController::openThread(const QString& rootId)
{
    cancelReferenceNavigation();
    if (_channel && _rootId.isEmpty() && !rootId.isEmpty())
        openConversation(channelId(), rootId);
}

void MobileController::openConversation(const QString& id, const QString& rootId, bool restoreBookmark)
{
    if (!_account || id.isEmpty())
        return;
    auto* channel = _account->storage()->getChannelById(id);
    if (!channel || channel->delete_at || _account->storage()->channelMembershipUnconfirmed(id))
        return;
    if (_channel == channel && _rootId == rootId)
        return;
    PostResidencyLease rootLease;
    if (!rootId.isEmpty()) {
        const auto* root = channel->postIdToPost.value(rootId, nullptr);
        if (root && (!root->root_id.isEmpty() || root->isDeleted || root->hidden))
            return;
        if (!root && !_account->posts().online())
            return;
        // A cold thread uses ThreadPostSource's existing root bootstrap.
        // For resident roots bridge the lease during the source transition.
        if (root)
            rootLease = _account->posts().leasePost(*root);
    }
    saveHistoryLocation();
    closeChannel();
    _channel = channel;
    _rootId = rootId;
    _channelViewId = _manager.activeViewId();
    auto* view = _manager.viewSession(_channelViewId);
    std::optional<NavigationTabsModel::ViewportAnchor> bookmark;
    ViewNavigationSession::Location location;
    location.accountId = accountId();
    location.channelId = id;
    location.rootId = _rootId;
    location.teamContextId = channel->team ? channel->team->id : _composerTeamContext;
    if (view) {
        const auto snapshot = view->snapshot();
        if (snapshot.current.sameDestination(location)) {
            bookmark = snapshot.current.viewportAnchor;
        } else {
            for (auto it = snapshot.back.crbegin(); it != snapshot.back.crend(); ++it) {
                if (it->sameDestination(location)) {
                    bookmark = it->viewportAnchor;
                    break;
                }
            }
        }
        location.viewportAnchor = bookmark;
        if (bookmark)
            location.postId = bookmark->postId;
        if (!_replayingHistory) {
            view->recordVisit(location);
            emit historyChanged();
        }
    }
    _channelContext = new QObject(this);
    if (channel->team) {
        _composerTeamContext = channel->team->id;
        synchronizeSidebarTeam();
    }
    _autocomplete = new ComposerAutocomplete(*_account, *channel, _composerTeamContext,
        [this] { emit composerCompletionsChanged(); }, _channelContext);
    connect(channel, &BackendChannel::onLeave, _channelContext, [this] { closeChannel(false); });
    connect(channel, &QObject::destroyed, _channelContext, [this] { closeChannel(false); });
    connect(channel, &BackendChannel::onUpdated, _channelContext, [this] { emit channelChanged(); });
    connect(channel, &BackendChannel::onPostEdited, _channelContext, [this] {
        _timeline.contentChanged();
        emit pollDefinitionChanged();
    });
    connect(channel, &BackendChannel::onPostDeleted, _channelContext, [this] {
        _timeline.contentChanged();
        emit pollDefinitionChanged();
    });
    connect(channel, &BackendChannel::onThreadSummaryChanged, _channelContext,
        [this] { _timeline.contentChanged(); });
    auto* source = _account->createPostSource(*channel, _rootId, _timeline);
    _timeline.setSource(source, &_account->posts(), _account->storage()->loginUser
        ? _account->storage()->loginUser->id : QString(), _account->storage());
    if (source) {
        auto* authoritative = source->authoritativeSource();
        connect(authoritative, &AbstractPostSource::typingChanged, _channelContext,
                [this] { emit typingChanged(); });
        authoritative->setTypingRequested(_applicationActive);
    }
    connect(channel, &BackendChannel::onPostReactionUpdated, _channelContext,
        [this] { _timeline.contentChanged(); ++_emojiRevision; emit emojisChanged(); });
    connect(channel, &BackendChannel::onPinnedPostsReceived, _channelContext,
        [this] { _timeline.contentChanged(); });
    connect(&_timeline, &MobileTimelineModel::visiblePostObserved, _channelContext,
        [this, source](const QString& postId, bool tail) {
            if (!_applicationActive || !canSend() || !source)
                return;
            const int index = source->indexOfPost(postId);
            if (index < 0 || !source->isAuthoritativeRow(index)
                || !source->isPostPositionAuthoritative(postId))
                return;
            const auto* post = source->postAt(index);
            if (!post)
                return;
            // The shared account model, not the Quick view, decides whether
            // the channel/CRT unread domain can be acknowledged.
            _account->following().observeVisiblePost(_account->conversations(),
                *_channel, _rootId, *post, tail && index == source->authoritativeItemCount() - 1, true);
            if (tail)
                _readCheckpointTimer.stop();
            else if (!_readCheckpointInFlight && _timeline.unreadCount())
                _readCheckpointTimer.start();
        });
    auto& conversations = _account->conversations();
    connect(&conversations, &ConversationsManager::channelActivityChanged, _channelContext,
        [this, id](const QString& changed) { if (changed == id) refreshUnreadEdge(); });
    connect(&conversations, &ConversationsManager::channelActivityReset, _channelContext,
        [this] { refreshUnreadEdge(); });
    connect(&conversations, &ConversationsManager::channelUnreadRewound, _channelContext,
        [this, id](const QString& changed, const QString& postId) {
            if (changed == id && _rootId.isEmpty()) {
                resetReadCheckpoint();
                _timeline.resetReadObservation(postId);
                refreshUnreadEdge();
            }
        });
    connect(&conversations, &ConversationsManager::channelMutedChanged, _channelContext,
        [this, id](const QString& changed, bool) { if (changed == id) emit channelChanged(); });
    connect(&_account->following(), &FollowingModel::changed, _channelContext,
        [this] { refreshUnreadEdge(); });
    refreshUnreadEdge();
    setStatus({});
    bindThreadFollow();
    if (bookmark && restoreBookmark)
        restoreViewportBookmark(*bookmark);
    refreshComposerQuote();
    emit channelChanged();
    emit draftChanged();
    emit accountChanged();
    emit typingChanged();
}

void MobileController::checkpointForSuspend()
{
    _applicationActive = false;
    ++_serverActionEpoch;
    invalidateServerDialog();
    clearConversationNotice();
    clearNotification();
    // Persist the last legitimate reading position and ordinary draft.
    // Recovered drafts are local-only; this never opens or reads a post.
    _readCheckpointTimer.stop();
    if (_timeline.source())
        _timeline.source()->authoritativeSource()->setTypingRequested(false);
    if (_voice && _voice->active())
        cancelVoice();
    saveViewportBookmark();
    if (_account && _channel)
        _account->drafts().flushDraft(channelId(), _rootId);
    _manager.persistViewSessions();
    emit typingChanged();
}

void MobileController::setApplicationActive(bool active)
{
    if (_applicationActive == active)
        return;
    _applicationActive = active;
    if (!active) {
        checkpointForSuspend();
        if (_autocomplete)
            _autocomplete->clear();
        return;
    }
    // Existing AccountManager owns reconnect/replay and transport lifetime.
    // Do not recreate sessions, sources, or force unread acknowledgement.
    _manager.onNetworkChanged();
    if (_timeline.source())
        _timeline.source()->authoritativeSource()->setTypingRequested(_applicationActive);
    refreshUnreadEdge();
    if (canSend() && !_readCheckpointInFlight && _timeline.unreadCount()
        && _timeline.readCheckpoint(_rootId.isEmpty()).timestamp > _readCheckpointSentAt)
        _readCheckpointTimer.start();
    emit typingChanged();
}

void MobileController::saveViewportBookmark()
{
    if (!_channel || !_account || _timeline.restoringViewport())
        return;
    auto* view = _manager.viewSession(_channelViewId);
    if (!view)
        return;
    auto location = view->currentLocation();
    if (!location.isChat() || location.accountId != accountId()
        || location.channelId != channelId() || location.rootId != _rootId)
        return;
    // An empty bookmark at the real tail intentionally restores sticky end.
    const auto bookmark = _timeline.viewportBookmark();
    if (!_timeline.atTail() && !bookmark)
        return; // Do not overwrite the last valid bookmark with a gap.
    location.viewportAnchor = bookmark;
    location.postId = bookmark ? bookmark->postId : QString();
    view->updateCurrentBookmark(location);
}

void MobileController::cancelViewportRestore()
{
    ++_restoreGeneration;
    const bool wasRestoring = _timeline.restoringViewport();
    _timeline.cancelViewportRestore();
    if (wasRestoring)
        setStatus({});
}

void MobileController::restoreViewportBookmark(const NavigationTabsModel::ViewportAnchor& anchor)
{
    if (!_channel || !_account || !anchor.isValid())
        return;
    const auto generation = ++_restoreGeneration;
    _timeline.beginViewportRestore(anchor);
    if (_timeline.tryRestoreViewport() && _timeline.source()
        && _timeline.source()->isPostPositionAuthoritative(anchor.postId))
        return;
    if (!_account->posts().online()) {
        // No guessed absolute index while offline. Retain the semantic
        // bookmark until reconnect or explicit navigation.
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<AbstractPostSource> source(_timeline.source());
    if (!_rootId.isEmpty()) {
        const auto channel = channelId();
        const auto root = _rootId;
        _account->posts().loadPost(anchor.postId,
            [guard, source, generation, anchor, channel, root](const PostRepository::PostResult& result) {
                if (!guard || !source || guard->_restoreGeneration != generation
                    || guard->_timeline.source() != source.data()
                    || !guard->_timeline.restoringViewport())
                    return;
                if (result.success && result.channelId == channel
                    && (result.postId == root || result.rootId == root)
                    && source->ensurePostIndex(anchor.postId) >= 0
                    && guard->_timeline.tryRestoreViewport())
                    return;
                guard->setStatus(tr("Previous position is unavailable. Scroll or jump to latest to continue."));
            });
        return;
    }
    _account->posts().loadChannelAround(*_channel, anchor.postId,
        [guard, source, generation, anchor](const PostRepository::Context& context) {
            if (!guard || !source || guard->_restoreGeneration != generation
                || guard->_timeline.source() != source.data()
                || !guard->_timeline.restoringViewport())
                return;
            auto* channelSource = qobject_cast<ChannelPostSource*>(source->authoritativeSource());
            if (context.success && channelSource
                && channelSource->adoptNavigationContext(anchor.postId, context.postIds,
                    context.reachedOldest, context.reachedNewest)
                && guard->_timeline.tryRestoreViewport())
                return;
            // Keep the old bookmark and suppress incidental tail reads.
            guard->setStatus(tr("Previous position is unavailable. Scroll or jump to latest to continue."));
        });
}

void MobileController::resetReadCheckpoint()
{
    _readCheckpointTimer.stop();
    ++_readCheckpointGeneration;
    _readCheckpointInFlight = false;
    _readCheckpointSentAt = 0;
}

void MobileController::flushReadCheckpoint()
{
    if (!_applicationActive || !canSend() || _readCheckpointInFlight || !_timeline.unreadCount())
        return;
    const auto checkpoint = _timeline.readCheckpoint(_rootId.isEmpty());
    if (!checkpoint.timestamp || checkpoint.timestamp <= _readCheckpointSentAt)
        return;
    const auto generation = ++_readCheckpointGeneration;
    _readCheckpointInFlight = true;
    const QPointer<MobileController> guard(this);
    const QPointer<QObject> context(_channelContext);
    const bool started = _account->following().checkpointReadThrough(
        _account->conversations(), channelId(), _rootId, checkpoint.timestamp, checkpoint.nextPostId,
        [guard, context, generation, timestamp = checkpoint.timestamp](bool success) {
            if (!guard || !context || guard->_readCheckpointGeneration != generation
                || !guard->_readCheckpointInFlight)
                return;
            guard->_readCheckpointInFlight = false;
            if (!success || !guard->canSend())
                return; // Retry only on new read evidence, not in a network loop.
            guard->_readCheckpointSentAt = timestamp;
            guard->_account->following().reconcileReadCheckpoint(
                guard->_account->conversations(), *guard->_channel, guard->_rootId,
                guard->_timeline.observedAuthoritativeTailAt());
            guard->refreshUnreadEdge();
            if (guard->_applicationActive
                && guard->_timeline.readCheckpoint(guard->_rootId.isEmpty()).timestamp > timestamp
                && guard->_timeline.unreadCount())
                guard->_readCheckpointTimer.start();
        });
    if (!started && _readCheckpointGeneration == generation)
        _readCheckpointInFlight = false;
}

void MobileController::closeChannel(bool flush)
{
    ++_serverActionEpoch;
    invalidateServerDialog();
    clearConversationNotice();
    clearPostActions();
    _directory.clear();
    _userPicker.clear();
    _userGroups.clear();
    cancelReferenceNavigation();
    cancelVoice();
    resetThreadFollow();
    if (flush)
        saveViewportBookmark();
    cancelViewportRestore();
    resetReadCheckpoint();
    abandonForward(_forwardContext);
    ++_navigationGeneration;
    _profileConversationRequest.clear();
    _creatingPersonal = false;
    if (flush && _account && _channel)
        _account->drafts().flushDraft(_channel->id, _rootId);
    if (_importThread)
        _importThread->requestInterruption();
    _quoteLease.reset();
    _quoteLoadId.clear();
    _emptyDraftQuote.clear();
    _recoveryId.clear();
    ++_composerRevision;
    resetComposerPriority();
    _timeline.setSource(nullptr);
    _channel.clear();
    _rootId.clear();
    _channelViewId.clear();
    _autocomplete = nullptr;
    delete _channelContext;
    _channelContext = nullptr;
    emit channelChanged();
    emit draftChanged();
    emit accountChanged();
    emit typingChanged();
}

void MobileController::openPinnedPosts()
{
    if (!_account || !_channel || !_rootId.isEmpty())
        return;
    const QPointer<BackendChannel> channel(_channel);
    saveHistoryLocation();
    closeChannel();
    cancelQueueNavigation();
    closeCollection();
    if (_account && channel)
        _collection.openPinned(*_account, *channel);
    recordHistoryLocation();
    setStatus({});
}

bool MobileController::removePinnedEntry(const QString& key)
{
    return _account && _account->backend() && !_manager.isRetiring(_account->backend())
        && _collection.removePinned(key);
}

void MobileController::openCollection(int mode)
{
    if (!_account || mode < MobileCollectionModel::Saved || mode > MobileCollectionModel::Search)
        return;
    saveHistoryLocation();
    closeChannel();
    cancelQueueNavigation();
    closeCollection();
    _collection.open(*_account, static_cast<MobileCollectionModel::Mode>(mode));
    recordHistoryLocation();
    setStatus({});
}

void MobileController::closeCollection()
{
    const bool pending = !_collectionTarget.isEmpty();
    _collectionTarget.clear();
    _collectionDraftRoot.clear();
    _collectionRecoveredKey.clear();
    if (_account && pending)
        _account->navigation().cancelPendingNavigation();
    if (_collection.mode() != MobileCollectionModel::None)
        _collection.clear();
}

void MobileController::activateCollectionEntry(const QString& key)
{
    cancelReferenceNavigation();
    if (!_account || _collection.mode() == MobileCollectionModel::None)
        return;
    const auto row = _collection.entry(key);
    if (row.isEmpty())
        return;
    const auto channel = row.value(QStringLiteral("channel")).toString();
    const auto root = row.value(QStringLiteral("root")).toString();
    if (!_collectionTarget.isEmpty())
        _account->navigation().cancelPendingNavigation();
    _collectionTarget.clear();
    _collectionDraftRoot.clear();
    _collectionRecoveredKey.clear();
    if (row.value(QStringLiteral("draft")).toBool()) {
        DraftEntry entry;
        if (!_account->drafts().findDraftByKey(key, entry)
            || entry.channelId != channel || entry.rootId != root)
            return;
        if (root.isEmpty() || (_account->storage()->getChannelById(channel)
                && _account->storage()->getChannelById(channel)->postIdToPost.contains(root))) {
            openConversation(channel, root);
            if (entry.isRecovered())
                activateRecoveredDraft(key);
            return;
        }
        _collectionDraftRoot = root;
        _collectionRecoveredKey = entry.isRecovered() ? key : QString();
        _collectionTarget = root;
    } else {
        _collectionTarget = key;
    }
    if (!_account->backend()) {
        setStatus(tr("Reconnect to open this message."));
        return;
    }
    setStatus(tr("Opening message…"));
    _account->navigation().openPost(_collectionTarget);
}

bool MobileController::removeSavedEntry(const QString& key)
{
    return _account && _account->backend() && !_manager.isRetiring(_account->backend())
        && _collection.removeSaved(key);
}

void MobileController::setQueueMode(int mode)
{
    if (mode < 0 || mode > 2 || _queueMode == mode)
        return;
    cancelQueueNavigation();
    _queueMode = mode;
    if (!_replayingHistory && !_channel && _collection.mode() == MobileCollectionModel::None)
        saveHistoryLocation();
    if (_queueMode)
        _queueSources.refreshThreads();
    refreshQueue();
    emit queueChanged();
}

void MobileController::setUnreadFilters(bool following, bool channels, bool muted)
{
    _unreadFilters = {following, channels, muted};
    refreshQueue();
    emit queueChanged();
}

void MobileController::scheduleQueueRefresh()
{
    if (_queueRefreshScheduled)
        return;
    _queueRefreshScheduled = true;
    QTimer::singleShot(0, this, [this] {
        _queueRefreshScheduled = false;
        refreshQueue();
    });
}

void MobileController::refreshQueue()
{
    if (!_queueMode || !_account) {
        _queueSources.reconcile({});
        return;
    }
    const auto projection = _queueMode == 2
        ? _queueSources.projectAttention({}, nullptr)
        : _queueSources.projectUnread(_unreadFilters, {}, nullptr);
    _queueSources.reconcile(projection);
}

void MobileController::cancelQueueNavigation()
{
    ++_queueGeneration;
    if (!_queueTargetChannel.isEmpty() && _account)
        _account->navigation().cancelPendingNavigation();
    _queueTargetChannel.clear();
}

void MobileController::activateQueueEntry(const QString& account, const QString& channel, const QString& thread)
{
    cancelReferenceNavigation();
    if (!_visibleAccountIds.contains(account) || !_queueMode || channel.isEmpty())
        return;
    bool present = false;
    for (int i = 0; i < _queueModel.rowCount(); ++i) {
        const auto index = _queueModel.index(i, 0);
        if (index.data(SidebarItem::AccountIdRole).toString() == account
            && index.data(SidebarItem::ChannelIdRole).toString() == channel
            && index.data(SidebarItem::ThreadIdRole).toString() == thread) {
            present = true;
            break;
        }
    }
    if (!present || !bindVisibleAccount(account))
        return;
    const auto* modelEntry = _account->following().findEntry(channel, thread);
    FollowingModel::Entry entry;
    if (modelEntry)
        entry = *modelEntry;
    else {
        if (!thread.isEmpty())
            return;
        entry.channelId = channel;
    }
    cancelQueueNavigation();
    _queueTargetChannel = channel;
    const auto generation = ++_queueGeneration;
    if (entry.isThread()) {
        openFollowingThread(*_account, entry);
        return;
    }
    const QPointer<MobileController> guard(this);
    openFollowingConversation(*_account, _account->backend(), entry, modelEntry != nullptr,
        channelId(), [guard, generation] {
            return guard && guard->_queueGeneration == generation && guard->_queueMode != 0;
        });
}


QString MobileController::composerContext() const
{
    return QString::number(_navigationGeneration) + QLatin1Char(':') + QString::number(_composerRevision);
}

DraftEntry MobileController::currentDraft() const
{
    DraftEntry entry;
    if (!_account || !_channel)
        return entry;
    entry.channelId = channelId();
    entry.rootId = _rootId;
    entry.recoveryId = _recoveryId;
    if (_recoveryId.isEmpty())
        _account->drafts().findDraft(entry.channelId, entry.rootId, entry);
    else
        _account->drafts().findDraftByKey(entry.key(), entry);
    if (entry.message.isEmpty() && entry.attachmentPaths.isEmpty()
        && entry.replyToPostId.isEmpty())
        entry.replyToPostId = _emptyDraftQuote;
    return entry;
}

QVariantMap MobileController::composerPriority() const
{
    return {{"value", _composerPriority.value}, {"requestedAck", _composerPriority.requestedAck},
            {"persistentNotifications", _composerPriority.persistentNotifications}};
}

bool MobileController::setComposerPriority(const QString& context, const QString& priority,
                                            bool requestedAck, bool persistentNotifications)
{
    if (!canSend() || !_rootId.isEmpty() || context != composerContext()
        || voiceBusy() || importingFiles() || !PostPriority::valid(priority))
        return false;
    const PostPriority next{priority, !priority.isEmpty() && requestedAck,
                            priority == QLatin1String("urgent") && persistentNotifications};
    if (next.value != _composerPriority.value || next.requestedAck != _composerPriority.requestedAck
        || next.persistentNotifications != _composerPriority.persistentNotifications) {
        _composerPriority = next;
        emit composerPriorityChanged();
    }
    return true;
}

void MobileController::resetComposerPriority()
{
    if (_composerPriority.value.isEmpty())
        return;
    _composerPriority = {};
    emit composerPriorityChanged();
}

QVariantMap MobileController::composerDraft() const
{
    const auto entry = currentDraft();
    const auto* quoted = _quoteLease.get();
    const bool hasBody = quoted && quoted->id == entry.replyToPostId && !quoted->isDeleted;
    QVariantList inlineImages;
    for (const auto& path : entry.attachmentPaths)
        inlineImages.append(isInlineImagePath(path));
    return {{QStringLiteral("context"), composerContext()},
            {QStringLiteral("message"), entry.message},
            {QStringLiteral("attachments"), entry.attachmentPaths},
            {QStringLiteral("inlineImages"), inlineImages},
            {QStringLiteral("quote"), entry.replyToPostId},
            {QStringLiteral("quoteAuthor"), hasBody ? quoted->getDisplayAuthorName() : QString()},
            {QStringLiteral("quoteText"), hasBody ? QuotedReplyFormat::stripFallback(quoted->message) : QString()},
            {QStringLiteral("recovered"), entry.isRecovered()}};
}

void MobileController::refreshComposerQuote()
{
    const auto id = currentDraft().replyToPostId;
    if (!_account || !_channel || id.isEmpty()) {
        _quoteLease.reset();
        _quoteLoadId.clear();
        return;
    }
    if (const auto* post = _channel->postIdToPost.value(id, nullptr)) {
        if (_quoteLease.get() != post)
            _quoteLease = _account->posts().leasePost(*post);
        _quoteLoadId.clear();
        return;
    }
    _quoteLease.reset();
    if (_quoteLoadId == id || !_account->posts().online())
        return;
    _quoteLoadId = id;
    const auto context = composerContext();
    const QPointer<MobileController> guard(this);
    _account->posts().loadPost(id, [guard, id, context](const PostRepository::PostResult& result) {
        if (!guard || context != guard->composerContext() || guard->_quoteLoadId != id)
            return;
        guard->_quoteLoadId.clear();
        if (result.success && guard->_channel && result.channelId == guard->channelId()
            && guard->currentDraft().replyToPostId == id) {
            if (const auto* post = guard->_channel->postIdToPost.value(id, nullptr))
                guard->_quoteLease = guard->_account->posts().leasePost(*post);
            emit guard->draftChanged();
        }
    });
}

void MobileController::activateRecoveredDraft(const QString& key)
{
    DraftEntry entry;
    if (!_account || !_channel || !_account->drafts().findDraftByKey(key, entry)
        || !entry.isRecovered() || entry.channelId != channelId() || entry.rootId != _rootId)
        return;
    cancelVoice();
    if (_importThread)
        _importThread->requestInterruption();
    if (_autocomplete)
        _autocomplete->clear();
    _recoveryId = entry.recoveryId;
    _emptyDraftQuote.clear();
    ++_composerRevision;
    resetComposerPriority();
    _quoteLoadId.clear();
    refreshComposerQuote();
    emit draftChanged();
}

void MobileController::finishRecoveredDraft(const QString& context)
{
    if (context != composerContext() || _recoveryId.isEmpty())
        return;
    cancelVoice();
    if (_importThread)
        _importThread->requestInterruption();
    if (_autocomplete)
        _autocomplete->clear();
    _recoveryId.clear();
    _emptyDraftQuote.clear();
    ++_composerRevision;
    resetComposerPriority();
    _quoteLoadId.clear();
    refreshComposerQuote();
    emit draftChanged();
}

void MobileController::updateComposerDraft(const DraftEntry& entry)
{
    if (!_account || !_channel || entry.channelId != channelId()
        || entry.rootId != _rootId || entry.recoveryId != _recoveryId)
        return;
    // An empty quote is transient, just as in the desktop composer. Once
    // text or files are added, DraftService persists the actual reference.
    _emptyDraftQuote = entry.message.isEmpty() && entry.attachmentPaths.isEmpty()
        ? entry.replyToPostId : QString();
    auto& drafts = _account->drafts();
    const QScopedValueRollback<bool> updating(_updatingComposerDraft, true);
    if (!entry.isRecovered()) {
        drafts.updateDraft(entry.channelId, entry.rootId, entry.message,
                           entry.replyToPostId, entry.attachmentPaths);
    } else {
        DraftEntry existing;
        if (drafts.findDraftByKey(entry.key(), existing)) {
            drafts.updateRecoveredDraft(entry.key(), entry.message,
                                       entry.replyToPostId, entry.attachmentPaths);
        } else if (!entry.message.isEmpty() || !entry.attachmentPaths.isEmpty()) {
            if (drafts.addRecoveredDraft(entry.channelId, entry.rootId, entry.message,
                    entry.replyToPostId, entry.attachmentPaths, entry.recoveryId).isEmpty()) {
                setStatus(tr("Recovered draft could not be stored."));
                return;
            }
        }
    }
    refreshComposerQuote();
    emit draftChanged();
}

bool MobileController::voiceBusy() const
{
    return _voicePermissionPending || (_voice && (_voice->active() || _voice->finishing()));
}

bool MobileController::voiceRecording() const
{
    return _voice && _voice->active() && !_voice->finishing() && !_voiceContext.isEmpty();
}

QString MobileController::voiceElapsed() const
{
    return VoiceRecordingPolicy::elapsedLabel(_voiceElapsed);
}

void MobileController::startVoice(const QString& context)
{
    if (!canSend() || context != composerContext() || voiceBusy() || _importThread)
        return;
    const auto draft = currentDraft();
    if (!VoiceRecordingPolicy::canOfferMicrophone(!draft.message.trimmed().isEmpty(),
            !draft.attachmentPaths.isEmpty(), false, false))
        return;
    QMicrophonePermission permission;
    const auto status = qApp->checkPermission(permission);
    if (status == Qt::PermissionStatus::Granted) {
        startVoiceGranted(context);
        return;
    }
    if (status == Qt::PermissionStatus::Denied) {
        setStatus(tr("Microphone access is denied. Enable it in system settings."));
        return;
    }
    _voicePermissionPending = true;
    const auto generation = ++_voicePermissionGeneration;
    emit voiceChanged();
    qApp->requestPermission(permission, this, [this, context, generation](const QPermission& result) {
        if (generation != _voicePermissionGeneration)
            return;
        _voicePermissionPending = false;
        if (context == composerContext() && canSend()) {
            if (result.status() == Qt::PermissionStatus::Granted)
                startVoiceGranted(context);
            else
                setStatus(tr("Microphone access is denied."));
        }
        emit voiceChanged();
    });
}

void MobileController::startVoiceGranted(const QString& context)
{
    if (!canSend() || voiceBusy() || _importThread || context != composerContext()
        || QGuiApplication::applicationState() != Qt::ApplicationActive)
        return;
    const auto draft = currentDraft();
    if (!VoiceRecordingPolicy::canOfferMicrophone(!draft.message.trimmed().isEmpty(),
            !draft.attachmentPaths.isEmpty(), false, false))
        return;
    _voiceContext = context;
    _voiceElapsed = 0;
    QString error;
    if (!_voice->start(error)) {
        _voiceContext.clear();
        setStatus(error);
    }
    emit voiceChanged();
}

void MobileController::finishVoice(bool sendRecording)
{
    if (!sendRecording) {
        cancelVoice();
        return;
    }
    if (voiceRecording())
        _voice->finish(true);
    emit voiceChanged();
}

void MobileController::cancelVoice()
{
    ++_voicePermissionGeneration;
    _voicePermissionPending = false;
    _voiceContext.clear();
    if (_voice && _voice->active() && !_voice->finishing())
        _voice->finish(false);
    emit voiceChanged();
}

QVariantMap MobileController::composerCompletion(const QString& text, int cursor, const QString& context)
{
    if (!_autocomplete || context != composerContext())
        return {};
    const QStringList triggers{QStringLiteral("@"), QStringLiteral("~")};
    const auto range = textCompletionRange(text, cursor, triggers);
    if (!range.valid()) {
        cancelComposerCompletion(context);
        return {};
    }
    const auto trigger = triggers.at(range.ruleIndex);
    _autocomplete->setQuery(trigger, range.query);
    QVariantList rows;
    for (const auto& candidate : _autocomplete->candidates(trigger)) {
        if (textCompletionMatches(candidate.displayText, candidate.detailText, candidate.filterKeys, range.query))
            rows.append(QVariantMap{{QStringLiteral("label"), candidate.displayText},
                {QStringLiteral("token"), candidate.insertText}, {QStringLiteral("detail"), candidate.detailText}});
    }
    return {{QStringLiteral("start"), range.queryStart}, {QStringLiteral("end"), range.queryEnd},
        {QStringLiteral("rows"), rows}, {QStringLiteral("context"), context}};
}

void MobileController::cancelComposerCompletion(const QString& context)
{
    if (!_autocomplete || context != composerContext())
        return;
    _autocomplete->clear();
}

QVariantMap MobileController::composerLink(const QString& text, int start, int end,
    const QString& context) const
{
    if (!_channel || context != composerContext() || !ComposerMarkdown::validRange(text, start, end))
        return {};
    const auto link = ComposerMarkdown::markdownLinkAt(text, start, end);
    return {{QStringLiteral("start"), link.isValid() ? link.start : start},
            {QStringLiteral("end"), link.isValid() ? link.end : end},
            {QStringLiteral("label"), link.isValid() ? link.label : text.mid(start, end - start).replace(QLatin1Char('\n'), QLatin1Char(' '))},
            {QStringLiteral("url"), link.url}};
}

QVariantMap MobileController::makeComposerLink(const QString& text, int start, int end,
    const QString& label, const QString& url, const QString& context) const
{
    if (!_channel || context != composerContext() || !ComposerMarkdown::validRange(text, start, end))
        return {};
    const QUrl parsed(url.trimmed(), QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty()
        || (parsed.scheme() != QLatin1String("https") && parsed.scheme() != QLatin1String("http")))
        return {};
    QString encoded = parsed.toString(QUrl::FullyEncoded);
    encoded.replace(QLatin1Char('('), QStringLiteral("%28"));
    encoded.replace(QLatin1Char(')'), QStringLiteral("%29"));
    const QString replacement = ComposerMarkdown::linkMarkdown(label, encoded);
    const int cursor = start + int(replacement.size());
    return {{QStringLiteral("start"), start}, {QStringLiteral("end"), end},
            {QStringLiteral("replacement"), replacement}, {QStringLiteral("selectionStart"), cursor},
            {QStringLiteral("selectionEnd"), cursor}};
}

QString MobileController::composerEmoji(const QString& name, const QString& context)
{
    if (!_account || !_channel || context != composerContext()
        || !_account->emojiRegistry().resolveByName(name))
        return {};
    return QStringLiteral(" :%1: ").arg(name);
}

QVariantMap MobileController::formatComposer(const QString& text, int start, int end,
    const QString& command, const QString& context) const
{
    if (!_channel || context != composerContext())
        return {};
    const auto edit = ComposerMarkdown::format(text, start, end, command);
    if (!edit.valid())
        return {};
    return {{QStringLiteral("start"), edit.start}, {QStringLiteral("end"), edit.end},
            {QStringLiteral("replacement"), edit.replacement},
            {QStringLiteral("selectionStart"), edit.selectionStart},
            {QStringLiteral("selectionEnd"), edit.selectionEnd}};
}

void MobileController::saveDraft(const QString& message, const QString& context)
{
    if (context != composerContext() || !_channel)
        return;
    auto entry = currentDraft();
    entry.message = message;
    updateComposerDraft(entry);
}

bool MobileController::addDraftFiles(const QList<QUrl>& urls, const QString& context)
{
    if (!_channel || !_account || context != composerContext() || _importThread || voiceBusy() || urls.isEmpty())
        return false;
    QStringList sources;
    for (const auto& url : urls) {
        if (url.isLocalFile())
            sources.append(url.toLocalFile());
#ifdef Q_OS_ANDROID
        else if (url.scheme() == QLatin1String("content"))
            sources.append(url.toString(QUrl::FullyEncoded));
#endif
        else {
            setStatus(tr("Unsupported attachment location."));
            return false;
        }
    }
    sources.removeDuplicates();
    struct ImportResult {
        QStringList paths;
        QString error;
        ~ImportResult()
        {
            // If the view disappears before the finished callback runs, no
            // draft has claimed these unique imports. Clean them without
            // retaining the controller or waiting on a document provider.
            for (const auto& path : paths)
                AttachmentUploadService::removeManagedLocalFile(path);
        }
    };
    auto result = std::make_shared<ImportResult>();
    // The worker owns no Account, Backend, QObject view or mutable draft.
    // Android document providers may block while streaming their contents.
    auto* worker = QThread::create([sources, result] {
        const auto keepGoing = [] { return !QThread::currentThread()->isInterruptionRequested(); };
        for (const auto& source : sources) {
            const auto path = AttachmentUploadService::importLocalFile(source, result->error, keepGoing);
            if (path.isEmpty())
                break;
            result->paths.append(path);
        }
        if (!keepGoing() && result->error.isEmpty())
            result->error = tr("Attachment import cancelled.");
        if (!result->error.isEmpty()) {
            for (const auto& path : result->paths)
                AttachmentUploadService::removeManagedLocalFile(path);
            result->paths.clear();
        }
    });
    _importThread = worker;
    connect(worker, &QThread::finished, this, [this, worker, result, context] {
        if (_importThread != worker)
            return;
        _importThread = nullptr;
        if (!_channel || context != composerContext() || !result->error.isEmpty()) {
            for (const auto& path : result->paths)
                AttachmentUploadService::removeManagedLocalFile(path);
            if (_channel && context == composerContext() && !result->error.isEmpty())
                setStatus(result->error);
        } else {
            // Merge with the latest text/quote/attachments, not the snapshot
            // from before the picker or copy operation started.
            auto entry = currentDraft();
            entry.attachmentPaths.append(result->paths);
            updateComposerDraft(entry);
            const auto retained = currentDraft().attachmentPaths;
            bool accepted = true;
            for (const auto& path : result->paths) {
                if (!retained.contains(path)) {
                    AttachmentUploadService::removeManagedLocalFile(path);
                    accepted = false;
                }
            }
            if (accepted)
                setStatus({});
        }
        // Retained paths have transferred to DraftService; rejected ones
        // were removed above. The result destructor only owns unclaimed paths.
        result->paths.clear();
        emit importingFilesChanged();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    emit importingFilesChanged();
    worker->start();
    return true;
}

QUrl MobileController::draftImageSource(int index, const QString& path, const QString& context) const
{
    if (!_channel || context != composerContext()) return {};
    const auto entry = currentDraft();
    if (index < 0 || index >= entry.attachmentPaths.size() || entry.attachmentPaths.at(index) != path
        || !isInlineImagePath(path))
        return {};
    const QFileInfo file(path);
    return file.isFile() && file.isReadable() ? QUrl::fromLocalFile(file.absoluteFilePath()) : QUrl();
}

QVariantMap MobileController::makeInlineAttachment(const QString& text, int start, int end,
    int index, const QString& path, const QString& context) const
{
    if (!_channel || context != composerContext() || !ComposerMarkdown::validRange(text, start, end))
        return {};
    // The current draft owns the attachment order. Never accept an arbitrary
    // file path from the editor, or an old ordinal after removal/reordering.
    const auto entry = currentDraft();
    if (entry.message != text || index < 0 || index >= entry.attachmentPaths.size()
        || entry.attachmentPaths.at(index) != path || !isInlineImagePath(path))
        return {};
    QString label = QFileInfo(path).fileName();
    label.replace(QLatin1Char('\n'), QLatin1Char(' '));
    label.replace(QLatin1Char('\r'), QLatin1Char(' '));
    const QString replacement = QStringLiteral("\n\n")
        + LocalAttachmentMarkdown::image(label, QUuid::createUuid().toString(QUuid::WithoutBraces), index)
        + QStringLiteral("\n\n");
    const int cursor = start + int(replacement.size());
    return {{"start", start}, {"end", end}, {"replacement", replacement},
            {"selectionStart", cursor}, {"selectionEnd", cursor}};
}

void MobileController::removeDraftFile(int index, const QString& path, const QString& context)
{
    if (context != composerContext() || !_channel)
        return;
    auto entry = currentDraft();
    if (index < 0 || index >= entry.attachmentPaths.size() || entry.attachmentPaths.at(index) != path)
        return;
    entry.message = LocalAttachmentMarkdown::removeAttachmentAt(entry.message, index);
    entry.attachmentPaths.removeAt(index);
    updateComposerDraft(entry);
}

void MobileController::clearDraftQuote(const QString& context)
{
    if (context != composerContext() || !_channel)
        return;
    auto entry = currentDraft();
    entry.replyToPostId.clear();
    updateComposerDraft(entry);
}

bool MobileController::send(const QString& message, const QString& context)
{
    if (!canSend() || _importThread || voiceBusy() || context != composerContext())
        return false;
    const auto entry = currentDraft();
    if (message.trimmed().isEmpty() && entry.attachmentPaths.isEmpty())
        return false;
    QList<PendingAttachment> attachments;
    for (const auto& path : entry.attachmentPaths) {
        const QFileInfo info(path);
        if (!info.isFile() || !info.isReadable()) {
            setStatus(tr("Attachment is no longer readable. Draft retained."));
            return false;
        }
        attachments.append(PendingAttachment{{}, path, {}});
    }
    auto& outbox = _account->outbox();
    if (outbox.enqueueMessage(*_channel, message, attachments, _rootId,
            entry.replyToPostId, outbox.newPendingPostId(),
            _rootId.isEmpty() ? _composerPriority.metadata() : QJsonObject{}).isEmpty()) {
        setStatus(tr("Message could not be queued. Draft retained."));
        return false;
    }
    resetComposerPriority();
    _emptyDraftQuote.clear();
    if (entry.isRecovered()) {
        _account->drafts().removeDraftByKey(entry.key());
        finishRecoveredDraft(context);
    } else {
        _account->drafts().removeDraft(entry.channelId, entry.rootId);
        refreshComposerQuote();
        emit draftChanged();
    }
    _timeline.jumpToEnd();
    setStatus({});
    return true;
}

QString MobileController::typingText() const
{
    if (!_applicationActive || !_account || !_channel || !canSend() || !_timeline.source())
        return {};
    QStringList names;
    for (const auto& id : _timeline.source()->authoritativeSource()->typingUsers()) {
        const auto* user = _account->storage()->getUserById(id);
        names.append(user ? user->getDisplayName() : id.left(8));
    }
    if (names.isEmpty()) return {};
    if (names.size() == 1) return tr("%1 is typing…").arg(names.first());
    if (names.size() == 2) return tr("%1 and %2 are typing…").arg(names.at(0), names.at(1));
    return tr("%1 and %2 others are typing…").arg(names.first()).arg(names.size() - 1);
}

void MobileController::publishTyping()
{
    if (_applicationActive && canSend())
        _account->backend()->publishUserTyping(channelId(), _rootId, _channel->member_count);
}

QVariantMap MobileController::emojiPresentation(const QString& name, quint64 revision)
{
    Q_UNUSED(revision);
    if (_account) {
        if (const auto emoji = _account->emojiRegistry().resolveByName(name)) {
            auto presentation = quickEmojiPresentation(*emoji);
            // Aliases may share a glyph but the requested wire name is exact.
            presentation.insert(QStringLiteral("name"), name);
            return presentation;
        }
    }
    return {{QStringLiteral("name"), name}, {QStringLiteral("glyph"), QLatin1Char(':') + name + QLatin1Char(':')}};
}

QVariantList MobileController::rankedReactions(quint64 revision)
{
    Q_UNUSED(revision);
    QVariantList result;
    if (!_account)
        return result;
    for (const auto& name : ReactionUsageTracker::instance(_account->storage()->serverEndpoint()).topNames(8)) {
        if (const auto emoji = _account->emojiRegistry().resolveByName(name)) {
            auto presentation = quickEmojiPresentation(*emoji);
            presentation.insert(QStringLiteral("name"), name);
            result.append(presentation);
        }
    }
    return result;
}

QVariantList MobileController::emojiChoices(const QString& search, int category, int skinTone, quint64 revision)
{
    Q_UNUSED(revision);
    QVariantList result;
    if (!_account || category < 0 || category >= EmojiCategory::COUNT
        || skinTone < 0 || skinTone >= EmojiSkinTone::COUNT)
        return result;
    const QString term = search.trimmed();
    QSet<QString> seen;
    const int first = term.isEmpty() ? category : 0;
    const int end = term.isEmpty() ? category + 1 : EmojiCategory::COUNT;
    for (int i = first; i < end; ++i) {
        for (const auto& emoji : _account->emojiRegistry().getAllEmojis(i, skinTone)) {
            if (seen.contains(emoji.name) || (!term.isEmpty()
                    && !emoji.name.contains(term, Qt::CaseInsensitive)
                    && (emoji.unicodeString.startsWith(QLatin1String(" <img"))
                        || !emoji.unicodeString.contains(term))))
                continue;
            seen.insert(emoji.name);
            result.append(quickEmojiPresentation(emoji));
        }
    }
    return result;
}

void MobileController::requestEmojiCatalog(const QString& search, int category)
{
    if (!canSend())
        return;
    auto& service = CustomEmojiService::instance(*_account->backend());
    const auto term = search.trimmed();
    if (!term.isEmpty())
        service.searchEmojis(term);
    else if (category == EmojiCategory::custom)
        service.ensureBrowsePageLoaded();
}

bool MobileController::toggleReaction(const QString& key, const QString& name)
{
    return performPostAction(key, postActionContext(), QStringLiteral("toggleReaction"), name);
}

QVariantMap MobileController::beginForward(const QString& key, const QString& context)
{
    if (!canSend() || context != postActionContext())
        return {};
    const auto* post = actionablePost(key);
    if (!post)
        return {};
    abandonForward(_forwardContext);
    auto* backend = _account->backend();
    auto source = backend->postCreator().forwardSource(*post, _channel->team ? _channel->team->id : QString());
    QVariantList destinations;
    for (const auto& destination : forwardDestinations(*_account->storage(), source.channelType, source.channelId))
        destinations.append(QVariantMap{{QStringLiteral("id"), destination.id},
            {QStringLiteral("label"), destination.label}, {QStringLiteral("search"), destination.search}});
    if (destinations.isEmpty() && source.channelType != BackendChannel::publicChannel)
        return {};
    const bool usePermalink = MLOptions::instance()->optionObject<bool>(
        FORWARD_WITH_PERMALINK, FORWARD_WITH_PERMALINK_DEFAULT)->value().toBool();
    const QVariantMap result{{QStringLiteral("destinations"), destinations},
        {QStringLiteral("publicSource"), source.channelType == BackendChannel::publicChannel},
        {QStringLiteral("hasAttachments"), source.hasAttachments},
        {QStringLiteral("usePermalink"), source.hasAttachments || usePermalink},
        {QStringLiteral("canPermalink"), !source.teamSlug.isEmpty()},
        {QStringLiteral("preview"), QuotedReplyFormat::stripFallback(source.message)}};
    _forwardSource = std::move(source);
    _forwardSession = backend;
    _forwardContext = context;
    return result;
}

void MobileController::searchForwardUsers(const QString& context, const QString& term)
{
    ++_forwardSearchGeneration;
    _forwardUserIds.clear();
    if (!canSend() || !_forwardSource || _forwardSubmitting || context != _forwardContext
        || context != postActionContext() || _forwardSession != _account->backend()
        || _forwardSource->channelType != BackendChannel::publicChannel || term.trimmed().size() < 2)
        return;
    UserSearchOptions options;
    options.term = term.trimmed();
    options.limit = 25;
    const auto generation = _forwardSearchGeneration;
    const QPointer<MobileController> guard(this);
    UserProfileService::instance(*_forwardSession).searchUsers(options,
        [guard, generation, context, term](QVector<const BackendUser*> users) {
            if (!guard || generation != guard->_forwardSearchGeneration || !guard->_forwardSource
                || guard->_forwardSubmitting || context != guard->_forwardContext
                || context != guard->postActionContext() || !guard->canSend()
                || guard->_forwardSession != guard->_account->backend())
                return;
            QVariantList rows;
            for (const auto& row : forwardNewDirectDestinations(*guard->_account->storage(),
                    guard->_forwardSource->channelType, users)) {
                guard->_forwardUserIds.insert(row.userId);
                rows.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("user:") + row.userId},
                    {QStringLiteral("label"), row.label}, {QStringLiteral("search"), row.search}});
            }
            emit guard->forwardUsersFound(context, term, rows);
        });
}

bool MobileController::submitForward(const QString& context, const QString& target,
                                     const QString& comment, bool permalink)
{
    if (!canSend() || !_forwardSource || _forwardSubmitting || context != _forwardContext
        || context != postActionContext() || _forwardSession != _account->backend())
        return false;
    const auto source = *_forwardSource;
    if ((permalink && source.teamSlug.isEmpty()) || (!permalink && source.hasAttachments))
        return false;
    const bool newDirect = target.startsWith(QLatin1String("user:"));
    const auto userId = newDirect ? target.mid(5) : QString();
    if (newDirect) {
        const auto* user = _account->storage()->getUserById(userId);
        if (source.channelType != BackendChannel::publicChannel || !_forwardUserIds.contains(userId)
            || !user || user->delete_at)
            return false;
    } else {
        const auto* channel = _account->storage()->getChannelById(target);
        if (!channel || channel->delete_at || _account->storage()->channelMembershipUnconfirmed(target)
            || !canForwardPostTo(source.channelType, source.channelId, target))
            return false;
    }
    _forwardSubmitting = true;
    const auto generation = ++_forwardGeneration;
    const QPointer<MobileController> guard(this);
    _forwardSession->postCreator().forwardPost(source, newDirect ? QString() : target, userId, comment, permalink,
        [guard, generation, context, source](const QString& destination, const QString& error) {
            if (!guard || guard->_forwardGeneration != generation
                || guard->postActionContext() != context)
                return;
            guard->_forwardSubmitting = false;
            const bool success = !destination.isEmpty();
            emit guard->forwardFinished(context, success, error);
            if (success && guard->postActionContext() == context
                && source.channelType == BackendChannel::publicChannel
                && destination != guard->channelId())
                guard->openConversation(destination, {});
        });
    return true;
}

void MobileController::abandonForward(const QString& context)
{
    if (context != _forwardContext)
        return;
    ++_forwardGeneration;
    ++_forwardSearchGeneration;
    _forwardUserIds.clear();
    _forwardSource.reset();
    _forwardSession.clear();
    _forwardContext.clear();
    _forwardSubmitting = false;
}

bool MobileController::postActionPending(const QString& key, quint64 revision) const
{
    Q_UNUSED(revision);
    return _pendingPostActions.contains(key);
}

void MobileController::clearPostActions()
{
    if (_pendingPostActions.isEmpty())
        return;
    _pendingPostActions.clear();
    ++_postActionRevision;
    emit postActionsChanged();
}

void MobileController::setConversationNotice(const QString& message)
{
    if (!_channel || !_applicationActive || message.isEmpty())
        return;
    _conversationNotice = message;
    _conversationNoticeTimer.start();
    emit conversationNoticeChanged();
}

void MobileController::clearConversationNotice()
{
    _conversationNoticeTimer.stop();
    if (_conversationNotice.isEmpty())
        return;
    _conversationNotice.clear();
    emit conversationNoticeChanged();
}

QString MobileController::serverActionContext() const
{
    return postActionContext() + QLatin1Char(':') + QString::number(_serverActionEpoch);
}

void MobileController::invokeStructuredAction(const QString& key, const QString& action)
{
    const auto* post = actionablePost(key);
    if (!canSend() || !post || _pendingPostActions.contains(key)
        || !hasStructuredButtonAction(post->props.toObject(), action))
        return;
    const auto team = _channel->team ? _channel->team->id : _composerTeamContext;
    const auto context = postActionContext();
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    _pendingPostActions.insert(key);
    ++_postActionRevision;
    emit postActionsChanged();
    session->sendPostAction(*post, action, team, [guard, session, key, context](bool success, const QString& error) {
        if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
            || guard->postActionContext() != context)
            return;
        guard->_pendingPostActions.remove(key);
        ++guard->_postActionRevision;
        emit guard->postActionsChanged();
        if (success)
            guard->setConversationNotice(guard->tr("Action accepted."));
        else if (!error.isEmpty())
            guard->setConversationNotice(error);
    }, serverActionContext());
}

QVariantMap MobileController::pollDefinition(const QString& key, const QString& context) const
{
    const auto* post = context == postActionContext() ? actionablePost(key) : nullptr;
    return post && post->poll ? pollCard(*post->poll) : QVariantMap{};
}

void MobileController::requestPoll(const QString& key, const QString& context, const QString& request)
{
    const auto* post = context == postActionContext() ? actionablePost(key) : nullptr;
    if (!post || !post->poll || !canSend()) {
        emit pollDetailsReceived(key, context, request, {}, tr("Poll is no longer available."));
        return;
    }
    if (post->poll->hasEnded) {
        emit pollDetailsReceived(key, context, request, pollCard(*post->poll), {});
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    const QPointer<BackendPoll> poll(post->poll.get());
    session->retrievePollMetadata(*post->poll, [guard, session, poll, key, context, request](bool success, const QString& error) {
        if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
            || guard->postActionContext() != context)
            return;
        const auto* current = guard->actionablePost(key);
        if (current && current->poll && current->poll->hasEnded) {
            emit guard->pollDetailsReceived(key, context, request, pollCard(*current->poll), {});
            return;
        }
        if (!current || !current->poll || current->poll.get() != poll.data() || !success) {
            emit guard->pollDetailsReceived(key, context, request, {}, error.isEmpty()
                ? guard->tr("Could not retrieve current poll details.") : error);
            return;
        }
        emit guard->pollDetailsReceived(key, context, request, pollCard(*current->poll, true), {});
    });
}

void MobileController::votePoll(const QString& key, const QString& context, const QString& request,
    const QString& action)
{
    const auto* post = context == postActionContext() ? actionablePost(key) : nullptr;
    if (!canSend() || !post || !post->poll || _pendingPostActions.contains(key)
        || (!isPollVoteAction(*post->poll, action) && !isPollManagementActionAllowed(*post->poll, action))) {
        emit pollActionFinished(key, context, request, false, false, tr("Poll option is no longer available."));
        return;
    }
    const bool management = isPollManagementActionAllowed(*post->poll, action);
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    const auto team = _channel->team ? _channel->team->id : _composerTeamContext;
    _pendingPostActions.insert(key);
    ++_postActionRevision;
    emit postActionsChanged();
    session->sendPostAction(*post, action, team, [guard, session, key, context, request, management](bool success, const QString& error) {
        if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
            || guard->postActionContext() != context)
            return;
        guard->_pendingPostActions.remove(key);
        ++guard->_postActionRevision;
        emit guard->postActionsChanged();
        emit guard->pollActionFinished(key, context, request, success, management,
            !success && error.isEmpty() ? guard->tr("Poll action was not confirmed.") : error);
    }, serverActionContext());
}

void MobileController::createPoll(const QString& context, const QString& request, const QString& question,
    const QStringList& options, bool anonymous, bool anonymousCreator, bool progress,
    bool allowAdd, int maxVotes)
{
    if (!canSend() || context != composerContext() || _importThread || voiceBusy()) {
        emit pollCreationFinished(context, request, false, tr("Conversation is no longer available."));
        return;
    }
    const auto draft = currentDraft();
    if (!draft.message.trimmed().isEmpty() || !draft.attachmentPaths.isEmpty() || !draft.replyToPostId.isEmpty()) {
        emit pollCreationFinished(context, request, false, tr("Send or clear the current draft before creating a poll."));
        return;
    }
    BackendNewPollData poll;
    poll.question = question.trimmed();
    poll.rootId = _rootId;
    poll.commandTeamId = _channel->team ? _channel->team->id : _composerTeamContext;
    poll.isAnonymous = anonymous;
    poll.isAnonymousCreator = anonymousCreator;
    poll.showProgress = progress;
    poll.allowAddOptions = allowAdd;
    QSet<QString> unique;
    for (const auto& option : options) {
        const auto text = option.trimmed();
        if (text.isEmpty())
            continue;
        if (unique.contains(text)) {
            emit pollCreationFinished(context, request, false, tr("Poll options must be distinct."));
            return;
        }
        unique.insert(text);
        poll.options.append(text);
    }
    if (poll.question.isEmpty() || poll.options.size() < 2 || poll.options.size() > 30
        || maxVotes < 1 || maxVotes > poll.options.size() || poll.commandTeamId.isEmpty()
        || !_account->storage()->getTeamById(poll.commandTeamId)) {
        emit pollCreationFinished(context, request, false, tr("Enter a question, at least two options and a valid team context."));
        return;
    }
    poll.maxVotes = maxVotes;
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    PostCreateService::instance(*session).submitPoll(*_channel, poll,
        [guard, session, context, request](bool success) {
            if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
                || context != guard->composerContext())
                return;
            emit guard->pollCreationFinished(context, request, success,
                success ? QString() : guard->tr("Poll creation was not confirmed."));
        });
}

void MobileController::bindServerUi()
{
    auto* session = _account ? _account->backend() : nullptr;
    if (session && _serverUiSession == session)
        return;
    ++_serverActionEpoch;
    invalidateServerDialog();
    clearConversationNotice();
    clearPostActions();
    disconnect(_serverDialogConnection);
    if (_serverUiSession)
        ServerUiService::instance(*_serverUiSession).unregisterEphemeralPostHandler(this);
    _serverUiSession = session;
    if (!session)
        return;
    auto& service = ServerUiService::instance(*session);
    const QPointer<Backend> guard(session);
    _serverDialogConnection = connect(&service, &ServerUiService::scopedInteractiveDialogRequested, this,
        [this, guard](const QJsonObject& dialog, const QString& url, const QString& channel, const QString& team,
                      const QString& context) {
            if (!guard || !_account || _account->backend() != guard.data() || !canSend()
                || !_applicationActive || channel != channelId() || context != serverActionContext()
                || !_serverDialogToken.isEmpty())
                return;
            _serverDialogDefinition = dialog;
            _serverDialogUrl = url;
            _serverDialogTeam = team;
            _serverDialogToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
            QVariantList fields;
            for (const auto& element : dialog.value("elements").toArray()) {
                const auto field = element.toObject();
                auto row = field.toVariantMap();
                row.insert("initialText", serverDialogDefaultText(field.value("default")));
                row.insert("initialBool", serverDialogDefaultBool(field.value("default")));
                row.insert("initialChoice", serverDialogInitialChoice(field));
                row.insert("initialMultiple", serverDialogMultiDefaults(field));
                const auto type = field.value("type").toString();
                if (type == QLatin1String("datetime")) {
                    const auto date = QDateTime::fromString(serverDialogDefaultText(field.value("default")), Qt::ISODate);
                    row.insert("initialText", date.isValid() ? date.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString());
                }
                fields.append(row);
            }
            QVariantMap presentation{{"title", dialog.value("title").toString()},
                {"introduction", dialog.value("introduction_text").toString()},
                {"submit", dialog.value("submit_label").toString()},
                {"elements", fields}};
            emit serverDialogOpened(_serverDialogToken, presentation);
        });
    // Ephemeral messages have an exact destination. Do not route the
    // service's account-wide text fallback into an unrelated open chat.
    service.registerEphemeralPostHandler(this, [this, guard](const QJsonObject& post) {
        if (!guard || !_account || _account->backend() != guard.data() || !_channel
            || !_applicationActive || post.value("channel_id").toString() != channelId()
            || post.value("root_id").toString() != _rootId)
            return false;
        const auto message = post.value("message").toString();
        if (message.isEmpty())
            return false;
        setConversationNotice(message);
        return true;
    });
}

void MobileController::invalidateServerDialog()
{
    const auto token = _serverDialogToken;
    _serverDialogToken.clear();
    _serverDialogDefinition = {};
    _serverDialogUrl.clear();
    _serverDialogTeam.clear();
    _serverDialogSubmitting = false;
    if (!token.isEmpty())
        emit serverDialogInvalidated(token);
}

void MobileController::cancelServerDialog(const QString& token)
{
    if (token.isEmpty() || token != _serverDialogToken)
        return;
    if (!_serverDialogSubmitting && canSend() && _serverUiSession == _account->backend()
        && _serverDialogDefinition.value("notify_on_cancel").toBool()) {
        _account->backend()->sendSubmitDialog(QJsonDocument(serverDialogRequest(
            _serverDialogDefinition, _serverDialogUrl, channelId(), _serverDialogTeam, {}, true)));
    }
    invalidateServerDialog();
}

void MobileController::submitServerDialog(const QString& token, const QVariantList& values)
{
    if (token.isEmpty() || token != _serverDialogToken || _serverDialogSubmitting
        || !canSend() || !_applicationActive || _serverUiSession != _account->backend())
        return;
    const auto elements = _serverDialogDefinition.value("elements").toArray();
    if (values.size() != elements.size()) {
        emit serverDialogFinished(token, false, tr("Invalid dialog fields."));
        return;
    }
    QJsonObject submission;
    for (int index = 0; index < elements.size(); ++index) {
        const auto field = elements.at(index).toObject();
        const auto name = field.value("name").toString();
        const auto label = field.value("display_name").toString(name);
        const auto type = field.value("type").toString();
        const auto optional = field.value("optional").toBool();
        auto value = QJsonValue::fromVariant(values.at(index));
        if (name.isEmpty() || submission.contains(name)) {
            emit serverDialogFinished(token, false, tr("Invalid dialog field name."));
            return;
        }
        if (type == QLatin1String("text") || type == QLatin1String("textarea")) {
            value = serverDialogTextValue(values.at(index).toString(),
                type == QLatin1String("text") ? field.value("subtype").toString() : QString());
        } else if (type == QLatin1String("bool")) {
            value = values.at(index).toBool();
        } else if (type == QLatin1String("radio") || (type == QLatin1String("select")
                    && field.value("data_source").toString().isEmpty())) {
            QSet<QString> options;
            for (const auto& option : field.value("options").toArray())
                options.insert(option.toObject().value("value").toVariant().toString());
            const bool multi = type == QLatin1String("select") && field.value("multiselect").toBool();
            bool valid = true;
            if (multi) {
                valid = value.isArray();
                for (const auto& item : value.toArray())
                    valid = valid && item.isString() && options.contains(item.toString());
            } else if (!serverDialogValueMissing(value)) {
                valid = value.isString() && options.contains(value.toString());
            }
            if (!valid) {
                emit serverDialogFinished(token, false, tr("Invalid selection for %1.").arg(label));
                return;
            }
        } else if (type == QLatin1String("date") || type == QLatin1String("datetime")) {
            const auto text = values.at(index).toString().trimmed();
            if (text.isEmpty()) {
                value = QJsonValue();
            } else if (type == QLatin1String("date")) {
                const auto date = QDate::fromString(text, Qt::ISODate);
                if (!date.isValid()) {
                    emit serverDialogFinished(token, false, tr("Invalid date for %1.").arg(label));
                    return;
                }
                value = date.toString(Qt::ISODate);
            } else {
                auto date = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
                if (!date.isValid())
                    date = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm"));
                if (!date.isValid()) {
                    emit serverDialogFinished(token, false, tr("Invalid date/time for %1.").arg(label));
                    return;
                }
                value = date.toString(Qt::ISODate);
            }
        } else {
            emit serverDialogFinished(token, false, tr("Unsupported interactive dialog field type: %1").arg(type));
            return;
        }
        const auto error = serverDialogFieldError(value, label, optional,
            field.value("min_length").toInt(), field.value("max_length").toInt());
        if (!error.isEmpty()) {
            emit serverDialogFinished(token, false, error);
            return;
        }
        if (!serverDialogValueMissing(value) || !optional)
            submission.insert(name, value);
    }
    _serverDialogSubmitting = true;
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    session->sendSubmitDialog(QJsonDocument(serverDialogRequest(_serverDialogDefinition,
        _serverDialogUrl, channelId(), _serverDialogTeam, submission, false)),
        [guard, session, token](bool success, const QString& error) {
            if (!guard || !session || !guard->_account || guard->_account->backend() != session.data()
                || guard->_serverDialogToken != token)
                return;
            guard->_serverDialogSubmitting = false;
            if (success)
                guard->invalidateServerDialog();
            else
                emit guard->serverDialogFinished(token, false, error.isEmpty()
                    ? guard->tr("Dialog submission failed.") : error);
        });
}

QString MobileController::postActionContext() const
{
    return QString::number(_navigationGeneration);
}

const BackendPost* MobileController::actionablePost(const QString& key) const
{
    const auto* source = _timeline.source();
    if (!_channel || !source || key.isEmpty())
        return nullptr;
    const int index = source->indexOfPost(key);
    if (index < 0 || !source->isAuthoritativeRow(index) || !source->isAvailable(index))
        return nullptr;
    const auto* post = source->postAt(index);
    if (!post || post->id != key || post->channel_id != channelId()
        || post->isDeleted || post->hidden)
        return nullptr;
    if (_rootId.isEmpty() ? !post->root_id.isEmpty()
                         : (post->id != _rootId && post->root_id != _rootId))
        return nullptr;
    return post;
}

QVariantMap MobileController::postActionDetails(const QString& key) const
{
    const auto* post = actionablePost(key);
    if (!post)
        return {};
    const bool online = canSend();
    return {{QStringLiteral("context"), postActionContext()},
            {QStringLiteral("online"), online},
            {QStringLiteral("own"), post->isOwnPost()},
            {QStringLiteral("message"), QuotedReplyFormat::stripFallback(post->message)},
            {QStringLiteral("saved"), online && _account->backend()->isPostFlagged(key)},
            {QStringLiteral("pinned"), post->is_pinned},
            {QStringLiteral("thread"), _rootId.isEmpty() && post->root_id.isEmpty()}};
}

bool MobileController::performPostAction(const QString& key, const QString& context,
                                         const QString& action, const QString& value)
{
    if (context != postActionContext())
        return false;
    const auto* post = actionablePost(key);
    if (!post)
        return false;
    if (action == QLatin1String("copy")) {
        QGuiApplication::clipboard()->setText(QuotedReplyFormat::stripFallback(post->message));
        return true;
    }
    if (action == QLatin1String("thread") && _rootId.isEmpty()) {
        openThread(key);
        return true;
    }
    if (action == QLatin1String("quote")) {
        auto entry = currentDraft();
        entry.replyToPostId = key;
        updateComposerDraft(entry);
        return true;
    }
    if (!canSend())
        return false;
    auto* backend = _account->backend();
    if (action == QLatin1String("react") || action == QLatin1String("toggleReaction")) {
        const bool toggle = action == QLatin1String("toggleReaction");
        if (value.isEmpty() || (toggle ? post->reactions.find(value) == post->reactions.end()
                                     : !_account->emojiRegistry().resolveByName(value)))
            return false;
        backend->reactToPost(*post, value, toggle ? Backend::ReactionAction::Toggle
                                                 : Backend::ReactionAction::EnsureAdded);
    } else if (action == QLatin1String("link")) {
        const auto link = PostPermalinkService::redirectPermalink(*backend, key);
        if (link.isEmpty()) return false;
        QGuiApplication::clipboard()->setText(link);
    } else if (action == QLatin1String("save")) {
        backend->setPostSaved(key, !backend->isPostFlagged(key));
    } else if (action == QLatin1String("pin")) {
        backend->setPostPinned(key, channelId(), !post->is_pinned);
    } else if (action == QLatin1String("delete") && post->isOwnPost()) {
        backend->deletePost(key);
    } else if (action == QLatin1String("edit") && post->isOwnPost() && !value.trimmed().isEmpty()) {
        // Reuse the same service as the desktop composer. It preserves a
        // quoted fallback; pass all existing attachment IDs, never drop files.
        QList<QString> fileIds;
        for (const auto& file : post->files)
            if (!file.id.isEmpty()) fileIds.append(file.id);
        const QPointer<MobileController> guard(this);
        backend->postCreator().editPost(*post, value, fileIds,
            [guard, key, context](BackendPost* result) {
                if (guard && guard->postActionContext() == context)
                    emit guard->postEditFinished(key, context, result != nullptr);
            });
    } else if (action == QLatin1String("unread")) {
        // Install the visibility gate before the REST/WS response can arrive.
        resetReadCheckpoint();
        _timeline.resetReadObservation(key);
        const auto generation = _readCheckpointGeneration;
        const QPointer<MobileController> guard(this);
        const QPointer<QObject> channelContext(_channelContext);
        _account->following().requestMarkUnread(_account->conversations(), *_channel,
            _rootId, key, post->create_at, _channel->team ? _channel->team->id : QString(),
            [guard, channelContext, generation](bool success) {
                if (!guard || !channelContext)
                    return;
                if (!success && guard->_readCheckpointGeneration == generation) {
                    guard->_timeline.resetReadObservation();
                    guard->setStatus(tr("Could not mark message as unread."));
                }
                guard->refreshUnreadEdge();
            });
    } else {
        return false;
    }
    return true;
}

void MobileController::cancelReferenceNavigation()
{
    if (_account && !_referenceTarget.isEmpty())
        _account->navigation().cancelPendingNavigation();
    _referenceTarget.clear();
}

void MobileController::openPostReference(const QString& key, const QString& target)
{
    if (!_account || target.isEmpty())
        return;
    // Revalidate the target against the current authoritative row, not an
    // arbitrary URL/ID supplied by a recycled QML delegate.
    QVariantMap row;
    if (_channel) {
        const auto* post = actionablePost(key);
        if (!post)
            return;
        row = MobileTimelineModel::postPayload(*post, {}, _account->storage());
    } else if (_collection.mode() != MobileCollectionModel::None) {
        row = _collection.entry(key);
    }
    bool allowed = row.value(QStringLiteral("quote")).toMap().value(QStringLiteral("id")).toString() == target;
    for (const auto& preview : row.value(QStringLiteral("previews")).toList())
        allowed = allowed || preview.toMap().value(QStringLiteral("id")).toString() == target;
    if (!allowed)
        return;
    if (!_account->posts().online()) {
        setStatus(tr("Reconnect to open the referenced message."));
        return;
    }
    cancelReferenceNavigation();
    cancelQueueNavigation();
    _collectionTarget.clear();
    _collectionDraftRoot.clear();
    _collectionRecoveredKey.clear();
    _referenceTarget = target;
    _account->navigation().openPost(target);
}

void MobileController::retryPost(const QString& key)
{
    if (_account && _channel && canSend()) {
        const auto* post = _account->outbox().pendingPost(key);
        if (post && post->channelId == _channel->id && post->rootId == _rootId)
            _account->outbox().retry(key);
    }
}

} // namespace Mattermost
