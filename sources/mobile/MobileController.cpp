// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileController.h"

#include "channel-tree/SidebarItem.h"
#include "channel-tree/FollowingNavigation.h"
#include <QTimer>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QUrl>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QLocale>
#include <QUuid>
#include <QSet>
#include <algorithm>
#include <utility>

#include "backend/AccountManager.h"
#include "backend/AttachmentService.h"
#include "backend/CustomEmojiService.h"
#include "backend/emoji/EmojiInfo.h"
#include "ui/EmojiRaster.h"
#include "backend/emoji/ClassicSmiley.h"
#include "reactions/ReactionUsageTracker.h"
#include "backend/Backend.h"
#include "backend/types/BackendChannelProperties.h"
#include "backend/ConversationsManager.h"
#include "backend/SidebarConversationSearchPolicy.h"
#include "backend/FollowingModel.h"
#include "backend/PostRepository.h"
#include "backend/PostCreateService.h"
#include "backend/PostLengthPolicy.h"
#include "backend/ChannelNamePolicy.h"
#include "backend/ReadReceiptService.h"
#include "application/PostTimeChoice.h"
#include <QVersionNumber>
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "chat-area/outgoing-post/ComposerMarkdown.h"
#include "chat-area/outgoing-post/PollDraftPolicy.h"
#include "chat-area/outgoing-post/VoiceMessageRecorder.h"
#include "chat-area/outgoing-post/VoiceRecordingPolicy.h"
#include <QPermissions>
#include "chat-area/outgoing-post/MentionAutocomplete.h"
#include "widgets/TextCompletionRange.h"
#include "chat-area/post/PostPermalinkService.h"
#include "chat-area/post/PostForwardPolicy.h"
#include "chat-area/post/PostStructuredProjection.h"
#include "Settings.h"
#include "backend/LoginHintProbe.h"
#include "options/MLOptions.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendPoll.h"
#include "backend/types/BackendNewPollData.h"
#include "chat-area/ChannelPostSource.h"
#include "navigation/ViewNavigationSession.h"
#include "navigation/AppNavigationService.h"
#include "navigation/MattermostUrlRouter.h"
#include "navigation/HashtagLink.h"
#include "navigation/ConversationReference.h"
#include <QGuiApplication>
#include <QClipboard>
#include "backend/DraftService.h"
#include "backend/PendingPostService.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/MentionGroupService.h"
#include "backend/ServerUiService.h"
#include "backend/KTalkService.h"
#include <QDesktopServices>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif
#include "graphics/AvatarService.h"
#include "graphics/AvatarImage.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendTeam.h"

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(lcMobileOpen, "mattermost.timeline.mobile", QtWarningMsg)
constexpr int MobileContextPerSide = 10;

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
            {QStringLiteral("animated"), !path.isEmpty() && !EmojiRaster::animationFormat(path).isEmpty()},
            {QStringLiteral("raster"), path.isEmpty() && !emoji.unicodeString.isEmpty()
                ? QUrl(QStringLiteral("image://reaction-glyphs/")
                    + QString::fromLatin1(emoji.unicodeString.toUtf8().toHex())) : QUrl()}};
}
}

MobileController::MobileController(AccountManager& manager)
    : _manager(manager)
    , _queueSources(nullptr, _queueModel, [this] { scheduleQueueRefresh(); },
        [this](const QString&, const BackendUser&) { scheduleAvatarRefresh(); })
    , _unreadFilters(SidebarQueueSources::loadUnreadFilters())
{
    connect(&_profileModel, &UserProfileModel::conversationReady, this,
        [this](const QString& account, const QString& channel) {
            if (bindVisibleAccount(account))
                openChannel(channel);
        });
    connect(this, &MobileController::channelChanged, this, &MobileController::scheduledCountChanged);
    connect(&_quoteModel, &ComposerQuoteModel::changed, this, &MobileController::draftChanged);
    connect(&_threadFollow, &ThreadFollowModel::changed, this, &MobileController::threadFollowChanged);
    connect(&_threadFollow, &ThreadFollowModel::failed, this,
        [this] { setStatus(tr("Could not change thread subscription.")); });
    _voice = new VoiceMessageRecorder(this);
    connect(_voice, &VoiceMessageRecorder::elapsedChanged, this, [this](qint64 elapsed) {
        _voiceElapsed = elapsed;
        emit voiceChanged();
    });
    connect(_voice, &VoiceMessageRecorder::completed, this, [this](const QString& path, const QString& error) {
        const auto context = _voiceContext;
        _voiceContext.clear();
        _voiceElapsed = 0;
        const QPointer<MobileController> guard(this);
        emit voiceChanged();
        if (!guard || context.isEmpty() || !_channel || context != composerContext() || !error.isEmpty()) {
            AttachmentUploadService::removeManagedLocalFile(path);
            if (guard && !context.isEmpty() && context == composerContext() && !error.isEmpty())
                setStatus(error);
            return;
        }
        if (path.isEmpty())
            return;
        auto entry = _draftSession.snapshot();
        entry.attachmentPaths.append(path);
        if (!updateComposerDraft(entry)) {
            AttachmentUploadService::removeManagedLocalFile(path);
            return;
        }
        // Ownership belongs to the original draft, even if a notification
        // switched the active composer.
        if (guard && context == composerContext() && canSend())
            send(_draftSession.snapshot().message, context);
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
    _queueProxy.setSourceModel(&_queueModel);
    _queueProxy.setFilterCaseSensitivity(Qt::CaseInsensitive);
    // A saved login can retry indefinitely offline. Bound the wait for a
    // preferred team without delaying a successful response or a login error.
    _initialTeamWait.setSingleShot(true);
    _initialTeamWait.setInterval(500);
    connect(&_initialTeamWait, &QTimer::timeout, this, &MobileController::synchronizeSidebarTeam);
    connect(MLOptions::instance()->optionObject<bool>(SHOW_UNREAD_IN_COLLAPSED, false),
            &MLOptionObject::changed, this, [this] {
        _sidebarProxy.refreshCollapsedFilter(!_conversationSearch.isEmpty());
    });
    _sidebar.bindActivity(_sidebarModel);
    connect(&_sidebar, &SidebarChannelSources::customEmojiAdded,
            this, &MobileController::accountEmojiChanged, Qt::QueuedConnection);
    const auto catalogChanged = [this](const QString& accountId) {
        if (_visibleAccountIds.contains(accountId))
            scheduleChannels();
    };
    connect(&_sidebar, &SidebarChannelSources::accountRemoved, this, [this] { scheduleChannels(); });
    connect(&_sidebar, &SidebarChannelSources::catalogReady, this,
        [this, catalogChanged](const QString& id) {
            catalogChanged(id);
            scheduleQueueRefresh();
        });
    connect(&_sidebar, &SidebarChannelSources::categoriesChanged, this,
        [this, catalogChanged](const QString& id, const QString&) {
            catalogChanged(id);
            scheduleQueueRefresh();
        });
    connect(&_sidebar, &SidebarChannelSources::channelMutedChanged, this,
        [this](const QString&, const QString&, bool) { scheduleQueueRefresh(); });
    connect(&_sidebar, &SidebarChannelSources::teamMembershipChanged, this,
        [this, catalogChanged](const QString& id, const QString& team) {
            // The stored channel alone does not update the server-owned category
            // membership. Refresh the same scoped snapshot as the desktop.
            _sidebar.refreshTeam(id, team);
            catalogChanged(id);
        });
    connect(&_sidebar, &SidebarChannelSources::teamLeft, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    connect(&_sidebar, &SidebarChannelSources::directConversationsChanged, this,
        [this](const QString& id) {
            if (_visibleAccountIds.contains(id))
                scheduleChannels(ChannelRefresh::Directs);
        });
    connect(&_sidebar, &SidebarChannelSources::conversationSearchChanged, this, catalogChanged);
    // bindActivity updates unread and mention roles on each occurrence.
    // Only a post can change the order of a recent category.
    connect(&_sidebar, &SidebarChannelSources::channelActivityChanged, this,
        [this] { scheduleQueueRefresh(); });
    connect(&_sidebar, &SidebarChannelSources::channelPostActivity, this,
        [this](const QString& id, const QString& channelId) {
            auto* owner = _sidebar.account(id);
            if (!owner || _pendingChannelRefresh == ChannelRefresh::Catalog)
                return;
            const auto rows = _sidebarModel.channelRows().value({id, channelId});
            for (const auto* row : rows) {
                const auto* parent = row->parentNode();
                if (!parent || parent->data(SidebarItem::KindRole).toInt() != SidebarItem::Category)
                    continue;
                const auto* state = owner->conversations().teamState(row->data(SidebarItem::TeamIdRole).toString());
                const auto* category = state ? state->category(parent->data(SidebarItem::IdRole).toString()) : nullptr;
                if (category && category->effectiveSorting() == QLatin1String("recent")) {
                    scheduleChannels();
                    return;
                }
            }
        });
    connect(&_sidebar, &SidebarChannelSources::channelActivityReset, this,
        [this, catalogChanged](const QString& id) {
            catalogChanged(id);
            scheduleQueueRefresh();
        });
    connect(&_sidebar, &SidebarChannelSources::sessionChanged, this, catalogChanged);
    connect(&_sidebar, &SidebarChannelSources::channelChanged, this,
        [catalogChanged](const QString& id, const QString&) { catalogChanged(id); });
    const auto avatarChanged = [this](const QString& id) {
        if (!_visibleAccountIds.contains(id))
            return;
        scheduleAvatarRefresh();
        if (accountId() == id)
            refreshTimelineContent();
    };
    connect(&_sidebar, &SidebarChannelSources::userAvatarChanged, this, avatarChanged);
    connect(&_sidebar, &SidebarChannelSources::profileResolved, this,
        [avatarChanged, catalogChanged](const QString& id) {
            catalogChanged(id);
            avatarChanged(id);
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
    connect(&_manager, &AccountManager::activeViewChanged, &_userGroups, &UserGroupsModel::clear);
    connect(&_manager, &AccountManager::activeViewChanged, this, &MobileController::activeViewChanged);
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
    cancelServerEdit();
    closeChannel();
    closeCollection();
    _queueSources.setAccounts({});
    delete _accountContext;
}

QAbstractItemModel* MobileController::workspace() const { return _manager.workspaceTreeModel(); }
QString MobileController::activeViewId() const { return _manager.activeViewId(); }

void MobileController::restoreWorkspaceSelection()
{
    // ApplicationStartup owns connection restoration. Binding the view must
    // not issue a second explicit restore or override the saved active view.
    bindAccount(_manager.account(_manager.selectedAccountId()));
    recordHistoryLocation();
}

void MobileController::openWorkspace(const QString& viewId, const QString& accountId)
{
    cancelPendingNavigation();
    saveHistoryLocation();
    if (_channel && _channelViewId != viewId)
        closeChannel();
    if (!_manager.activateView(viewId, accountId))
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

QVariantMap MobileController::beginWorkspaceEdit()
{
    _workspaceEdit.reset();
    if (!_manager.invalidCatalog() && !_manager.empty())
        _workspaceEdit = _manager.layout();
    return workspaceEditSnapshot();
}

QVariantMap MobileController::workspaceEditSnapshot() const
{
    if (!_workspaceEdit) return {};
    const auto& draft = *_workspaceEdit;
    QVariantList accounts, profiles, views;
    for (const auto& account : draft.accounts)
        accounts.append(QVariantMap{{"id", account.id}, {"name", account.name},
                                    {"server", account.serverBaseUrl}});
    for (const auto& profile : draft.profiles)
        profiles.append(QVariantMap{{"id", profile.id}, {"name", profile.name},
                                    {"members", profile.accountIds}});
    for (const auto& view : draft.views)
        views.append(QVariantMap{{"id", view.id}, {"name", view.name},
                                 {"profile", view.profileId}, {"members", view.accountIds}});
    return {{"accounts", accounts}, {"profiles", profiles}, {"views", views},
            {"activeView", draft.activeViewId}};
}

QString MobileController::editWorkspace(const QString& action, const QString& id,
                                        const QString& value, int number)
{
    if (!_workspaceEdit) return {};
    auto& draft = *_workspaceEdit;
    if (action == QLatin1String("addProfile")) {
        QString account;
        for (const auto& profile : draft.profiles)
            if (profile.id == id && !profile.accountIds.isEmpty()) account = profile.accountIds.first();
        if (account.isEmpty() && !draft.accounts.isEmpty()) account = draft.accounts.first().id;
        return draft.addProfile(tr("New profile"), account);
    }
    if (action == QLatin1String("addView")) return draft.addView(id, tr("New view"));
    if (action == QLatin1String("renameProfile"))
        for (auto& profile : draft.profiles)
            if (profile.id == id) { profile.name = value; return id; }
    if (action == QLatin1String("renameView"))
        for (auto& view : draft.views)
            if (view.id == id) { view.name = value; return id; }
    if (action == QLatin1String("removeProfile")) draft.removeProfile(id);
    else if (action == QLatin1String("removeView")) draft.removeView(id);
    else if (action == QLatin1String("profileMember")) draft.setProfileMember(id, value, number != 0);
    else if (action == QLatin1String("viewMember")) draft.setViewMember(id, value, number != 0);
    else if (action == QLatin1String("moveProfile")) draft.moveProfile(id, number);
    else if (action == QLatin1String("moveView")) draft.moveView(id, number);
    else if (action == QLatin1String("moveMember")) draft.moveViewMember(id, value, number);
    return {};
}

QString MobileController::saveWorkspaceEdit()
{
    if (!_workspaceEdit) return tr("Workspace catalog is unavailable.");
    QString error;
    if (!_workspaceEdit->validateEdit(&error) || !_manager.applyLayoutEdits(*_workspaceEdit, &error))
        return error.isEmpty() ? tr("Could not save server layout.") : error;
    _workspaceEdit.reset();
    return {};
}

void MobileController::cancelWorkspaceEdit()
{
    _workspaceEdit.reset();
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

QVariantMap MobileController::beginServerEdit(const QString& accountId)
{
    cancelServerEdit();
    _serverEditAccount = _manager.beginAccountEdit(accountId);
    if (!_serverEditAccount)
        return {};
    _serverEditStateConnection = connect(_serverEditAccount.data(), &Account::stateChanged, this,
        [this] {
            // Account::login calls its completion after publishing the new state.
            // An external cancellation does not invoke that completion.
            if (_serverEditBusy && !_serverEditAccount->loginInProgress()) {
                _serverEditOwnsAttempt = false;
                const auto generation = _serverEditGeneration;
                QTimer::singleShot(0, this, [this, generation] {
                    if (generation != _serverEditGeneration || !_serverEditBusy)
                        return;
                    _serverEditBusy = false;
                    emit serverEditChanged();
                    emit serverEditFinished(false, tr("Sign-in cancelled."));
                });
            }
            emit serverEditChanged();
        });
    auto details = serverDetails(accountId);
    details.insert(QStringLiteral("userId"), _serverEditAccount->record()->serverUserId);
    emit serverEditChanged();
    return details;
}

bool MobileController::serverCredentialsEditable() const
{
    return _serverEditAccount && _serverEditAccount->record() && !_serverEditBusy
        && !_serverEditAccount->backend() && !_serverEditAccount->loginInProgress();
}

void MobileController::saveServerEdit(const QString& alias, const QString& server,
                                      const QString& login, const QString& secret, bool tokenMode)
{
    if (_serverEditBusy)
        return;
    auto* owner = _serverEditAccount.data();
    if (!owner || _manager.beginAccountEdit(owner->id()) != owner) {
        emit serverEditFinished(false, tr("This account is no longer available."));
        return;
    }
    const auto record = *owner->record();
    const auto name = alias.trimmed().isEmpty() ? record.name : alias.trimmed();
    BackendLoginData credentials;
    credentials.domain = server.trimmed();
    credentials.username = login.trimmed();
    const bool serverChanged = credentials.domain != record.serverBaseUrl;
    const bool loginChanged = credentials.username != record.loginName;
    if (!serverChanged && !loginChanged && secret.isEmpty()) {
        // An alias-only change never starts authentication or replaces credentials.
        if (name != record.name)
            _manager.saveAccountAlias(owner->id(), name);
        emit serverEditFinished(true, {});
        return;
    }
    if (owner->backend()) {
        emit serverEditFinished(false, tr("Disconnect to change server URL or credentials"));
        return;
    }
    if (owner->loginInProgress()) {
        emit serverEditFinished(false, tr("A connection attempt is already in progress. Please wait or disconnect first."));
        return;
    }
    if (secret.isEmpty()) {
        emit serverEditFinished(false, tr("Enter your password or access token to verify the changed login settings."));
        return;
    }
    if (tokenMode)
        credentials.token = secret.trimmed();
    else
        credentials.password = secret;
    switch (Account::validateCredentials(credentials)) {
    case Account::CredentialError::InvalidServer:
        emit serverEditFinished(false, tr("Enter a valid http:// or https:// server URL."));
        return;
    case Account::CredentialError::MissingCredentials:
        emit serverEditFinished(false, tr("Enter your username and password or access token."));
        return;
    case Account::CredentialError::None:
        break;
    }

    const auto generation = ++_serverEditGeneration;
    _serverEditBusy = true;
    _serverEditOwnsAttempt = true;
    emit serverEditChanged();
    const QPointer<MobileController> guard(this);
    const QPointer<Account> attempt(owner);
    owner->login(credentials, name, [guard, attempt, generation](bool accepted, const QString& duplicate) {
        if (!guard || !attempt || generation != guard->_serverEditGeneration)
            return;
        guard->_serverEditBusy = false;
        guard->_serverEditOwnsAttempt = false;
        emit guard->serverEditChanged();
        const auto failure = attempt->lastLoginFailure();
        emit guard->serverEditFinished(accepted, accepted ? QString()
            : !duplicate.isEmpty() ? tr("These credentials belong to another configured account.")
            : failure.summary.isEmpty() ? tr("Login failed.") : failure.summary);
    }, Account::TokenPersistence::BestEffort, serverChanged);
}

void MobileController::cancelServerEdit()
{
    ++_serverEditGeneration;
    disconnect(_serverEditStateConnection);
    const auto owner = _serverEditAccount;
    const bool cancelAttempt = _serverEditOwnsAttempt;
    _serverEditAccount.clear();
    _serverEditOwnsAttempt = false;
    _serverEditBusy = false;
    if (cancelAttempt && owner)
        owner->cancelLogin();
    emit serverEditChanged();
}

bool MobileController::hasAccounts() const { return !_manager.empty(); }
QString MobileController::accountId() const { return _account ? _account->id() : QString(); }
QString MobileController::channelId() const { return _channel ? _channel->id : QString(); }
QString MobileController::channelTitle() const
{
    return _channel && _account ? conversationTitle(*_channel, _rootId) : QString{};
}

QString MobileController::conversationTitle(const BackendChannel& channel, const QString& rootId)
{
    const QString title = channel.type == BackendChannel::directChannel
        ? channel.storage.getUserDisplayNameByUserId(channel.name)
        : (channel.display_name.isEmpty() ? channel.name : channel.display_name);
    return rootId.isEmpty() ? title : tr("Thread · %1").arg(title);
}
QString MobileController::channelProfileId() const
{
    return _channel && _rootId.isEmpty() && _channel->type == BackendChannel::directChannel
        ? _channel->name : QString();
}

bool MobileController::personalConversation() const
{
    return _account && _channel && _rootId.isEmpty() && _account->storage()->loginUser
        && _account->storage()->getDirectChannelByUserId(_account->storage()->loginUser->id) == _channel.data();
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
        {"account", accountId()}, {"team", _channel->team ? _channel->team->id : QString()}, {"channel", channelId()},
        {"displayName", _channel->display_name}, {"topic", _channel->header}, {"purpose", _channel->purpose},
        {"teamChannel", teamChannel},
        {"canEdit", canSend() && teamChannel && _rootId.isEmpty()}, {"canLeave", canSend() && teamChannel && _rootId.isEmpty()},
        {"canFavorite", canSend() && !team.isEmpty() && _rootId.isEmpty()},
        {"canConvert", canSend() && _rootId.isEmpty() && _channel->type == BackendChannel::groupChannel},
        {"favorite", !team.isEmpty() && _account->conversations().isChannelFavorite(*_channel, team)}};
}

void MobileController::requestChannelPropertiesPermission(const QString& account, const QString& team,
                                                          const QString& channel, const QString& request)
{
    const auto details = sidebarConversationState(account, team, channel);
    auto* owner = _sidebar.account(account);
    if (!owner || !details.value("canEdit").toBool()) {
        emit channelPropertiesPermissionReceived(account, channel, request, false);
        return;
    }
    auto* target = owner->storage()->getChannelById(channel);
    auto* session = owner->backend();
    const QPointer<MobileController> guard(this);
    const QPointer<Account> accountGuard(owner);
    const QPointer<Backend> sessionGuard(session);
    const auto view = _manager.activeViewId();
    session->canEditChannelProperties(*target,
        [guard, accountGuard, sessionGuard, view, account, team, channel, request](bool allowed) {
            if (!guard || !guard->sidebarRequestCurrent(accountGuard.data(), sessionGuard.data(), view))
                return;
            const auto current = guard->sidebarConversationState(account, team, channel);
            emit guard->channelPropertiesPermissionReceived(account, channel, request,
                allowed && current.value("canEdit").toBool());
        });
}

void MobileController::saveChannelProperties(const QString& account, const QString& team, const QString& channel,
    const QString& request, const QVariantMap& original, const QVariantMap& edited)
{
    const auto details = sidebarConversationState(account, team, channel);
    auto* owner = _sidebar.account(account);
    if (!owner || !details.value("canEdit").toBool()) {
        emit channelPropertiesFinished(account, channel, request, false, tr("Conversation is no longer available."));
        return;
    }
    auto* target = owner->storage()->getChannelById(channel);
    auto* session = owner->backend();
    // Keep fields the user did not edit at their current canonical value.
    const auto field = [&original, &edited](const QString& key, const QString& current) {
        return original.value(key) == edited.value(key) ? current : edited.value(key).toString();
    };
    const BackendChannelProperties properties{
        field(QStringLiteral("displayName"), target->display_name),
        field(QStringLiteral("topic"), target->header),
        field(QStringLiteral("purpose"), target->purpose)};
    const QPointer<MobileController> guard(this);
    const QPointer<Account> accountGuard(owner);
    const QPointer<Backend> sessionGuard(session);
    const auto view = _manager.activeViewId();
    session->editChannelProperties(*target, properties,
        [guard, accountGuard, sessionGuard, view, account, channel, request](bool ok, const QString& error) {
            if (guard && guard->sidebarRequestCurrent(accountGuard.data(), sessionGuard.data(), view))
                emit guard->channelPropertiesFinished(account, channel, request, ok, error);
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
            if (!guard || !guard->conversationRequestCurrent(session.data(), context))
                return;
            const auto error = success ? QString() : guard->tr("Could not update Favorites.");
            if (request.isEmpty()) {
                if (!success) guard->setConversationNotice(error);
                emit guard->channelChanged();
            } else {
                emit guard->channelActionFinished(context, request, success, error);
            }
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
            if (!guard || !guard->conversationRequestCurrent(session.data(), context))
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
            if (guard && guard->conversationRequestCurrent(session.data(), context))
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
        if (!guard || !guard->conversationRequestCurrent(session.data(), context)) return;
        emit guard->channelActionFinished(context, request, success, error);
        if (success && guard && guard->conversationRequestCurrent(session.data(), context)) {
            // Close the current presentation after the confirmed response;
            // the common WebSocket/catalog reconciliation owns membership.
            guard->closeChannel();
        }
    });
}

void MobileController::toggleChannelMuted()
{
    if (canSend() && _rootId.isEmpty())
        _account->conversations().setChannelMuted(*_channel, !channelMuted());
}

bool MobileController::canToggleThreadFollowing() const
{
    return canSend() && _threadFollow.canToggle();
}

void MobileController::bindThreadFollow()
{
    if (!canSend() || _rootId.isEmpty() || !_channelContext) {
        _threadFollow.clear();
        return;
    }
    _threadFollow.bind(_account->backend(),
        ThreadFollowModel::teamFor(*_account, *_channel, _rootId, _composerTeamContext), _rootId);
}

void MobileController::toggleThreadFollowing()
{
    if (canSend())
        _threadFollow.toggle();
}

void MobileController::preparePostThreadFollow(const QString& key, const QString& context)
{
    const auto* post = canSend() && context == postActionContext() ? actionablePost(key) : nullptr;
    if (!post) {
        closePostThreadFollow();
        return;
    }
    const auto root = post->root_id.isEmpty() ? post->id : post->root_id;
    _postThreadFollowKey = key;
    _postThreadFollow.bind(_account->backend(),
        ThreadFollowModel::teamFor(*_account, *_channel, root, _composerTeamContext), root);
}

bool MobileController::togglePostThreadFollow(const QString& key, const QString& context)
{
    if (!canSend() || context != postActionContext() || key != _postThreadFollowKey
        || !actionablePost(key) || !_postThreadFollow.canToggle())
        return false;
    _postThreadFollow.toggle();
    return true;
}

void MobileController::closePostThreadFollow()
{
    _postThreadFollowKey.clear();
    _postThreadFollow.clear();
}

void MobileController::copyChannelReference()
{
    if (canCopyChannelReference())
        QGuiApplication::clipboard()->setText(
            ConversationReference::copyText(*_account->backend(), *_channel));
}

void MobileController::copyChannelLink()
{
    if (!canSend())
        return;
    const auto link = ConversationReference::destinationWebUrl(
        *_account->backend(), *_channel, _composerTeamContext, _rootId);
    if (!link.isEmpty())
        QGuiApplication::clipboard()->setText(link);
}

void MobileController::searchConversation()
{
    if (_channel && _account) {
        openCollectionWithTerms(MobileCollectionModel::Search, ConversationReference::searchTerms(*_channel));
        emit scopedSearchInputRequested();
    }
}

QVariantMap MobileController::conversationMenuState() const
{
    if (!_channel || !_account)
        return {};
    const bool thread = !_rootId.isEmpty();
    const bool direct = _channel->type == BackendChannel::directChannel;
    const bool group = _channel->type == BackendChannel::groupChannel;
    const bool teamChannel = _channel->type == BackendChannel::publicChannel
        || _channel->type == BackendChannel::privateChannel;
    const auto team = _channel->team ? _channel->team->id : _composerTeamContext;
    const auto* state = _account->conversations().teamState(team);
    const auto* category = state ? state->categoryForChannel(channelId()) : nullptr;
    return {{"context", postActionContext()}, {"direct", direct}, {"group", group}, {"teamChannel", teamChannel},
        {"copyLink", canSend() && !ConversationReference::destinationWebUrl(*_account->backend(),
            *_channel, team, _rootId).isEmpty()},
        {"favorite", !thread && !favoriteTeamContext().isEmpty()},
        {"isFavorite", !thread && !favoriteTeamContext().isEmpty()
            && _account->conversations().isChannelFavorite(*_channel, favoriteTeamContext())},
        {"categoryTarget", QVariantMap{{"account", accountId()}, {"team", team},
            {"channel", channelId()}, {"label", channelTitle()},
            {"canHide", !thread && _account->conversations().canHideDirectConversation(*_channel)}}},
        {"categories", !thread && (state || !sidebarCategoryTeams(accountId(), channelId()).isEmpty())},
        {"customCategory", !thread && category && category->isCustom()},
        {"poll", !team.isEmpty() && _account->storage()->getTeamById(team)}};
}

void MobileController::scheduleAvatarRefresh()
{
    // A profile batch can resolve many peers in one turn. Each revision
    // re-evaluates the image bindings of every visible delegate.
    if (_avatarRefreshScheduled)
        return;
    _avatarRefreshScheduled = true;
    QTimer::singleShot(0, this, [this] {
        _avatarRefreshScheduled = false;
        ++_avatarRevision;
        emit avatarsChanged();
    });
}

void MobileController::refreshTimelineContent()
{
    if (_channelTimeline.source()) _channelTimeline.contentChanged();
    if (_threadTimeline.source()) _threadTimeline.contentChanged();
}

void MobileController::refreshUnreadEdge()
{
    if (!_account || !_channel)
        return;
    const auto refresh = [this](MobileTimelineModel& model, const QString& root) {
        if (!model.source())
            return;
        const auto* entry = _account->following().findEntry(_channel->id, root);
        const quint64 count = root.isEmpty()
            ? _account->conversations().channelUnreadSpan(*_channel, true)
            : quint64(entry ? qMax(0, entry->unreadReplies) : 0);
        model.setUnreadState(count, entry ? entry->firstUnreadPostId : QString(),
            entry && entry->hasLocalProgress() ? entry->readThroughPostId : QString(),
            root.isEmpty() ? _account->conversations().readRoots(_channel->id) : QHash<QString, quint64>{});
    };
    refresh(_channelTimeline, {});
    refresh(_threadTimeline, _rootId);
}

QString MobileController::server() const
{
    return _account && _account->record() ? _account->record()->serverBaseUrl : QString();
}
QString MobileController::loginHint() const
{
    return _loginHint.isEmpty() ? LoginHintProbe::genericHint() : _loginHint;
}
void MobileController::clearLoginHint()
{
    if (_loginHintProbe) _loginHintProbe->cancel();
    _loginHint.clear();
    emit loginHintChanged();
}
void MobileController::requestLoginHint(const QString& server)
{
    if (!_loginHintProbe) _loginHintProbe = new LoginHintProbe(this);
    _loginHintProbe->request(server, [this](const QString& hint) {
        _loginHint = hint;
        emit loginHintChanged();
    });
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

bool MobileController::openUserProfile(const QString& account, const QString& user)
{
    auto* owner = _visibleAccountIds.contains(account) ? _manager.account(account) : nullptr;
    if (!owner || user.isEmpty())
        return false;
    _profileModel.open(*owner, user);
    return true;
}

bool MobileController::copyProfileUsername(const QString& account, const QString& user)
{
    const auto* owner = _profileModel.account();
    const auto* profile = _profileModel.user();
    if (!owner || owner->id() != account || !profile || profile->id != user || profile->username.isEmpty())
        return false;
    QGuiApplication::clipboard()->setText(QLatin1Char('@') + profile->username);
    return true;
}

QVariantMap MobileController::mentionGroups(const QString& channelId, quint64 revision) const
{
    Q_UNUSED(revision);
    QVariantMap result;
    const auto* channel = _account ? _account->storage()->getChannelById(channelId) : nullptr;
    if (!channel || !channel->team || !_account->backend())
        return result;
    const auto groups = MentionGroupService::instance(*_account->backend()).mentionIds(channel->team->id);
    for (auto it = groups.cbegin(); it != groups.cend(); ++it)
        result.insert(it.key(), it.value());
    return result;
}

QString MobileController::mentionTeamName(const QString& channelId) const
{
    const auto* channel = _account ? _account->storage()->getChannelById(channelId) : nullptr;
    return channel && channel->team ? channel->team->name : QString();
}

void MobileController::openMentionLink(const QString& channelId, const QString& link)
{
    if (!_account)
        return;
    const auto* channel = _account->storage()->getChannelById(channelId);
    if (!channel || (_channel && _channel != channel)
        || (!_channel && _collection.mode() == MobileCollectionModel::None))
        return;
    QUrl url(link, QUrl::StrictMode);
    const auto route = MattermostUrlRouter::classify(url, QUrl(_account->storage()->serverEndpoint()));
    if (route.kind == MattermostUrlRoute::Kind::Channel
        || route.kind == MattermostUrlRoute::Kind::Post) {
        if (route.kind == MattermostUrlRoute::Kind::Channel && route.teamName.isEmpty()
            && _channel == channel && !channel->team) {
            if (const auto* team = _account->storage()->getTeamById(_composerTeamContext))
                url = QUrl(MattermostUrlRouter::conversationPath(route.kind, team->name, route.target));
        }
        cancelPendingNavigation();
        _pendingNavigation = {NavigationTarget::Link, {}, {}};
        _account->navigation().openUrl(url);
        return;
    }
    // Only ordinary HTTP(S) destinations can leave the app. Internal
    // mentions and malformed or unsupported schemes never reach the OS.
    if (url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty()
        && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"))) {
        QDesktopServices::openUrl(url);
        return;
    }
    const auto value = url.path().mid(1);
    if (!url.isValid() || !url.host().isEmpty() || !url.path().startsWith(QLatin1Char('/'))
        || value.isEmpty() || value.contains(QLatin1Char('/')) || url.hasQuery() || url.hasFragment())
        return;
    auto* session = _account->backend();
    if (url.scheme() == QLatin1String("mattermost-group")) {
        if (!session || !channel->team || _manager.isRetiring(session))
            return;
        const auto* group = MentionGroupService::instance(*session).groupById(channel->team->id, value);
        if (group && _userGroups.openMention(*_account, *group))
            emit mentionGroupRequested();
        return;
    }
    if (url.scheme() != QLatin1String("mattermost-user"))
        return;
    if (!session || _manager.isRetiring(session)) {
        for (const auto& entry : _account->storage()->getAllUsers()) {
            const auto& user = entry.second;
            if (user.username.compare(value, Qt::CaseInsensitive) == 0) {
                emit mentionProfileRequested(accountId(), user.id);
                break;
            }
        }
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> transport(session);
    const auto generation = _navigationGeneration;
    UserProfileService::instance(*session).ensureUserByUsername(value,
        [guard, transport, generation](const BackendUser* user) {
            if (guard && transport && user && guard->_account
                && guard->_account->backend() == transport.data()
                && guard->_navigationGeneration == generation
                && !guard->_manager.isRetiring(transport.data()))
                emit guard->mentionProfileRequested(guard->accountId(), user->id);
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

bool MobileController::callsSupported() const
{
    return _account && _account->backend() && _account->backend()->callsSupported();
}

void MobileController::checkCallsSupport()
{
    if (canSend())
        _account->backend()->checkCallsSupport();
}

bool MobileController::canSend() const
{
    return _channel && _account && _account->backend()
        && _account->state() == AccountConnectionState::Connected
        && !_manager.isRetiring(_account->backend());
}

bool MobileController::ktalkAvailable() const
{
    const auto* session = _account ? _account->backend() : nullptr;
    const auto* service = session ? session->findChild<KTalkService*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
    return service && service->isAvailable();
}

bool MobileController::startKTalk(const QString& context, bool callEveryone)
{
    if (!canSend() || !ktalkAvailable() || voiceBusy() || context != composerContext())
        return false;
    const QPointer<Backend> session(_account->backend());
    const QPointer<MobileController> guard(this);
    const auto navigation = postActionContext();
    KTalkService::instance(*session).startMeeting(channelId(), _rootId, callEveryone,
        [guard, session, navigation](const QString& error, const QUrl& url) {
            if (!guard || !session || !guard->conversationRequestCurrent(session, navigation)
                || guard->_manager.isRetiring(session.data()))
                return;
            if (!error.isEmpty())
                guard->setStatus(error);
            else if (guard->_applicationActive)
                guard->openKTalkMeeting(url);
        });
    return true;
}

void MobileController::openKTalkMeeting(const QUrl& url)
{
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")))
        return;
#ifdef Q_OS_ANDROID
    const bool opened = QJniObject::callStaticMethod<jboolean>(
        "io/github/ri0n/matterleast/MatterLeastActivity", "openKTalkMeeting",
        "(Landroid/content/Context;Ljava/lang/String;)Z",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(url.toString(QUrl::FullyEncoded)).object<jstring>());
    if (opened)
        return;
#endif
    if (!QDesktopServices::openUrl(url))
        setStatus(tr("Could not open the KTalk meeting."));
}

bool MobileController::conversationRequestCurrent(const Backend* session, const QString& context) const
{
    return session && _account && _account->backend() == session && postActionContext() == context;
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
    openNotificationTarget(target);
}

void MobileController::openNotificationTarget(const NotificationTarget& target)
{
    if (!_applicationActive)
        return;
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
    cancelPendingNavigation();
    _pendingNavigation = {NavigationTarget::Post, target.postId, {}};
    _account->navigation().openPost(target.postId);
}

void MobileController::setStatus(const QString& status, bool busy, const QString& details)
{
    if (_status == status && _busy == busy && _statusDetails == details)
        return;
    _status = status;
    _statusDetails = details;
    _busy = busy;
    emit statusChanged();
}

void MobileController::login(const QString& address, const QString& user, const QString& secret,
                             bool personalAccessToken)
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
    if (personalAccessToken)
        credentials.token = secret.trimmed();
    else
        credentials.password = secret;
    switch (Account::validateCredentials(credentials)) {
    case Account::CredentialError::InvalidServer:
        setStatus(tr("Enter a valid http:// or https:// server URL."));
        return;
    case Account::CredentialError::MissingCredentials:
        setStatus(personalAccessToken ? tr("Enter your username and personal access token.")
                                      : tr("Enter your username and password."));
        return;
    case Account::CredentialError::None:
        break;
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
        const auto failure = attempt->lastLoginFailure();
        if (!ok)
            manager.discardUnconfiguredAccount(attempt.data());
        if (selected.isEmpty()) {
            guard->setStatus(failure.summary.isEmpty() ? tr("Sign-in failed.") : failure.summary,
                             false, failure.details);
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
    _profileModel.clear();
    closeChannel();
    closeCollection();
    delete _accountContext;
    _accountContext = nullptr;
    _account = account;
    _composerTeamContext.clear();
    _initialTeamWait.stop();
    if (account && account->storage()->teams.empty())
        _initialTeamWait.start();
    ++_emojiRevision;
    if (account) {
        account->navigation().setContextFetchPerSide(MobileContextPerSide);
        _accountContext = new QObject(this);
        connect(&account->emojiRegistry(), &EmojiRegistry::customEmojiAdded, _accountContext,
                [this] { ++_emojiRevision; emit emojisChanged(); });
        connect(&account->navigation(), &AppNavigationService::channelRequested, _accountContext,
            [this](const QString& channel, const QString& post, const QString& root,
                   const QStringList& ids, bool oldest, bool newest, bool) {
                if (!_account)
                    return;
                const auto target = _pendingNavigation;
                if (target.kind == NavigationTarget::None)
                    return;
                if (target.kind == NavigationTarget::Link && !target.id.isEmpty()
                    && (target.id != channel || !root.isEmpty() || !post.isEmpty()))
                    return;
                if (target.kind == NavigationTarget::Queue && target.id != channel) {
                    clearPendingNavigation();
                    setStatus(tr("This conversation is no longer available."));
                    return;
                }
                if (target.kind != NavigationTarget::Link && target.kind != NavigationTarget::Queue
                    && target.id != post)
                    return;
                clearPendingNavigation();
                if (target.kind == NavigationTarget::Draft) {
                    openConversation(channel, target.id);
                    if (channelId() == channel && _rootId == target.id && !target.recoveredKey.isEmpty())
                        activateRecoveredDraft(target.recoveredKey);
                    return;
                }
                openConversation(channel, root, post.isEmpty()
                    ? target.position : EntryPosition::NewVisit);
                if (target.kind == NavigationTarget::Queue
                    && (channelId() != channel || _rootId != root))
                    setStatus(tr("This conversation is no longer available."));
                if (post.isEmpty() || channelId() != channel || _rootId != root || !activeTimeline().source())
                    return;
                cancelViewportRestore();
                const NavigationTabsModel::ViewportAnchor anchor{post, false, 0};
                auto* source = activeTimeline().source();
                if (restoreChannelContext(anchor, ids, oldest, newest))
                    return;
                source->ensurePostIndex(post);
                restoreViewportBookmark(anchor);
            });
        connect(&account->navigation(), &AppNavigationService::navigationFailed, _accountContext,
            [this](const QString& reason) {
                if (_pendingNavigation.kind == NavigationTarget::Link
                    || _pendingNavigation.kind == NavigationTarget::Post
                    || _pendingNavigation.kind == NavigationTarget::Queue) {
                    clearPendingNavigation();
                    setStatus(reason);
                }
            });
        // Catalog synchronization and delayed keychain loading can emit
        // only draftsChanged(), without a per-conversation signal.
        connect(&account->drafts(), &DraftService::draftsChanged, _accountContext,
                [this] {
                    if (_channel && !_draftSession.updating()) {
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
            cancelPendingNavigation();
            closePostThreadFollow();
            bindServerUi();
            bindThreadFollow();
            resetReadCheckpoint();
            if (session) {
                // Both live sources must recover after transport replacement.
                for (auto* model : {&_channelTimeline, &_threadTimeline}) {
                    if (!model->source()) continue;
                    model->retryDemand();
                    model->resetReadObservation({}, true);
                }
                refreshUnreadEdge();
                if (activeTimeline().source())
                    activeTimeline().source()->authoritativeSource()->setTypingRequested(_applicationActive);
                if (const auto anchor = activeTimeline().pendingViewportBookmark())
                    restoreViewportBookmark(*anchor);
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
            scheduleQueueRefresh();
            scheduleChannels();
        });
        connect(account, &QObject::destroyed, _accountContext, [this] {
            closeChannel(false);
            closeCollection();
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

void MobileController::scheduleChannels(ChannelRefresh scope)
{
    if (_pendingChannelRefresh != ChannelRefresh::None) {
        if (scope == ChannelRefresh::Catalog)
            _pendingChannelRefresh = scope;
        return;
    }
    _pendingChannelRefresh = scope;
    QTimer::singleShot(0, this, [this] {
        const auto pending = std::exchange(_pendingChannelRefresh, ChannelRefresh::None);
        if (pending == ChannelRefresh::Catalog || !_conversationSearch.isEmpty())
            refreshChannels();
        else if (_sharedConversations)
            refreshMergedDirects();
        else if (_visibleAccountIds.size() == 1)
            _sidebar.reconcileDirectCategories(_visibleAccountIds.first(), _sidebarModel, _channel.data());
    });
}

void MobileSidebarProxy::selectTeam(const TeamKey& team, bool waitingForTeam)
{
    if (_selectedTeam == team && _waitingForTeam == waitingForTeam)
        return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    _selectedTeam = team;
    _waitingForTeam = waitingForTeam;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(Direction::Rows);
#else
    invalidateFilter();
#endif
}

void MobileSidebarProxy::refreshCollapsedFilter(bool searchActive)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    _searchActive = searchActive;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(Direction::Rows);
#else
    invalidateFilter();
#endif
}

bool MobileSidebarProxy::filterAcceptsRow(int row, const QModelIndex& parent) const
{
    if (_waitingForTeam && !parent.isValid())
        return false;
    const auto index = sourceModel()->index(row, 0, parent);
    if (index.data(SidebarItem::ConversationSearchExcludedRole).toBool())
        return false;
    const int kind = index.data(SidebarItem::KindRole).toInt();
    if (kind == SidebarItem::Channel && !_searchActive
        && parent.data(SidebarItem::KindRole).toInt() == SidebarItem::Category
        && parent.data(SidebarItem::CategoryCollapsedRole).toBool()
        && MLOptions::instance()->value<bool>(SHOW_UNREAD_IN_COLLAPSED, false)
        && !index.data(SidebarItem::UnreadRole).toBool()
        && !index.data(SidebarItem::MentionedRole).toBool())
        return false;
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
    return sidebarTeamTitleForKey(_sidebarProxy.selectedTeam());
}

QString MobileController::sidebarTeamTitleForKey(const MobileSidebarProxy::TeamKey& key) const
{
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
    bool waitingForTeam = false;
    if (!keys.contains(desired)) {
        const auto current = _sidebarProxy.selectedTeam();
        if (current.first == accountId() && keys.contains(current))
            desired = current;
        else {
            const auto first = std::find_if(keys.cbegin(), keys.cend(), [this](const auto& key) {
                return key.first == accountId();
            });
            // Accounts authenticate in parallel. Don't briefly display the
            // fastest server's team and shared DMs above the selected page.
            // A failed login emits stateChanged and enables fallback again.
            if (first != keys.cend()) {
                desired = *first;
            } else {
                const auto* session = _account ? _account->backend() : nullptr;
                waitingForTeam = _initialTeamWait.isActive() && _visibleAccountIds.size() > 1
                    && !keys.contains(current) && _account && (_account->loginInProgress()
                        || (session && !session->accountCatalogReady()));
                desired = keys.isEmpty() || waitingForTeam ? MobileSidebarProxy::TeamKey{} : keys.first();
            }
        }
    }
    if (!desired.first.isEmpty())
        _initialTeamWait.stop();
    const bool changed = _sidebarProxy.selectedTeam() != desired;
    _sidebarProxy.selectTeam(desired, waitingForTeam);
    if (desired.first == accountId() && !_channel)
        _composerTeamContext = desired.second;
    // Quick cancels a tap or drag on a team change. An identical snapshot
    // must leave that interaction and the current TreeView root alone.
    const auto root = sidebarTeamRootIndex();
    const auto title = sidebarTeamTitle();
    const int position = keys.indexOf(desired) + 1;
    if (!changed && _announcedTeamRoot == root && _announcedTeamTitle == title
        && _announcedTeamCount == keys.size() && _announcedTeamPosition == position)
        return;
    _announcedTeamRoot = root;
    _announcedTeamTitle = title;
    _announcedTeamCount = keys.size();
    _announcedTeamPosition = position;
    emit sidebarTeamChanged();
}

int MobileController::adjacentSidebarTeamIndex(const QList<MobileSidebarProxy::TeamKey>& keys, bool forward) const
{
    const int current = keys.indexOf(_sidebarProxy.selectedTeam());
    return keys.size() < 2 || current < 0 ? -1
        : (current + (forward ? 1 : keys.size() - 1)) % keys.size();
}

QString MobileController::sidebarTeamSwipeTitle(bool forward) const
{
    const auto keys = sidebarTeamKeys();
    const int target = adjacentSidebarTeamIndex(keys, forward);
    if (target < 0)
        return {};
    const auto title = sidebarTeamTitleForKey(keys.at(target));
    return title.isEmpty() ? title
        : title + QStringLiteral("  ·  %1/%2").arg(target + 1).arg(keys.size());
}

bool MobileController::switchSidebarTeam(bool forward)
{
    if (!_account || _channel || _collection.mode() != MobileCollectionModel::None
        || _queueMode != 0 || busy() || voiceBusy() || importingFiles())
        return false;
    const auto keys = sidebarTeamKeys();
    const int index = adjacentSidebarTeamIndex(keys, forward);
    if (index < 0)
        return false;
    const auto target = keys.at(index);
    return selectSidebarTeam(target.first, target.second);
}

QVariantList MobileController::sidebarTeamChoices() const
{
    QVariantList result;
    for (const auto& key : sidebarTeamKeys()) {
        result.append(QVariantMap{{"account", key.first}, {"team", key.second},
            {"title", sidebarTeamTitleForKey(key)}, {"selected", key == _sidebarProxy.selectedTeam()}});
    }
    return result;
}

bool MobileController::selectSidebarTeam(const QString& account, const QString& team)
{
    if (!_account || _channel || _collection.mode() != MobileCollectionModel::None
        || _queueMode != 0 || busy() || voiceBusy() || importingFiles())
        return false;
    const MobileSidebarProxy::TeamKey target{account, team};
    if (!sidebarTeamKeys().contains(target) || target == _sidebarProxy.selectedTeam())
        return false;
    cancelPendingNavigation();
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
    if (_queueMode != 0)
        return {};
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
    synchronizeSidebarTeam();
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
    if (_queueSources.accounts() != accounts) {
        _queueSources.setAccounts(accounts);
        scheduleQueueRefresh();
    }
    if (desired != _visibleAccountIds) {
        const auto previous = _sidebarModel.teamRows().keys();
        for (const auto& key : previous) {
            if (desired.contains(key.first))
                continue;
            // The node detaches itself, including when its parent is the invisible root.
            delete _sidebarModel.teamRows().value(key);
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

void MobileController::refreshMergedDirects()
{
    bool alphabetical = false;
    for (const auto& view : _manager.layout().views) {
        if (view.id == _manager.activeViewId()) {
            alphabetical = view.directMessagesSorting == QLatin1String("alpha");
            break;
        }
    }
    _sidebar.reconcileMerged(*_sharedConversations, _visibleAccountIds, alphabetical, _channel.data());
}

void MobileController::refreshChannels()
{
    const bool wasEmpty = sidebarEmpty();
    syncVisibleAccounts();
    if (_visibleAccountIds.isEmpty()) {
        if (!wasEmpty)
            emit channelsChanged();
        return;
    }
    const auto previous = _sidebarModel.teamRows().keys();
    for (const auto& key : previous) {
        auto* owner = _sidebar.account(key.first);
        const auto* team = owner ? owner->storage()->getTeamById(key.second) : nullptr;
        if (team && !team->delete_at)
            continue;
        delete _sidebarModel.teamRows().value(key);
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
                 {SidebarItem::RecentMentionsDestination, tr("Recent Mentions")}}, &_manager);
        }
    }
    for (auto* team : _sidebarModel.teamRows())
        team->setData(SidebarItem::CategoryCollapsedRole,
            SidebarChannelSources::branchCollapsed(&_manager, *team));
    for (const auto& id : _visibleAccountIds)
        if (auto* root = sidebarAccountRoot(_sidebarModel, id))
            root->setData(SidebarItem::CategoryCollapsedRole,
                SidebarChannelSources::branchCollapsed(&_manager, *root));
    if (_sharedConversations) {
        _sharedConversations->setData(SidebarItem::CategoryCollapsedRole,
            SidebarChannelSources::branchCollapsed(&_manager, *_sharedConversations));
        refreshMergedDirects();
    }

    // The shared directory projection admits old DM/GM matches beyond the
    // normal sidebar limit. Like Widgets, also filter every visible occurrence
    // (ordinary channels, favorites, custom categories and local destinations).
    // Keep team/account roots addressable for Quick's selected-team rootIndex.
    const bool searching = !_conversationSearch.isEmpty();
    const auto filterRows = [&](auto&& self, SidebarTreeNode& row) -> bool {
        const auto kind = row.data(SidebarItem::KindRole).toInt();
        bool matches = !searching;
        if (kind == SidebarItem::Channel) {
            if (searching) {
                const auto* owner = _sidebar.account(row.data(SidebarItem::AccountIdRole).toString());
                const auto* channel = owner
                    ? owner->storage()->getChannelById(row.data(SidebarItem::IdRole).toString()) : nullptr;
                const auto* user = channel && channel->type == BackendChannel::directChannel
                    ? owner->storage()->getUserById(channel->name) : nullptr;
                matches = matchesConversationSearch(_conversationSearch, row.text(),
                    user ? user->getDisplayName() : QString(),
                    user ? user->username : QString(), user ? user->email : QString());
            }
        } else if (kind == SidebarItem::VirtualDestination) {
            matches = !searching || row.text().contains(_conversationSearch, Qt::CaseInsensitive);
        } else {
            for (int i = 0; i < row.childCount(); ++i)
                matches = self(self, *row.childNode(i)) || matches;
            if (kind == SidebarItem::Team || kind == SidebarItem::AccountRoot)
                matches = true;
        }
        row.setData(SidebarItem::ConversationSearchExcludedRole, !matches);
        return matches;
    };
    for (int i = 0; i < _sidebarModel.rootNode()->childCount(); ++i)
        filterRows(filterRows, *_sidebarModel.rootNode()->childNode(i));

    if (MLOptions::instance()->value<bool>(SHOW_UNREAD_IN_COLLAPSED, false))
        _sidebarProxy.refreshCollapsedFilter(!_conversationSearch.isEmpty());
    synchronizeSidebarTeam();
    if (wasEmpty != sidebarEmpty())
        emit channelsChanged();
}

void MobileController::setConversationSearch(const QString& term)
{
    const auto normalized = term.trimmed();
    // Activity only filters existing labels. Keep directory search and unread counts independent.
    if (_queueMode == 1) {
        _queueProxy.setFilterFixedString(normalized);
        return;
    }
    if (_conversationSearch == normalized)
        return;
    _conversationSearch = normalized;
    _sidebarProxy.refreshCollapsedFilter(!normalized.isEmpty());
    for (const auto& id : _visibleAccountIds)
        if (auto* owner = _sidebar.account(id))
            owner->conversations().setConversationSearchTerm(normalized);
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
    if (kind == SidebarItem::Category && !category)
        return {};
    const auto channel = kind == SidebarItem::Channel
        ? row->data(SidebarItem::ChannelIdRole).toString() : QString();
    const auto* conversation = owner->storage()->getChannelById(channel);
    if (kind == SidebarItem::Channel && !conversation)
        return {};
    const auto* dragCategory = conversation && state ? state->categoryForChannel(channel) : category;
    return {{"account", account}, {"team", team}, {"channel", channel},
        {"dragCategory", dragCategory ? dragCategory->id : QString()},
        {"dragCategoryType", dragCategory ? dragCategory->type : QString()},
        {"dragManualAllowed", dragCategory && dragCategory->supportsManualSort()},
        {"direct", conversation && (conversation->type == BackendChannel::directChannel
            || conversation->type == BackendChannel::groupChannel)},
        {"canHide", conversation && owner->conversations().canHideDirectConversation(*conversation)},
        {"canLeaveTeam", kind == SidebarItem::Team && owner->storage()->loginUser
            && owner->storage()->getTeamById(team)},
        {"canCreateCategory", kind != SidebarItem::Channel && state},
        {"category", category ? category->id : QString()},
        {"label", row->data(Qt::DisplayRole).toString()},
        {"custom", category && category->isCustom()}, {"muted", category && category->muted},
        {"sorting", category ? category->effectiveSorting() : QString()},
        {"muteAllowed", category && category->supportsMute()},
        {"manualAllowed", category && category->supportsManualSort()}};
}

QVariantMap MobileController::sidebarConversationState(const QString& account, const QString& team,
                                                        const QString& channel) const
{
    auto* owner = _sidebar.account(account);
    const auto* target = owner && _visibleAccountIds.contains(account)
        ? owner->storage()->getChannelById(channel) : nullptr;
    if (!target || (target->team && !team.isEmpty() && target->team->id != team))
        return {};
    auto* session = owner->backend();
    const bool connected = session && owner->state() == AccountConnectionState::Connected
        && !_manager.isRetiring(session);
    const bool teamChannel = target->team && (target->type == BackendChannel::publicChannel
        || target->type == BackendChannel::privateChannel);
    const auto teamId = target->team ? target->team->id : team;
    const auto* state = owner->conversations().teamState(teamId);
    const bool favoriteAvailable = connected && state && state->categoryByType(QStringLiteral("favorites"));
    return {{"title", target->display_name}, {"displayName", target->display_name},
        {"topic", target->header}, {"purpose", target->purpose},
        {"account", account}, {"team", teamId}, {"channel", channel},
        {"teamChannel", teamChannel}, {"connected", connected},
        {"canEdit", connected && teamChannel && !target->delete_at
            && !owner->storage()->channelMembershipUnconfirmed(channel)},
        {"profileId", target->type == BackendChannel::directChannel ? target->name : QString()},
        {"canCreateCategory", connected && state},
        {"canLeave", connected && teamChannel && !owner->storage()->channelMembershipUnconfirmed(channel)},
        {"copyReference", connected && !ConversationReference::copyText(*session, *target).isEmpty()},
        {"copyLink", connected && !ConversationReference::webUrl(*session, *target, teamId).isEmpty()},
        {"muted", owner->conversations().isChannelMuted(*target)},
        {"canFavorite", favoriteAvailable},
        {"favorite", favoriteAvailable && owner->conversations().isChannelFavorite(*target, teamId)}};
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
        result.append(QVariantMap{{"id", id}, {"label", label}, {"current", current},
            {"removable", current && (category->isCustom() || category->type == QLatin1String("favorites"))}});
    }
    return result;
}

bool MobileController::sidebarRequestCurrent(const Account* owner, const Backend* session, const QString& view) const
{
    return owner && session && _manager.activeViewId() == view
        && _sidebar.account(owner->id()) == owner && owner->backend() == session;
}

void MobileController::performSidebarCategoryAction(const QString& account, const QString& team,
    const QString& category, const QString& channel, const QString& action,
    const QString& value, const QString& request)
{
    auto* owner = _sidebar.account(account);
    auto* session = owner ? owner->backend() : nullptr;
    auto* teamObject = owner ? owner->storage()->getTeamById(team) : nullptr;
    const auto* state = owner ? owner->conversations().teamState(team) : nullptr;
    const bool conversationAction = action == QLatin1String("copyLink")
        || action == QLatin1String("copyReference") || action == QLatin1String("toggleMute")
        || action == QLatin1String("leaveChannel") || action == QLatin1String("inviteMembers");
    if (!_visibleAccountIds.contains(account) || !owner || !session
        || owner->state() != AccountConnectionState::Connected || _manager.isRetiring(session)
        || (!conversationAction && action != QLatin1String("hide") && (!teamObject || teamObject->delete_at
            || (action != QLatin1String("leaveTeam") && !state)))) {
        emit sidebarCategoryActionFinished(request, false, tr("Conversation or team is no longer available."));
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<Account> accountGuard(owner);
    const QPointer<Backend> sessionGuard(session);
    const auto view = _manager.activeViewId();
    const auto finish = [guard, accountGuard, sessionGuard, view, request]
        (bool success, const QString& error) {
        if (guard && guard->sidebarRequestCurrent(accountGuard.data(), sessionGuard.data(), view))
            emit guard->sidebarCategoryActionFinished(request, success,
                success ? QString() : error.isEmpty() ? guard->tr("Sidebar operation failed.") : error);
    };
    const auto done = [finish](bool success) { finish(success, {}); };
    auto& conversations = owner->conversations();
    if (conversationAction || action == QLatin1String("favorite")) {
        auto* target = owner->storage()->getChannelById(channel);
        const auto details = sidebarConversationState(account, team, channel);
        if (!target || !details.value("connected").toBool()) {
            done(false);
            return;
        }
        if (action == QLatin1String("inviteMembers")) {
            if (!details.value("canEdit").toBool()) {
                done(false);
                return;
            }
            session->canAddChannelMembers(*target, [guard, accountGuard, sessionGuard, view, channel, finish](bool allowed) {
                if (!guard || !guard->sidebarRequestCurrent(accountGuard.data(), sessionGuard.data(), view))
                    return;
                auto* current = accountGuard->storage()->getChannelById(channel);
                if (!allowed || !current || current->delete_at) {
                    finish(false, guard->tr("You do not have permission to add members to this channel."));
                    return;
                }
                guard->_userPicker.open(*accountGuard, current);
                finish(guard->_userPicker.active(), {});
            });
            return;
        }
        if (action == QLatin1String("leaveChannel")) {
            if (!details.value("canLeave").toBool()) {
                done(false);
                return;
            }
            session->leaveChannel(*target, [finish, guard, accountGuard, sessionGuard, view, channel]
                (bool success, const QString& error) {
                finish(success, error);
                if (success && guard && guard->sidebarRequestCurrent(accountGuard.data(), sessionGuard.data(), view)
                    && guard->_account == accountGuard.data() && guard->channelId() == channel)
                    guard->closeChannel();
            });
        } else if (action == QLatin1String("toggleMute")) {
            conversations.setChannelMuted(*target, !conversations.isChannelMuted(*target));
            done(true);
        } else if (action == QLatin1String("favorite")) {
            if (details.value("canFavorite").toBool())
                conversations.setChannelFavorite(team, channel, !details.value("favorite").toBool(), done);
            else
                done(false);
        } else {
            const auto text = action == QLatin1String("copyLink")
                ? ConversationReference::webUrl(*session, *target, team)
                : ConversationReference::copyText(*session, *target);
            if (!text.isEmpty())
                QGuiApplication::clipboard()->setText(text);
            done(!text.isEmpty());
        }
        return;
    }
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
    if (action == QLatin1String("removeCategory")) {
        conversations.removeChannelFromCustomCategory(team, channel, done);
        return;
    }
    const auto* selected = state->category(category);
    if (action == QLatin1String("dropBefore") || action == QLatin1String("dropAfter")
        || action == QLatin1String("dropInto")) {
        const bool into = action == QLatin1String("dropInto");
        const bool after = action == QLatin1String("dropAfter");
        if (!_conversationSearch.isEmpty() || !selected || value.isEmpty()) {
            done(false);
            return;
        }
        if (channel.isEmpty()) {
            if (into || !conversations.moveCategoryRelative(team, category, value, after, done))
                done(false);
            return;
        }
        const auto* conversation = owner->storage()->getChannelById(channel);
        if (!conversation || state->categoryForChannel(channel) != selected
            || (conversation->team && conversation->team->id != team)) {
            done(false);
            return;
        }
        const auto* target = into ? state->category(value) : state->categoryForChannel(value);
        const bool direct = conversation->type == BackendChannel::directChannel
            || conversation->type == BackendChannel::groupChannel;
        if (!target || target->teamId != team
            || (target->type == QLatin1String("channels") && direct)
            || (target->type == QLatin1String("direct_messages") && !direct)) {
            done(false);
            return;
        }
        if (into) {
            if (target == selected)
                done(true);
            else
                conversations.moveChannelToCategory(team, channel, target->id, done);
        } else if (!target->supportsManualSort()
            || !conversations.moveChannelRelative(team, category, target->id, channel, value,
                after, true, owner == _account ? channelId() : QString(), done)) {
            done(false);
        }
        return;
    }
    if (action == QLatin1String("create") && !value.trimmed().isEmpty()) {
        if (channel.isEmpty()) {
            conversations.createCategory(team, value, [done](const SidebarCategory&) { done(true); },
                                         category, [done] { done(false); });
        } else {
            const auto details = sidebarConversationState(account, team, channel);
            if (!details.value("canCreateCategory").toBool()) {
                done(false);
                return;
            }
            conversations.createCategory(team, value, [guard, accountGuard, sessionGuard, view, team, channel, done]
                (const SidebarCategory& created) {
                    if (guard && guard->sidebarRequestCurrent(accountGuard.data(), sessionGuard.data(), view))
                        accountGuard->conversations().moveChannelToCategory(team, channel, created.id, done);
                }, {}, [done] { done(false); });
        }
    } else if (action == QLatin1String("delete") && selected && selected->isCustom()) {
        conversations.deleteCategory(team, category, done);
    } else if (action == QLatin1String("read") && selected) {
        conversations.markCategoryRead(team, category, done);
    } else if (selected && action == QLatin1String("sort")) {
        conversations.setCategorySorting(team, category, value, done);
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
        conversations.moveChannelToCategory(team, channel, value, done);
    } else {
        done(false);
    }
}

void MobileController::setCategoryCollapsed(const QModelIndex& index, bool collapsed)
{
    auto* row = _sidebarModel.node(_sidebarProxy.mapToSource(index));
    if (!row)
        return;
    SidebarChannelSources::saveBranchCollapsed(&_manager, *row, collapsed);
    _sidebarProxy.refreshCollapsedFilter(!_conversationSearch.isEmpty());
    if (row->data(SidebarItem::KindRole).toInt() != SidebarItem::Category)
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
    const auto searchId = row->data(SidebarItem::IdRole).toString();
    if (!_channel && _collection.mode() == MobileCollectionModel::None)
        recordHistoryLocation();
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
    if (destination == SidebarItem::SavedSearchDestination) {
        for (const auto& search : _account->savedSearches())
            if (search.id == searchId
                && (search.teamId.isEmpty() || _account->storage()->getTeamById(search.teamId))) {
                openCollectionWithTerms(MobileCollectionModel::Search, search.terms, search.teamId);
                break;
            }
        return;
    }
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
    const auto active = [guard, accountGuard, transport, view] {
        return guard && guard->sidebarRequestCurrent(accountGuard.data(), transport.data(), view);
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
    session->joinTeam(team, [guard, accountGuard, transport, view, request](bool success, const QString& error) {
        if (guard && guard->sidebarRequestCurrent(accountGuard.data(), transport.data(), view))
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

bool MobileController::openChannelCreation(const QString& account, const QString& team)
{
    auto* owner = _visibleAccountIds.contains(account) ? _manager.account(account) : nullptr;
    if (!owner || !owner->backend() || _manager.isRetiring(owner->backend()))
        return false;
    auto* target = owner->storage()->getTeamById(team);
    if (!target || target->delete_at)
        return false;
    _directory.openCreation(*owner, *target);
    return _directory.mode() == MobileDirectoryModel::Creation;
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
        && !_manager.isRetiring(owner->backend()) && !_channel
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
    auto* owner = _directory.owner();
    auto* channel = _directory.memberChannel();
    if (owner && channel && _visibleAccountIds.contains(owner->id())
        && owner->backend() && !_manager.isRetiring(owner->backend()) && _directory.canAddMembers())
        _userPicker.open(*owner, channel);
}

bool MobileController::openSidebarMembers(const QString& account, const QString& team, const QString& channel)
{
    const auto state = sidebarConversationState(account, team, channel);
    auto* owner = _sidebar.account(account);
    if (!owner || !state.value("canEdit").toBool())
        return false;
    _directory.openMembers(*owner, *owner->storage()->getChannelById(channel));
    return _directory.mode() == MobileDirectoryModel::Members;
}

void MobileController::openMemberDirectory()
{
    if (_channel && _rootId.isEmpty())
        openSidebarMembers(accountId(), _channel->team ? _channel->team->id : QString(), channelId());
}

bool MobileController::searchSidebarConversation(const QString& account, const QString& team, const QString& channel)
{
    const auto state = sidebarConversationState(account, team, channel);
    auto* owner = _sidebar.account(account);
    if (!owner || !state.value("connected").toBool())
        return false;
    const auto terms = ConversationReference::searchTerms(*owner->storage()->getChannelById(channel));
    const auto scope = state.value("team").toString();
    if (!bindVisibleAccount(account))
        return false;
    openCollectionWithTerms(MobileCollectionModel::Search, terms, scope);
    emit scopedSearchInputRequested();
    return true;
}

void MobileController::openChannel(const QString& id)
{
    cancelPendingNavigation();
    const auto position = _replayingHistory ? EntryPosition::History : EntryPosition::ChannelList;
    if (_account && _account->backend() && _account->storage()->sidebarMembershipPending(id)) {
        // Verification may complete synchronously. Bind the exact channel
        // before submitting to the account's cancellable navigation service.
        _pendingNavigation = {NavigationTarget::Link, id, {}, {}, position};
        _account->navigation().openChannel(id);
        return;
    }
    openConversation(id, {}, position);
}

void MobileController::requestReactionDetails(const QString& key, const QString& name)
{
    const auto* post = actionablePost(key);
    if (!post || !_account) return;
    const auto found = post->reactions.find(name);
    if (found == post->reactions.end()) return;
    QStringList users;
    for (const auto& id : found->second) users.append(id);
    const QPointer<MobileController> guard(this);
    const auto context = postActionContext();
    const auto present = [guard, context, key, name, users](bool initial) {
        if (!guard || !guard->_account || guard->postActionContext() != context) return;
        QStringList readers;
        for (const auto& id : users) {
            const auto* user = guard->_account->storage()->getUserById(id);
            readers.append(user ? user->getDisplayName() : tr("Unknown user"));
        }
        emit guard->reactionDetailsReady(key, name, readers, initial);
    };
    present(true);
    if (auto* session = _account->backend())
        UserProfileService::instance(*session).ensureUsers(users, [present] { present(false); });
}

void MobileController::openThread(const QString& rootId)
{
    cancelPendingNavigation();
    if (_channel && _rootId.isEmpty() && !rootId.isEmpty())
        openConversation(channelId(), rootId);
}

void MobileController::openThreadRootInChannel()
{
    if (!_account || !_channel || _rootId.isEmpty())
        return;
    cancelPendingNavigation();
    // A cached root can resolve synchronously. Ordinary post navigation
    // would open this thread again when the root has replies.
    _pendingNavigation = {NavigationTarget::Post, _rootId, {}};
    _account->navigation().openThreadRootInChannel(channelId(), _rootId, false);
}

void MobileController::openConversation(const QString& id, const QString& rootId, EntryPosition position)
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
    QElapsedTimer elapsed;
    if (lcMobileOpen().isDebugEnabled()) elapsed.start();
    saveHistoryLocation();
    const bool retainParent = _channel == channel && _channelViewId == _manager.activeViewId()
        && _channelTimeline.source();
    const bool reusingParent = retainParent && rootId.isEmpty();
    closeChannel(true, retainParent);
    qCDebug(lcMobileOpen) << "OPEN_CLOSE_PREVIOUS" << id << "elapsedMs="
        << (elapsed.isValid() ? elapsed.elapsed() : 0);
    _channel = channel;
    _rootId = rootId;
    _draftSession.bind(_account->drafts(), channel->id, rootId);
    emit schedulingChanged();
    _channelViewId = _manager.activeViewId();
    auto* view = _manager.viewSession(_channelViewId);
    // Only history traversal restores a previous viewport. An explicit
    // destination visit records a new location without borrowing its anchor.
    const bool restoreBookmark = position == EntryPosition::History;
    std::optional<NavigationTabsModel::ViewportAnchor> bookmark;
    ViewNavigationSession::Location location;
    location.accountId = accountId();
    location.channelId = id;
    location.rootId = _rootId;
    location.teamContextId = channel->team ? channel->team->id : _composerTeamContext;
    if (view) {
        if (restoreBookmark) {
            const auto snapshot = view->snapshot();
            if (snapshot.current.sameDestination(location)) {
                bookmark = snapshot.current.viewportAnchor;
            } else {
                // Parent Back fallback: chronological history steps already
                // have their exact destination in snapshot.current.
                for (auto it = snapshot.back.crbegin(); it != snapshot.back.crend(); ++it) {
                    if (it->sameDestination(location)) {
                        bookmark = it->viewportAnchor;
                        break;
                    }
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
        refreshTimelineContent();
        emit pollDefinitionChanged();
    });
    connect(channel, &BackendChannel::onPostDeleted, _channelContext, [this] {
        // Deletion can arrive before or after the source's structural signal.
        // Revalidate once the synchronous event fan-out has finished.
        QTimer::singleShot(0, _channelContext, [this] {
            bool changed = false;
            for (auto it = _selectedPosts.begin(); it != _selectedPosts.end();) {
                if (!actionablePost(it->first)) {
                    it = _selectedPosts.erase(it);
                    changed = true;
                } else {
                    ++it;
                }
            }
            if (changed)
                emit postSelectionChanged();
        });
        refreshTimelineContent();
        emit pollDefinitionChanged();
    });
    connect(channel, &BackendChannel::onThreadSummaryChanged, _channelContext,
        [this] { refreshTimelineContent(); });
    auto& model = activeTimeline();
    auto* source = reusingParent ? model.source() : _account->createPostSource(*channel, _rootId, model);
    qCDebug(lcMobileOpen) << "OPEN_SOURCE" << id << "reusedParent=" << reusingParent << "elapsedMs="
        << (elapsed.isValid() ? elapsed.elapsed() : 0);
    if (auto* transport = _account->backend()) {
        model.bindReadReceipts(&transport->readReceipts());
        transport->readReceipts().refreshDirect(channel->id);
    } else {
        model.bindReadReceipts(nullptr);
    }
    if (!reusingParent)
        model.setSource(source, &_account->posts(), _account->storage()->loginUser
            ? _account->storage()->loginUser->id : QString(), _account->storage());
    if (source) {
        auto* authoritative = source->authoritativeSource();
        connect(authoritative, &AbstractPostSource::typingChanged, _channelContext,
                [this] { emit typingChanged(); });
        authoritative->setTypingRequested(_applicationActive);
    }
    connect(channel, &BackendChannel::onPostReactionUpdated, _channelContext,
        [this] { refreshTimelineContent(); ++_emojiRevision; emit emojisChanged(); });
    connect(channel, &BackendChannel::onPinnedPostsReceived, _channelContext,
        [this] { refreshTimelineContent(); });
    if (!_rootId.isEmpty()) {
        model.setThreadRootId(_rootId);
        connect(&model, &MobileTimelineModel::visibleRootObserved, _channelContext,
            [this, source](const QString& id) {
                if (!_applicationActive || !canSend() || !source || activeTimeline().source() != source
                    || id != _rootId)
                    return;
                const int row = source->indexOfPost(id);
                const auto* post = row >= 0 ? source->postAt(row) : nullptr;
                if (post && post->id == id)
                    _account->conversations().observeThreadRoot(*_channel, *post);
            });
    }
    connect(&model, &MobileTimelineModel::visiblePostObserved, _channelContext,
        [this, source](const QString& postId, bool tail) {
            if (!_applicationActive || !canSend() || !source || activeTimeline().source() != source)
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
            else if (!_readCheckpointInFlight && activeTimeline().unreadCount())
                _readCheckpointTimer.start();
        });
    auto& conversations = _account->conversations();
    connect(&conversations, &ConversationsManager::channelActivityChanged, _channelContext,
        [this, id](const QString& changed) { if (changed == id) refreshUnreadEdge(); });
    connect(&conversations, &ConversationsManager::channelActivityReset, _channelContext,
        [this] { refreshUnreadEdge(); });
    connect(&conversations, &ConversationsManager::channelUnreadRewound, _channelContext,
        [this, id](const QString& changed, const QString& postId) {
            if (changed == id && _channelTimeline.source()) {
                if (_rootId.isEmpty())
                    resetReadCheckpoint();
                _channelTimeline.resetReadObservation(postId);
                refreshUnreadEdge();
            }
        });
    connect(&conversations, &ConversationsManager::channelMutedChanged, _channelContext,
        [this, id](const QString& changed, bool) { if (changed == id) emit channelChanged(); });
    connect(&_account->following(), &FollowingModel::changed, _channelContext,
        [this, id](const QString& changed) {
            if (changed.isEmpty() || changed == id)
                refreshUnreadEdge();
        });
    refreshUnreadEdge();
    setStatus({});
    bindThreadFollow();
    // The retained parent already owns its actual scroll position, measured
    // rows and source leases. A bookmark is only needed for a cold timeline.
    if (position == EntryPosition::ChannelList) {
        // Fresh channel activation uses current root-unread state, never
        // history. The existing unread edge policy handles oversized rows.
        if (model.unreadCount())
            model.jumpToUnreadOrEnd();
        else if (reusingParent)
            model.jumpToEnd();
    } else if (!reusingParent && bookmark) {
        restoreViewportBookmark(*bookmark);
    }
    if (reusingParent && canSend() && model.unreadCount()
        && model.readCheckpoint(true).timestamp > _readCheckpointSentAt)
        _readCheckpointTimer.start();
    refreshComposerQuote();
    if (_account && _account->backend())
        _account->backend()->postCreator().ensureScheduledSummary();
    emit channelChanged();
    emit draftChanged();
    emit accountChanged();
    emit typingChanged();
    qCDebug(lcMobileOpen) << "OPEN_BOUND" << id << "elapsedMs="
        << (elapsed.isValid() ? elapsed.elapsed() : 0);
}

void MobileController::checkpointForSuspend()
{
    _applicationActive = false;
    _collection.cancelDraftRemovals();
    ++_serverActionEpoch;
    _interactiveDialog.clear();
    clearConversationNotice();
    clearNotification();
    // Persist the last legitimate reading position and ordinary draft.
    // Recovered drafts are local-only; this never opens or reads a post.
    _readCheckpointTimer.stop();
    if (activeTimeline().source())
        activeTimeline().source()->authoritativeSource()->setTypingRequested(false);
    if (_voice && _voice->active())
        cancelVoice();
    saveViewportBookmark();
    _draftSession.flush();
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
    if (activeTimeline().source())
        activeTimeline().source()->authoritativeSource()->setTypingRequested(_applicationActive);
    refreshUnreadEdge();
    if (canSend() && !_readCheckpointInFlight && activeTimeline().unreadCount()
        && activeTimeline().readCheckpoint(_rootId.isEmpty()).timestamp > _readCheckpointSentAt)
        _readCheckpointTimer.start();
    emit typingChanged();
}

void MobileController::saveViewportBookmark()
{
    if (!_channel || !_account || activeTimeline().restoringViewport())
        return;
    auto* view = _manager.viewSession(_channelViewId);
    if (!view)
        return;
    auto location = view->currentLocation();
    if (!location.isChat() || location.accountId != accountId()
        || location.channelId != channelId() || location.rootId != _rootId)
        return;
    // An empty bookmark at the real tail intentionally restores sticky end.
    const auto bookmark = activeTimeline().viewportBookmark();
    if (!activeTimeline().atTail() && !bookmark)
        return; // Do not overwrite the last valid bookmark with a gap.
    location.viewportAnchor = bookmark;
    location.postId = bookmark ? bookmark->postId : QString();
    view->updateCurrentBookmark(location);
}

void MobileController::cancelViewportRestore()
{
    ++_restoreGeneration;
    const bool wasRestoring = activeTimeline().restoringViewport();
    activeTimeline().cancelViewportRestore();
    if (wasRestoring)
        setStatus({});
}

bool MobileController::restoreChannelContext(NavigationTabsModel::ViewportAnchor anchor,
                                             const QStringList& ids, bool oldest, bool newest)
{
    auto* source = activeTimeline().source();
    auto* channelSource = source
        ? qobject_cast<ChannelPostSource*>(source->authoritativeSource()) : nullptr;
    if (!channelSource || ids.isEmpty()
        || !channelSource->adoptNavigationContext(anchor.postId, ids, oldest, newest))
        return false;

    // A membership/system post can exist in the raw source but be filtered
    // from the mobile timeline. Prefer the next displayed post, then the
    // preceding one. Do not resolve the same already-loaded context again.
    if (source->ensurePostIndex(anchor.postId) < 0) {
        const int target = ids.indexOf(anchor.postId);
        QString replacement;
        for (int i = target + 1; i < ids.size(); ++i) {
            if (source->indexOfPost(ids.at(i)) >= 0) {
                replacement = ids.at(i);
                break;
            }
        }
        for (int i = target - 1; replacement.isEmpty() && i >= 0; --i) {
            if (source->indexOfPost(ids.at(i)) >= 0)
                replacement = ids.at(i);
        }
        if (replacement.isEmpty()) {
            activeTimeline().beginViewportRestore(anchor);
            setStatus(tr("Previous position is unavailable. Scroll or jump to latest to continue."));
            return true;
        }
        anchor.postId = replacement;
    }
    activeTimeline().beginViewportRestore(anchor);
    activeTimeline().tryRestoreViewport(); // Geometry/measurement may complete on a later turn.
    return true;
}

void MobileController::restoreViewportBookmark(const NavigationTabsModel::ViewportAnchor& anchor)
{
    if (!_channel || !_account || !anchor.isValid())
        return;
    const auto generation = ++_restoreGeneration;
    activeTimeline().beginViewportRestore(anchor);
    activeTimeline().tryRestoreViewport();
    if (activeTimeline().source() && activeTimeline().source()->indexOfPost(anchor.postId) >= 0
        && activeTimeline().source()->isPostPositionAuthoritative(anchor.postId))
        return;
    if (!_account->posts().online()) {
        // No guessed absolute index while offline. Retain the semantic
        // bookmark until reconnect or explicit navigation.
        return;
    }
    const QPointer<MobileController> guard(this);
    const QPointer<AbstractPostSource> source(activeTimeline().source());
    if (!_rootId.isEmpty()) {
        const auto channel = channelId();
        const auto root = _rootId;
        _account->posts().loadPost(anchor.postId,
            [guard, source, generation, anchor, channel, root](const PostRepository::PostResult& result) {
                if (!guard || !source || guard->_restoreGeneration != generation
                    || guard->activeTimeline().source() != source.data()
                    || !guard->activeTimeline().restoringViewport())
                    return;
                if (result.success && result.channelId == channel
                    && (result.postId == root || result.rootId == root)
                    && source->ensurePostIndex(anchor.postId) >= 0
                    && guard->activeTimeline().tryRestoreViewport())
                    return;
                guard->setStatus(tr("Previous position is unavailable. Scroll or jump to latest to continue."));
            });
        return;
    }
    _account->posts().loadChannelAround(*_channel, anchor.postId,
        [guard, source, generation, anchor](const PostRepository::Context& context) {
            if (!guard || !source || guard->_restoreGeneration != generation
                || guard->activeTimeline().source() != source.data()
                || !guard->activeTimeline().restoringViewport())
                return;
            if (context.success && guard->restoreChannelContext(anchor, context.postIds,
                    context.reachedOldest, context.reachedNewest))
                return;
            // Keep the old bookmark and suppress incidental tail reads.
            guard->setStatus(tr("Previous position is unavailable. Scroll or jump to latest to continue."));
        }, true, MobileContextPerSide);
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
    if (!_applicationActive || !canSend() || _readCheckpointInFlight || !activeTimeline().unreadCount())
        return;
    const auto checkpoint = activeTimeline().readCheckpoint(_rootId.isEmpty());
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
                guard->activeTimeline().observedAuthoritativeTailAt());
            guard->refreshUnreadEdge();
            if (guard->_applicationActive
                && guard->activeTimeline().readCheckpoint(guard->_rootId.isEmpty()).timestamp > timestamp
                && guard->activeTimeline().unreadCount())
                guard->_readCheckpointTimer.start();
        });
    if (!started && _readCheckpointGeneration == generation)
        _readCheckpointInFlight = false;
}

void MobileController::closeChannel(bool flush, bool retainParent)
{
    cancelPendingNavigation();
    ++_serverActionEpoch;
    _interactiveDialog.clear();
    clearConversationNotice();
    clearPostActions();
    _directory.clear();
    _userPicker.clear();
    _userGroups.clear();
    cancelVoice();
    _threadFollow.clear();
    closePostThreadFollow();
    if (flush)
        saveViewportBookmark();
    cancelViewportRestore();
    resetReadCheckpoint();
    abandonForward(_forwardContext);
    ++_navigationGeneration;
    _profileModel.cancelConversation();
    _creatingPersonal = false;
    if (flush)
        _draftSession.flush();
    if (_importThread)
        _importThread->requestInterruption();
    _quoteModel.clear();
    clearPostEdit();
    _draftSession.clear();
    _scheduledEdit = {};
    _scheduledEditText.clear();
    ++_composerRevision;
    emit schedulingChanged();
    resetComposerPriority();
    // Always retire the thread. A same-channel transition may keep exactly
    // one bounded channel timeline; other navigation/retirement clears both.
    if (auto* source = activeTimeline().source())
        source->authoritativeSource()->setTypingRequested(false);
    _threadTimeline.setSource(nullptr);
    if (!retainParent)
        _channelTimeline.setSource(nullptr);
    _autocomplete = nullptr;
    delete _channelContext;
    _channelContext = nullptr;
    if (retainParent)
        return; // Keep the conversation page mounted until its new scope is bound.
    _channel.clear();
    _rootId.clear();
    _channelViewId.clear();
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
    openCollectionWithTerms(mode, {});
}

void MobileController::openHashtagSearch(const QString& link)
{
    const auto term = HashtagLink::term(QUrl(link));
    if (!term.isEmpty())
        openCollectionWithTerms(MobileCollectionModel::Search, term);
}

void MobileController::openCollectionWithTerms(int mode, const QString& terms, const QString& teamId)
{
    if (!_account || mode < MobileCollectionModel::Saved || mode > MobileCollectionModel::Search)
        return;
    saveHistoryLocation();
    closeChannel();
    closeCollection();
    _collection.open(*_account, static_cast<MobileCollectionModel::Mode>(mode), terms, teamId);
    recordHistoryLocation();
    setStatus({});
}

void MobileController::closeCollection()
{
    cancelPendingNavigation();
    if (_collection.mode() != MobileCollectionModel::None) {
        ++_navigationGeneration;
        _userGroups.clear();
        _collection.clear();
    }
}

void MobileController::activateCollectionEntry(const QString& key)
{
    if (!_account || _collection.mode() == MobileCollectionModel::None)
        return;
    const auto row = _collection.entry(key);
    if (row.isEmpty())
        return;
    cancelPendingNavigation();
    const auto channel = row.value(QStringLiteral("channel")).toString();
    const auto root = row.value(QStringLiteral("root")).toString();
    NavigationTarget target{NavigationTarget::Post, key, {}};
    if (row.value(QStringLiteral("draft")).toBool()) {
        DraftEntry entry;
        if (!_account->drafts().findDraftByKey(key, entry)
            || entry.channelId != channel || entry.rootId != root)
            return;
        const auto* cached = _account->storage()->getChannelById(channel);
        if (root.isEmpty() || (cached && cached->postIdToPost.contains(root))) {
            openConversation(channel, root);
            if (channelId() == channel && _rootId == root && entry.isRecovered())
                activateRecoveredDraft(key);
            return;
        }
        target = {NavigationTarget::Draft, root, entry.isRecovered() ? key : QString()};
    }
    if (!_account->backend()) {
        setStatus(tr("Reconnect to open this message."));
        return;
    }
    _pendingNavigation = target;
    setStatus(tr("Opening message…"));
    if (_account && _pendingNavigation.kind == target.kind && _pendingNavigation.id == target.id)
        _account->navigation().openPost(target.id);
}

bool MobileController::removeSavedEntry(const QString& key)
{
    return _account && _account->backend() && !_manager.isRetiring(_account->backend())
        && _collection.removeSaved(key);
}

void MobileController::setQueueMode(int mode)
{
    // Old navigation snapshots may still contain the retired Attention mode.
    if (mode == 2)
        mode = 1;
    if (mode < 0 || mode > 1 || _queueMode == mode)
        return;
    if (_pendingNavigation.kind == NavigationTarget::Queue
        || (_pendingNavigation.kind == NavigationTarget::Link && !_pendingNavigation.id.isEmpty()))
        cancelPendingNavigation();
    setConversationSearch({});
    _queueMode = mode;
    if (!_replayingHistory && !_channel && _collection.mode() == MobileCollectionModel::None)
        recordHistoryLocation();
    if (_queueMode)
        _queueSources.refreshThreads();
    refreshQueue();
    emit queueChanged();
}

void MobileController::setUnreadFilters(bool following, bool channels, bool muted)
{
    _unreadFilters = {following, channels, muted};
    SidebarQueueSources::saveUnreadFilters(_unreadFilters);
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
    if (_pendingNavigation.kind == NavigationTarget::Queue && _pendingNavigation.threadId.isEmpty()
        && _account && !_account->storage()->getChannelById(_pendingNavigation.id)) {
        cancelPendingNavigation();
        setStatus(tr("This conversation is no longer available."));
    }
    const auto unread = _account
        ? _queueSources.projectUnread(_unreadFilters, {}, nullptr, _queueMode == 1)
        : SidebarQueueSources::Projection{};
    if (_unreadQueueCount != unread.count) {
        _unreadQueueCount = unread.count;
        emit queueCountsChanged();
    }
    if (_queueMode == 1)
        _queueSources.reconcile(unread);
    else
        _queueSources.reconcile({});
}

void MobileController::markActivityRead()
{
    if (_queueMode != 1 || !_unreadQueueCount || _queueSources.markingRead())
        return;
    const QPointer<MobileController> guard(this);
    const auto view = _manager.activeViewId();
    _queueSources.markAllRead(_unreadFilters, [guard, view](bool success) {
        if (!guard) return;
        emit guard->queueChanged();
        guard->scheduleQueueRefresh();
        if (!success && guard->_manager.activeViewId() == view)
            guard->setStatus(guard->tr("Some Activity entries could not be marked as read."));
    });
    emit queueChanged();
}

QVariantMap MobileController::pendingQueueEntry() const
{
    if (_pendingNavigation.kind != NavigationTarget::Queue)
        return {};
    return {{"account", accountId()}, {"channel", _pendingNavigation.id},
            {"thread", _pendingNavigation.threadId}};
}

void MobileController::clearPendingNavigation()
{
    const bool wasQueueEntry = _pendingNavigation.kind == NavigationTarget::Queue;
    _pendingNavigation = {};
    if (wasQueueEntry)
        emit pendingQueueEntryChanged();
}

void MobileController::cancelPendingNavigation()
{
    if (_pendingNavigation.kind == NavigationTarget::None)
        return;
    if (_account)
        _account->navigation().cancelPendingNavigation();
    clearPendingNavigation();
}

void MobileController::activateQueueEntry(const QString& account, const QString& channel, const QString& thread)
{
    if (!_visibleAccountIds.contains(account) || !_queueMode || channel.isEmpty())
        return;
    bool present = false;
    bool unread = false;
    for (int i = 0; i < _queueProxy.rowCount(); ++i) {
        const auto index = _queueProxy.index(i, 0);
        if (index.data(SidebarItem::AccountIdRole).toString() == account
            && index.data(SidebarItem::ChannelIdRole).toString() == channel
            && index.data(SidebarItem::ThreadIdRole).toString() == thread) {
            present = true;
            unread = index.data(SidebarItem::UnreadRole).toBool();
            break;
        }
    }
    if (!present)
        return;
    // Record the visible list before binding the destination account. In a
    // merged workspace the selected account/team may differ from the row.
    if (!_channel && _collection.mode() == MobileCollectionModel::None)
        recordHistoryLocation();
    if (!bindVisibleAccount(account))
        return;
    if (_pendingNavigation.kind == NavigationTarget::Queue
        && _pendingNavigation.id == channel && _pendingNavigation.threadId == thread)
        return;
    const auto* modelEntry = _account->following().findEntry(channel, thread);
    if (!modelEntry && !thread.isEmpty())
        return;
    FollowingModel::Entry entry;
    if (modelEntry)
        entry = *modelEntry;
    else
        entry.channelId = channel;
    cancelPendingNavigation();
    _pendingNavigation = {NavigationTarget::Queue, channel, {}, thread};
    emit pendingQueueEntryChanged();
    if (!modelEntry && !unread) {
        _account->navigation().openChannel(channel);
        return;
    }
    if (entry.isThread()) {
        openFollowingThread(*_account, entry);
        return;
    }
    const QPointer<MobileController> guard(this);
    openFollowingConversation(*_account, _account->backend(), entry, modelEntry != nullptr,
        channelId(), [guard, channel] {
            // AppNavigationService already fences superseded requests by generation.
            return guard && guard->_pendingNavigation.kind == NavigationTarget::Queue
                && guard->_pendingNavigation.id == channel && guard->_queueMode != 0;
        });
}


QString MobileController::composerContext() const
{
    return QString::number(_navigationGeneration) + QLatin1Char(':') + QString::number(_composerRevision);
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
        || !_editPostId.isEmpty() || !_scheduledEdit.isEmpty() || voiceBusy() || scheduling() || importingFiles() || !PostPriority::valid(priority))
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
    if (!_scheduledEdit.isEmpty()) {
        const auto time = _scheduledEdit.value(QStringLiteral("scheduled_at")).toDouble();
        return {{QStringLiteral("context"), composerContext()},
                {QStringLiteral("message"), _scheduledEditText},
                {QStringLiteral("scheduledEdit"), true},
                {QStringLiteral("scheduledTime"), time},
                {QStringLiteral("scheduledHasFiles"), !_scheduledEdit.value(QStringLiteral("file_ids")).toArray().isEmpty()}};
    }
    const auto entry = composerEntry();
    const auto* quoted = _quoteModel.post();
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
            {QStringLiteral("recovered"), entry.isRecovered()},
            {QStringLiteral("editPost"), _editPostId},
            {QStringLiteral("editExistingFiles"), int(_editOriginalFiles.size())}};
}

void MobileController::refreshComposerQuote()
{
    if (_account && _channel)
        _quoteModel.setTarget(*_account, *_channel, _draftSession.snapshot().replyToPostId);
    else
        _quoteModel.clear();
}

void MobileController::activateRecoveredDraft(const QString& key)
{
    _draftSession.flush();
    if (!_draftSession.selectDraft(key, true))
        return;
    resetComposerInteraction();
}

void MobileController::finishRecoveredDraft(const QString& context)
{
    if (context != composerContext() || !_editPostId.isEmpty() || !_scheduledEdit.isEmpty()
        || !_draftSession.recovered())
        return;
    _draftSession.selectOrdinary();
    resetComposerInteraction();
}

void MobileController::resetComposerInteraction()
{
    ++_composerRevision;
    emit schedulingChanged();
    cancelVoice();
    if (_importThread)
        _importThread->requestInterruption();
    if (_autocomplete)
        _autocomplete->clear();
    resetComposerPriority();
    refreshComposerQuote();
    emit draftChanged();
}

DraftEntry MobileController::composerEntry() const
{
    return _editPostId.isEmpty() ? _draftSession.snapshot() : _editDraft;
}

bool MobileController::updateComposerDraft(const DraftEntry& entry)
{
    if (!_editPostId.isEmpty()) {
        if (entry.channelId != _editDraft.channelId || entry.rootId != _editDraft.rootId
            || !entry.replyToPostId.isEmpty() || entry.isRecovered() || scheduling())
            return false;
        _editDraft = entry;
        emit draftChanged();
        return true;
    }
    if (!_scheduledEdit.isEmpty() || !_draftSession.matches(entry))
        return false;
    const auto context = composerContext();
    const QPointer<MobileController> guard(this);
    if (!_draftSession.update(entry)) {
        if (guard && context == composerContext())
            setStatus(tr("Recovered draft could not be stored."));
        return false;
    }
    if (guard && context == composerContext()) {
        refreshComposerQuote();
        if (guard && context == composerContext())
            emit draftChanged();
    }
    return true;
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
    if (!canSend() || context != composerContext() || voiceBusy() || _importThread || !_editPostId.isEmpty() || !_scheduledEdit.isEmpty())
        return;
    const auto draft = _draftSession.snapshot();
    if (!VoiceRecordingPolicy::canOfferMicrophone(!draft.message.trimmed().isEmpty(),
            !draft.attachmentPaths.isEmpty(), false, false))
        return;
    QMicrophonePermission permission;
    const auto status = qApp->checkPermission(permission);
    qInfo() << "Mobile voice: press, microphone permission" << int(status);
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
    const auto draft = _draftSession.snapshot();
    if (!VoiceRecordingPolicy::canOfferMicrophone(!draft.message.trimmed().isEmpty(),
            !draft.attachmentPaths.isEmpty(), false, false))
        return;
    setStatus({});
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
    qInfo() << "Mobile voice: finish, send" << sendRecording;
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
    const QStringList triggers{QStringLiteral("@"), QStringLiteral("~"), QStringLiteral(":")};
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
        {QStringLiteral("rows"), rows}, {QStringLiteral("context"), context},
        {QStringLiteral("appendSpace"), trigger != QLatin1String(":")}};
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


QVariantMap MobileController::composerClassicSmiley(const QString& text, int cursor,
                                                   const QString& context) const
{
    if (!_channel || context != composerContext() || cursor <= 0 || cursor > text.size()
        || !MLOptions::instance()->value<bool>(EMOJI_CONVERT_CLASSIC, EMOJI_CONVERT_CLASSIC_DEFAULT))
        return {};
    const auto match = ClassicSmiley::typed(text, cursor, text.at(cursor - 1));
    if (!match.valid())
        return {};
    const auto emoji = EmojiInfo::resolveBuiltInByName(match.name);
    if (!emoji || emoji->unicodeString.isEmpty() || emoji->unicodeString.contains(QLatin1String("<img")))
        return {};
    return {{QStringLiteral("start"), match.start}, {QStringLiteral("end"), match.start + match.length},
            {QStringLiteral("glyph"), emoji->unicodeString}, {QStringLiteral("name"), match.name},
            {QStringLiteral("alias"), text.mid(match.start, match.length)}};
}

QVariantMap MobileController::composerClassicLoad(const QString& markdown) const
{
    QVariantList marks;
    QString visible;
    int copied = 0;
    if (MLOptions::instance()->value<bool>(
            EMOJI_CONVERT_CLASSIC, EMOJI_CONVERT_CLASSIC_DEFAULT)) {
        for (const auto& match : ClassicSmiley::shortcodes(markdown)) {
            const auto emoji = EmojiInfo::resolveBuiltInByName(match.name);
            if (!emoji || emoji->unicodeString.isEmpty()
                || emoji->unicodeString.contains(QLatin1String("<img")))
                continue;
            visible += markdown.mid(copied, match.start - copied);
            marks.append(QVariantMap{{QStringLiteral("start"), int(visible.size())},
                {QStringLiteral("glyph"), emoji->unicodeString}, {QStringLiteral("name"), match.name}});
            visible += emoji->unicodeString;
            copied = match.start + match.length;
        }
    }
    visible += markdown.mid(copied);
    return {{QStringLiteral("text"), visible}, {QStringLiteral("marks"), marks}};
}

QString MobileController::composerClassicWireText(const QString& text, const QVariantList& marks) const
{
    QString result;
    int copied = 0;
    for (const auto& value : marks) {
        const auto mark = value.toMap();
        const int start = mark.value(QStringLiteral("start")).toInt();
        const QString glyph = mark.value(QStringLiteral("glyph")).toString();
        const QString name = mark.value(QStringLiteral("name")).toString();
        if (start < copied || glyph.isEmpty() || start > text.size()
            || glyph.size() > text.size() - start || text.mid(start, glyph.size()) != glyph)
            continue;
        const auto emoji = EmojiInfo::resolveBuiltInByName(name);
        if (!emoji || emoji->unicodeString != glyph
            || ClassicSmiley::protectedContext(text, start))
            continue;
        result += text.mid(copied, start - copied);
        result += QStringLiteral(":%1:").arg(name);
        copied = start + int(glyph.size());
    }
    result += text.mid(copied);
    return result;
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
    if (!_scheduledEdit.isEmpty()) {
        _scheduledEditText = message;
        return;
    }
    auto entry = composerEntry();
    entry.message = message;
    updateComposerDraft(entry);
}

bool MobileController::attachOversizedPaste(const QString& existing, const QString& selected,
                                            const QString& pasted, const QString& context)
{
    if (!_channel || !_account || context != composerContext() || _importThread || voiceBusy()
        || !_scheduledEdit.isEmpty() || scheduling() || pasted.isEmpty()
        || !PostLengthPolicy::pasteExceedsLimit(existing, selected, pasted, _account->conversations().maxPostSize()))
        return false;
    auto entry = composerEntry();
    if (entry.attachmentPaths.size() + _editOriginalFiles.size() >= PostLengthPolicy::MaxAttachments) {
        setStatus(tr("Cannot attach pasted text: attachment limit reached."));
        return false;
    }
    QString error;
    const auto path = AttachmentUploadService::storePastedText(pasted, error, _channel->storage.attachmentLimits());
    if (path.isEmpty()) {
        setStatus(tr("Cannot attach pasted text: %1").arg(error));
        return false;
    }
    entry.message = existing;
    entry.attachmentPaths.append(path);
    const QPointer<MobileController> guard(this);
    if (!updateComposerDraft(entry)) {
        AttachmentUploadService::removeManagedLocalFile(path);
        return false;
    }
    if (guard && context == composerContext())
        setStatus(tr("Long pasted text attached as a file."));
    return true;
}

bool MobileController::validateComposerLength(const QString& message, const QString& replyTo)
{
    if (!_account || !_channel)
        return false;
    QString wire = message;
    if (!replyTo.isEmpty()) {
        if (const auto* quoted = _channel->postIdToPost.value(replyTo, nullptr))
            wire.prepend(QuotedReplyFormat::buildFallback(quoted->id, quoted->getDisplayAuthorName(),
                                                         quoted->message, !quoted->files.empty()));
    }
    // Local image placeholders can be longer than their server URLs.
    // PostCreateService validates the resolved body after upload.
    if (!LocalAttachmentMarkdown::imageReferences(wire).isEmpty())
        return true;
    const auto error = PostLengthPolicy::deliveryError(wire, _account->conversations().maxPostSize());
    if (error.isEmpty())
        return true;
    setStatus(error);
    return false;
}

bool MobileController::addDraftFiles(const QList<QUrl>& urls, const QString& context)
{
    if (!_channel || !_account || context != composerContext() || _importThread || voiceBusy()
        || !_scheduledEdit.isEmpty() || scheduling() || urls.isEmpty())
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
    if (sources.size() + composerEntry().attachmentPaths.size() + _editOriginalFiles.size()
        > PostLengthPolicy::MaxAttachments) {
        setStatus(tr("Attachment limit reached."));
        return false;
    }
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
    const auto limits = _channel->storage.attachmentLimits();
    auto* worker = QThread::create([sources, result, limits] {
        const auto keepGoing = [] { return !QThread::currentThread()->isInterruptionRequested(); };
        for (const auto& source : sources) {
            const auto path = AttachmentUploadService::importLocalFile(source, result->error, keepGoing, limits);
            if (path.isEmpty())
                break;
            result->paths.append(path);
        }
        if (!keepGoing() && result->error.isEmpty())
            result->error = tr("Attachment import cancelled.");
    });
    _importThread = worker;
    connect(worker, &QThread::finished, this, [this, worker, result, context] {
        if (_importThread != worker)
            return;
        _importThread = nullptr;
        const QPointer<MobileController> guard(this);
        if (_channel && context == composerContext()) {
            if (!result->error.isEmpty()) {
                setStatus(result->error);
            } else {
                // Merge into the original draft and transfer ownership once.
                // The result destructor removes only unclaimed imports.
                auto entry = composerEntry();
                if (entry.attachmentPaths.size() + result->paths.size() + _editOriginalFiles.size()
                    > PostLengthPolicy::MaxAttachments) {
                    setStatus(tr("Attachment limit reached."));
                    if (guard) emit importingFilesChanged();
                    return;
                }
                entry.attachmentPaths.append(result->paths);
                if (updateComposerDraft(entry)) {
                    result->paths.clear();
                    if (guard && context == composerContext())
                        setStatus({});
                }
            }
        }
        if (guard)
            emit importingFilesChanged();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    emit importingFilesChanged();
    return true;
}

QUrl MobileController::draftImageSource(int index, const QString& path, const QString& context) const
{
    if (!_channel || context != composerContext()) return {};
    const auto entry = composerEntry();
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
    const auto entry = composerEntry();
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
    if (context != composerContext() || !_channel || scheduling())
        return;
    auto entry = composerEntry();
    if (index < 0 || index >= entry.attachmentPaths.size() || entry.attachmentPaths.at(index) != path)
        return;
    entry.message = LocalAttachmentMarkdown::removeAttachmentAt(entry.message, index);
    entry.attachmentPaths.removeAt(index);
    if (!_editPostId.isEmpty()) {
        const auto uploadId = _editUploadIds.take(path);
        if (_editUploadSession && !uploadId.isEmpty())
            _editUploadSession->attachmentUploads().release(uploadId);
        AttachmentUploadService::removeManagedLocalFile(path);
    }
    updateComposerDraft(entry);
}

void MobileController::clearDraftQuote(const QString& context)
{
    if (context != composerContext() || !_channel || scheduling() || !_editPostId.isEmpty())
        return;
    auto entry = _draftSession.snapshot();
    entry.replyToPostId.clear();
    updateComposerDraft(entry);
}

bool MobileController::scheduledPostsAvailable() const
{
    return _account && _account->backend() && _account->backend()->postCreator().scheduledPostsAvailable();
}

int MobileController::scheduledCount() const
{
    return _channel && _account && _account->backend()
        ? _account->backend()->postCreator().scheduledCount(channelId(), _rootId) : 0;
}

void MobileController::openConversationScheduled()
{
    if (!scheduledPostsAvailable() || !_channel || !scheduledCount()) return;
    const auto channel = channelId();
    const auto root = _rootId;
    const QPointer<Account> origin(_account);
    const QPointer<MobileController> guard(this);
    openCollection(MobileCollectionModel::Drafts);
    if (guard && origin && guard->_account == origin && guard->_collection.mode() == MobileCollectionModel::Drafts)
        guard->_collection.openScheduledFor(channel, root);
}

bool MobileController::editScheduledMessage(const QString& id)
{
    if (!_editPostId.isEmpty() || !_account || !_collection.scheduledOpen() || _collection.scheduledBusy() || !scheduledPostsAvailable())
        return false;
    const auto post = QJsonObject::fromVariantMap(_collection.scheduledEntry(id));
    const auto channel = post.value(QStringLiteral("channel_id")).toString();
    const auto root = post.value(QStringLiteral("root_id")).toString();
    const auto* user = _account->storage()->loginUser;
    if (post.isEmpty() || !user || post.value(QStringLiteral("user_id")).toString() != user->id)
        return false;
    const QPointer<MobileController> guard(this);
    const QPointer<Account> origin(_account);
    cancelPendingNavigation();
    openConversation(channel, root);
    if (!guard || !origin || _account != origin || channelId() != channel || _rootId != root || !canSend())
        return false;
    _collection.closeScheduled();
    _scheduledEdit = post;
    _scheduledEditText = post.value(QStringLiteral("message")).toString();
    ++_composerRevision;
    emit draftChanged();
    return true;
}

bool MobileController::cancelScheduledEdit()
{
    if (_scheduledEdit.isEmpty() || scheduling()) return false;
    _scheduledEdit = {};
    _scheduledEditText.clear();
    ++_composerRevision;
    refreshComposerQuote();
    emit draftChanged();
    return true;
}

bool MobileController::submitScheduledEdit(const QString& message, const QString& context, qint64 when, bool now)
{
    if (_scheduledEdit.isEmpty() || !canSend() || !scheduledPostsAvailable()
        || scheduling() || context != composerContext() || !_account || !_account->backend())
        return false;
    if (!validateComposerLength(message))
        return false;
    const auto post = _scheduledEdit;
    const QPointer<Backend> origin(_account->backend());
    const QPointer<MobileController> guard(this);
    _scheduledEditText = message;
    _schedulingContext = context;
    emit schedulingChanged();
    if (!guard || !origin || context != composerContext()) return false;
    const auto done = [guard, origin, context](bool ok, const QString& error) {
        if (!guard || !origin || guard->_schedulingContext != context) return;
        guard->_schedulingContext.clear();
        emit guard->schedulingChanged();
        if (!guard || !guard->_account || guard->_account->backend() != origin
            || context != guard->composerContext()) return;
        if (ok) guard->cancelScheduledEdit();
        if (guard && !error.isEmpty()) guard->setConversationNotice(error);
    };
    if (now) origin->postCreator().sendScheduledPostNow(post, message, done);
    else origin->postCreator().updateScheduledPost(post, message, when, done);
    return true;
}

bool MobileController::sendScheduledNow(const QString& message, const QString& context)
{
    return submitScheduledEdit(message, context, 0, true);
}

bool MobileController::scheduling() const
{
    return (!_schedulingContext.isEmpty() && _schedulingContext == composerContext())
        || (_draftSession.active() && _account && _account->backend()
            && _account->backend()->postCreator().isSchedulingDraft(_draftSession.key()));
}

bool MobileController::scheduleMessage(const QString& message, const QString& context, const QString& choice)
{
    if (!_editPostId.isEmpty())
        return false;
    const auto when = PostTimeChoice::resolve(choice);
    if (!_scheduledEdit.isEmpty())
        return when.isValid() && submitScheduledEdit(message, context, when.toMSecsSinceEpoch(), false);
    if (!canSend() || !scheduledPostsAvailable() || scheduling() || _importThread || voiceBusy()
        || context != composerContext() || !when.isValid() || when <= QDateTime::currentDateTime()
        || message.trimmed().startsWith(QLatin1Char('/')))
        return false;
    auto entry = _draftSession.snapshot();
    entry.message = message;
    if (!validateComposerLength(message, entry.replyToPostId))
        return false;
    if (message.trimmed().isEmpty() && entry.attachmentPaths.isEmpty())
        return false;
    QList<PendingAttachment> attachments;
    for (const auto& path : entry.attachmentPaths)
        attachments.append(PendingAttachment{{}, path, {}});
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> origin(_account->backend());
    _schedulingContext = context;
    emit schedulingChanged();
    if (!guard || !origin || context != composerContext())
        return false;
    const bool admitted = _draftSession.schedule(origin->postCreator(), *_channel, entry, attachments,
        when.toMSecsSinceEpoch(), _composerPriority.metadata(),
        [guard, origin, context, recovered = entry.isRecovered()](bool success, const QString& error) {
            if (!guard || !origin || guard->_schedulingContext != context)
                return;
            guard->_schedulingContext.clear();
            emit guard->schedulingChanged();
            if (!guard || !guard->_account || guard->_account->backend() != origin || context != guard->composerContext())
                return;
            if (!success) {
                guard->setConversationNotice(error);
                return;
            }
            guard->resetComposerPriority();
            if (!guard || context != guard->composerContext()) return;
            if (recovered && guard->_draftSession.snapshot().message.isEmpty()
                && guard->_draftSession.snapshot().attachmentPaths.isEmpty())
                guard->finishRecoveredDraft(context);
            else {
                guard->refreshComposerQuote();
                emit guard->draftChanged();
            }
            if (guard) guard->setConversationNotice(guard->tr("Message scheduled."));
        });
    if (!admitted && guard && _schedulingContext == context) {
        _schedulingContext.clear();
        emit schedulingChanged();
    }
    return admitted;
}

bool MobileController::beginPostEdit(const BackendPost& post)
{
    if (!canSend() || !post.isOwnPost() || !_editPostId.isEmpty()
        || !_scheduledEdit.isEmpty() || scheduling() || voiceBusy() || importingFiles())
        return false;
    const auto editorText = QuotedReplyFormat::stripFallback(post.message);
    const auto snapshot = PostCreateService::captureEdit(post, editorText);
    _editLease = _account->posts().leasePost(post);
    if (!_editLease)
        return false;
    _editPostId = post.id;
    _editOriginalMessage = post.message;
    _editOriginalFiles = snapshot.fileIds;
    _editDraft = {};
    _editDraft.channelId = channelId();
    _editDraft.rootId = _rootId;
    _editDraft.message = editorText;
    ++_composerRevision;
    if (_autocomplete) _autocomplete->clear();
    setStatus({});
    emit draftChanged();
    return true;
}

bool MobileController::editTargetUnchanged() const
{
    if (!_channel || _editPostId.isEmpty())
        return false;
    const auto* post = _channel->postIdToPost.value(_editPostId, nullptr);
    return post && !post->isDeleted && post->isOwnPost()
        && (_rootId.isEmpty() ? post->root_id.isEmpty()
                              : (post->id == _rootId || post->root_id == _rootId))
        && post->channel_id == channelId() && post->message == _editOriginalMessage
        && PostCreateService::captureEdit(*post, {}).fileIds == _editOriginalFiles;
}

void MobileController::clearPostEdit()
{
    if (_editPostId.isEmpty())
        return;
    _editPostId.clear();
    _editOriginalMessage.clear();
    _editOriginalFiles.clear();
    if (_editUploadSession)
        for (const auto& id : std::as_const(_editUploadIds))
            _editUploadSession->attachmentUploads().release(id);
    _editUploadSession.clear();
    _editUploadIds.clear();
    for (const auto& path : std::as_const(_editDraft.attachmentPaths))
        AttachmentUploadService::removeManagedLocalFile(path);
    _editDraft = {};
    _editLease.reset();
}

bool MobileController::cancelPostEdit()
{
    if (_editPostId.isEmpty() || scheduling())
        return false;
    if (_importThread) _importThread->requestInterruption();
    clearPostEdit();
    ++_composerRevision;
    if (_autocomplete) _autocomplete->clear();
    setStatus({});
    emit draftChanged();
    return true;
}

bool MobileController::submitPostEdit(const QString& message, const QString& context)
{
    if (!canSend() || _editPostId.isEmpty() || context != composerContext()
        || scheduling() || importingFiles() || voiceBusy())
        return false;
    _editDraft.message = message;
    if (!editTargetUnchanged()) {
        setStatus(tr("The original message changed or is no longer available. Cancel editing and reopen it."));
        return false;
    }
    if (message.trimmed().isEmpty() && _editOriginalFiles.isEmpty() && _editDraft.attachmentPaths.isEmpty())
        return false;
    const auto* post = _channel->postIdToPost.value(_editPostId);
    auto request = PostCreateService::captureEdit(*post, message);
    if (LocalAttachmentMarkdown::imageReferences(request.wireMessage).isEmpty()
        && !validateComposerLength(request.wireMessage))
        return false;
    if (request.fileIds.size() + _editDraft.attachmentPaths.size() > PostLengthPolicy::MaxAttachments) {
        setStatus(tr("Attachment limit reached."));
        return false;
    }

    const QPointer<Backend> origin(_account->backend());
    const QPointer<MobileController> guard(this);
    _editUploadSession = origin;
    QList<PendingAttachment> attachments;
    for (const auto& path : std::as_const(_editDraft.attachmentPaths)) {
        auto& id = _editUploadIds[path];
        if (id.isEmpty()) id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        attachments.append(PendingAttachment{id, path, {}});
    }
    _schedulingContext = context;
    emit schedulingChanged();
    if (!guard || !origin || context != composerContext() || _account->backend() != origin)
        return false;
    const auto current = [guard, origin, context] {
        return guard && origin && guard->_account && guard->_account->backend() == origin
            && guard->composerContext() == context && guard->_schedulingContext == context;
    };
    const auto done = [guard, current](bool success, const QString& error) {
        if (!current()) return;
        guard->_schedulingContext.clear();
        if (success) {
            guard->clearPostEdit();
            ++guard->_composerRevision;
            if (guard->_autocomplete) guard->_autocomplete->clear();
        }
        const auto destination = guard->composerContext();
        emit guard->schedulingChanged();
        if (!guard || guard->composerContext() != destination) return;
        guard->setStatus(success ? QString() : error);
        if (guard && guard->composerContext() == destination)
            emit guard->draftChanged();
    };
    auto deliver = [guard, origin, current, done, request = std::move(request)]
        (QList<PendingAttachment> resolved, QString error) mutable {
        if (!current()) return;
        if (error.isEmpty() && !guard->editTargetUnchanged())
            error = guard->tr("The original message changed during editing.");
        QList<QString> ids;
        if (error.isEmpty()) {
            for (const auto& attachment : resolved)
                ids.append(attachment.fileId);
            request.appendFiles(ids, error);
        }
        if (error.isEmpty())
            error = PostLengthPolicy::deliveryError(request.wireMessage, origin->getStorage().maxPostSize());
        if (!error.isEmpty()) {
            done(false, error);
            return;
        }
        origin->postCreator().editPost(request, [done, guard](BackendPost* edited) {
            if (guard) done(edited != nullptr, guard->tr("Edit failed. Your text is retained."));
        });
    };
    if (attachments.isEmpty())
        deliver({}, {});
    else
        origin->attachmentUploads().resolveBatch(*_channel, attachments, *this, deliver);
    return true;
}

bool MobileController::send(const QString& message, const QString& context)
{
    if (!_editPostId.isEmpty())
        return submitPostEdit(message, context);
    if (!_scheduledEdit.isEmpty())
        return submitScheduledEdit(message, context, qint64(_scheduledEdit.value(QStringLiteral("scheduled_at")).toDouble()), false);
    if (!canSend() || scheduling() || _importThread || voiceBusy() || context != composerContext())
        return false;
    auto entry = _draftSession.snapshot();
    entry.message = message;
    if (!validateComposerLength(message, entry.replyToPostId))
        return false;
    QList<PendingAttachment> attachments;
    for (const auto& path : entry.attachmentPaths)
        attachments.append(PendingAttachment{{}, path, {}});
    auto& outbox = _account->outbox();
    const QPointer<MobileController> guard(this);
    const auto submitted = _draftSession.submit(outbox, *_channel, entry, attachments,
        outbox.newPendingPostId(), _composerPriority.metadata());
    if (!guard || context != composerContext())
        return submitted.accepted();
    if (!submitted.accepted()) {
        setStatus(submitted.error);
        return false;
    }
    resetComposerPriority();
    if (!guard || context != composerContext())
        return true;
    if (entry.isRecovered()) {
        finishRecoveredDraft(context);
    } else {
        refreshComposerQuote();
        if (guard && context == composerContext())
            emit draftChanged();
    }
    if (guard && context == composerContext()) {
        activeTimeline().jumpToEnd();
        if (guard && context == composerContext())
            setStatus({});
    }
    return true;
}

QString MobileController::typingText() const
{
    if (!_applicationActive || !_account || !_channel || !canSend() || !activeTimeline().source())
        return {};
    QStringList names;
    for (const auto& id : activeTimeline().source()->authoritativeSource()->typingUsers()) {
        const auto* user = _account->storage()->getUserById(id);
        const auto name = user ? user->getDisplayName() : QString();
        names.append(name.isEmpty() ? tr("Someone") : name);
    }
    if (names.isEmpty()) return {};
    if (names.size() == 1) return tr("%1 is typing…").arg(names.first());
    if (names.size() == 2) return tr("%1 and %2 are typing…").arg(names.at(0), names.at(1));
    return tr("%1 and %2 others are typing…").arg(names.first()).arg(names.size() - 1);
}

void MobileController::publishTyping()
{
    if (_applicationActive && canSend() && _editPostId.isEmpty() && _scheduledEdit.isEmpty())
        _account->backend()->publishUserTyping(channelId(), _rootId, _channel->member_count);
}

int MobileController::defaultEmojiSkinTone() const
{
    return qBound(0, MLOptions::instance()->value<int>(EMOJI_DEFAULT_SKIN_TONE,
        EMOJI_DEFAULT_SKIN_TONE_DEFAULT), static_cast<int>(EmojiSkinTone::COUNT) - 1);
}

int MobileController::defaultEmojiGender() const
{
    return qBound(0, MLOptions::instance()->value<int>(EMOJI_DEFAULT_GENDER,
        EMOJI_DEFAULT_GENDER_DEFAULT), int(EmojiGender::COUNT) - 1);
}

QObject* MobileController::markdownMentionAccount() const
{
    return _account.data();
}

QObject* MobileController::markdownEmojiRegistry() const
{
    // Property access (not a returned invokable QObject) keeps ownership
    // with C++. The registry is retained by the selected Account.
    return _account ? &_account->emojiRegistry() : nullptr;
}

QVariantMap MobileController::emojiPresentation(const QString& name, quint64 revision)
{
    return accountEmojiPresentation(accountId(), name, revision);
}

QVariantMap MobileController::accountEmojiPresentation(const QString& account, const QString& name, quint64 revision)
{
    Q_UNUSED(revision);
    if (auto* owner = _sidebar.account(account)) {
        if (const auto emoji = owner->emojiRegistry().resolveByName(name)) {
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

QVariantList MobileController::emojiChoices(const QString& search, int category, int skinTone, quint64 revision, int gender)
{
    Q_UNUSED(revision);
    QVariantList result;
    if (!_account || category < 0 || category >= EmojiCategory::COUNT
        || skinTone < 0 || skinTone >= EmojiSkinTone::COUNT)
        return result;
    const QString term = search.trimmed();
    if (gender < 0) gender = defaultEmojiGender();
    QSet<QString> seen;
    const int first = term.isEmpty() ? category : 0;
    const int end = term.isEmpty() ? category + 1 : EmojiCategory::COUNT;
    for (int i = first; i < end; ++i) {
        for (const auto& emoji : _account->emojiRegistry().getAllEmojis(i, skinTone)) {
            if (!term.isEmpty() && !emoji.name.contains(term, Qt::CaseInsensitive)
                    && (emoji.unicodeString.startsWith(QLatin1String(" <img"))
                        || !emoji.unicodeString.contains(term)))
                continue;
            Emoji selected = emoji;
            if (i == EmojiCategory::people) {
                const auto family = gender != EmojiGender::none ? EmojiInfo::genderFamily(emoji.name) : QStringList();
                if (term.isEmpty() && !family.isEmpty() && family.first() != emoji.name)
                    continue;
                const auto name = EmojiInfo::preferredGenderName(emoji.name, gender);
                // Resolve one wire identity instead of allocating all six
                // skin variants for every picker entry.
                if (skinTone != EmojiSkinTone::none || name != emoji.name) {
                    const auto variant = EmojiInfo::resolveBuiltInByName(
                        name + EmojiSkinTone::nameString[skinTone]);
                    if (variant && !variant->unicodeString.isEmpty())
                        selected = *variant;
                }
            }
            if (seen.contains(selected.name))
                continue;
            seen.insert(selected.name);
            result.append(quickEmojiPresentation(selected));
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
    auto source = backend->postCreator().forwardSource(*post,
        _channel->team ? _channel->team->id : _composerTeamContext);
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
    // Only the current picker can admit a remote user. The shared post
    // service validates both existing and new destinations before transport.
    if (newDirect && !_forwardUserIds.contains(userId))
        return false;
    _forwardSubmitting = true;
    const auto generation = ++_forwardGeneration;
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_forwardSession);
    const auto current = [guard, session, context] {
        return guard && guard->canSend() && guard->conversationRequestCurrent(session.data(), context);
    };
    session->postCreator().forwardPost(source, newDirect ? QString() : target, userId, comment, permalink,
        [guard, generation, context, publicSource = source.channelType == BackendChannel::publicChannel,
         current](const QString& destination, const QString& error) {
            if (!current() || guard->_forwardGeneration != generation)
                return;
            guard->_forwardSubmitting = false;
            const bool success = !destination.isEmpty();
            emit guard->forwardFinished(context, success, error);
            if (success && publicSource && current() && destination != guard->channelId())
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
    clearPostSelection();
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

void MobileController::dispatchPostAction(const BackendPost& post, const QString& action,
    std::function<void(bool, const QString&)> finished)
{
    const auto key = post.id;
    const auto team = _channel->team ? _channel->team->id : _composerTeamContext;
    const auto context = postActionContext();
    const QPointer<MobileController> guard(this);
    const QPointer<Backend> session(_account->backend());
    const auto current = [guard, session, context] {
        return guard && guard->conversationRequestCurrent(session.data(), context);
    };
    _pendingPostActions.insert(key);
    ++_postActionRevision;
    // Admit the request before notifying QML: a direct signal handler may
    // change the active conversation or release the original post.
    session->sendPostAction(post, action, team, [guard, current, key, finished](bool success, const QString& error) {
        if (!current())
            return;
        guard->_pendingPostActions.remove(key);
        ++guard->_postActionRevision;
        emit guard->postActionsChanged();
        if (current())
            finished(success, error);
    }, serverActionContext());
    if (current() && guard->_pendingPostActions.contains(key))
        emit guard->postActionsChanged();
}

void MobileController::invokeStructuredAction(const QString& key, const QString& action)
{
    const auto* post = actionablePost(key);
    if (!canSend() || !post || _pendingPostActions.contains(key))
        return;
    const bool vote = post->poll && isPollVoteAction(*post->poll, action);
    if (!vote && (post->poll || !hasStructuredButtonAction(post->props.toObject(), action)))
        return;
    dispatchPostAction(*post, action, [this, vote](bool success, const QString& error) {
        if (success)
            setConversationNotice(vote ? tr("Vote accepted.") : tr("Action accepted."));
        else if (!error.isEmpty())
            setConversationNotice(error);
    });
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
        if (!guard || !guard->conversationRequestCurrent(session.data(), context))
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
    dispatchPostAction(*post, action, [this, key, context, request, management](bool success, const QString& error) {
        emit pollActionFinished(key, context, request, success, management,
            !success && error.isEmpty() ? tr("Poll action was not confirmed.") : error);
    });
}

void MobileController::createPoll(const QString& context, const QString& request, const QString& question,
    const QStringList& options, bool anonymous, bool anonymousCreator, bool progress,
    bool allowAdd, int maxVotes)
{
    if (!canSend() || context != composerContext() || _importThread || voiceBusy()
        || !_editPostId.isEmpty() || !_scheduledEdit.isEmpty()) {
        emit pollCreationFinished(context, request, false, tr("Conversation is no longer available."));
        return;
    }
    const auto draft = _draftSession.snapshot();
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
    poll.options = normalizedPollOptions(options);
    poll.maxVotes = maxVotes;
    const auto error = pollDraftError(poll);
    if (!error.isEmpty() || poll.commandTeamId.isEmpty()
        || !_account->storage()->getTeamById(poll.commandTeamId)) {
        emit pollCreationFinished(context, request, false, error.isEmpty()
            ? tr("A valid team context is required.") : error);
        return;
    }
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
    _interactiveDialog.clear();
    clearConversationNotice();
    clearPostActions();
    disconnect(_serverDialogConnection);
    disconnect(_ktalkAvailabilityConnection);
    disconnect(_callsSupportConnection);
    disconnect(_scheduledAvailabilityConnection);
    disconnect(_scheduledSummaryConnection);
    disconnect(_receiptRecoveryConnection);
    disconnect(_schedulingDraftConnection);
    if (!_schedulingContext.isEmpty()) {
        _schedulingContext.clear();
        emit schedulingChanged();
    }
    disconnect(_mentionGroupsConnection);
    disconnect(_mentionProfilesConnection);
    if (_serverUiSession)
        ServerUiService::instance(*_serverUiSession).unregisterEphemeralPostHandler(this);
    _serverUiSession = session;
    if (session)
        _callsSupportConnection = connect(session, &Backend::callsSupportChanged,
                                          this, &MobileController::callsSupportedChanged);
    emit callsSupportedChanged();
    _channelTimeline.bindReadReceipts(session ? &session->readReceipts() : nullptr);
    _threadTimeline.bindReadReceipts(session ? &session->readReceipts() : nullptr);
    if (session) {
        if (_channel) session->readReceipts().refreshDirect(_channel->id);
        _receiptRecoveryConnection = connect(session, &Backend::onRealtimeRecovered, this, [this] {
            if (_channel && _account && _account->backend())
                _account->backend()->readReceipts().refreshDirect(_channel->id);
        }, Qt::QueuedConnection);
    }
    if (!_scheduledEdit.isEmpty()) cancelScheduledEdit();
    // A reconnect can invalidate upload records, but not the editor input.
    if (_editUploadSession != session) {
        if (_editUploadSession)
            for (const auto& id : std::as_const(_editUploadIds))
                _editUploadSession->attachmentUploads().release(id);
        _editUploadIds.clear();
        _editUploadSession.clear();
    }
    emit scheduledCountChanged();
    ++_mentionRevision;
    emit mentionsChanged();
    if (!session) {
        emit ktalkChanged();
        return;
    }
    _mentionGroupsConnection = connect(&MentionGroupService::instance(*session),
        &MentionGroupService::groupsChanged, this, [this] {
            ++_mentionRevision;
            emit mentionsChanged();
        });
    _mentionProfilesConnection = connect(&UserProfileService::instance(*session),
        &UserProfileService::profileResolved, this,
        [this, guard = QPointer<Backend>(session)](const QString& userId) {
            if (!guard || !_account || _account->backend() != guard.data())
                return;
            if (const auto* user = _account->storage()->getUserById(userId))
                emit mentionProfileChanged(user->username.toLower());
        }, Qt::QueuedConnection);
    _scheduledAvailabilityConnection = connect(session, &Backend::scheduledPostsAvailabilityChanged,
        this, &MobileController::accountChanged);
    _scheduledSummaryConnection = connect(session, &Backend::scheduledSummaryChanged,
        this, &MobileController::scheduledCountChanged);
    if (_channel) session->postCreator().ensureScheduledSummary();
    _schedulingDraftConnection = connect(session, &Backend::schedulingDraftChanged,
        this, &MobileController::schedulingChanged);
    auto& ktalk = KTalkService::instance(*session);
    _ktalkAvailabilityConnection = connect(&ktalk, &KTalkService::availabilityChanged,
        this, &MobileController::ktalkChanged);
    emit ktalkChanged();
    auto& service = ServerUiService::instance(*session);
    const QPointer<Backend> guard(session);
    _serverDialogConnection = connect(&service, &ServerUiService::scopedInteractiveDialogRequested, this,
        [this, guard](const QJsonObject& dialog, const QString& url, const QString& channel, const QString& team,
                      const QString& context) {
            if (!guard || !_account || _account->backend() != guard.data() || !canSend()
                || !_applicationActive || channel != channelId() || context != serverActionContext()
                || _interactiveDialog.active())
                return;
            _interactiveDialog.open(*guard, dialog, url, channel, team);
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

QString MobileController::postActionContext() const
{
    return QString::number(_navigationGeneration);
}

const BackendPost* MobileController::actionablePost(const QString& key) const
{
    const auto* source = activeTimeline().source();
    if (!_channel || !source || key.isEmpty())
        return nullptr;
    const int index = source->indexOfPost(key);
    if (index < 0 || !source->isAuthoritativeRow(index) || !source->isAvailable(index))
        return nullptr;
    const auto* post = source->postAt(index);
    // hidden is a main-channel topology flag, not an action restriction.
    // Replies are actionable in their own thread and never in another one.
    if (!post || post->id != key || post->channel_id != channelId() || post->isDeleted)
        return nullptr;
    if (_rootId.isEmpty() ? !post->root_id.isEmpty()
                         : (post->id != _rootId && post->root_id != _rootId))
        return nullptr;
    return post;
}

QStringList MobileController::selectedPostIds() const
{
    QStringList keys;
    keys.reserve(int(_selectedPosts.size()));
    for (const auto& entry : _selectedPosts)
        keys.append(entry.first);
    // Sort the selected keys, not the potentially very long sparse history.
    const auto* source = activeTimeline().source();
    if (source) {
        std::sort(keys.begin(), keys.end(), [source](const QString& lhs, const QString& rhs) {
            return source->indexOfPost(lhs) < source->indexOfPost(rhs);
        });
    }
    return keys;
}

void MobileController::setPostsSelected(const QStringList& keys, bool selected)
{
    bool changed = false;
    for (const auto& key : keys) {
        if (selected) {
            if (_selectedPosts.find(key) != _selectedPosts.end())
                continue;
            if (const auto* post = actionablePost(key)) {
                // Selection can outlive its materialized row. Keep just the
                // body lease, never the delegate or a second history.
                auto lease = _account->posts().leasePost(*post);
                if (lease) {
                    _selectedPosts.emplace(key, std::move(lease));
                    changed = true;
                }
            }
        } else {
            changed |= _selectedPosts.erase(key) != 0;
        }
    }
    if (changed)
        emit postSelectionChanged();
}

void MobileController::clearPostSelection()
{
    if (_selectedPosts.empty())
        return;
    _selectedPosts.clear();
    emit postSelectionChanged();
}

bool MobileController::selectedPostsDeletable() const
{
    if (!canSend() || _selectedPosts.empty())
        return false;
    // Do not silently delete a subset of a mixed selection.
    return std::all_of(_selectedPosts.begin(), _selectedPosts.end(), [this](const auto& entry) {
        const auto* post = actionablePost(entry.first);
        return post && post->isOwnPost();
    });
}

bool MobileController::copySelectedPosts()
{
    QStringList blocks;
    for (const auto& key : selectedPostIds()) {
        const auto* post = actionablePost(key);
        if (!post)
            return false;
        const auto text = QuotedReplyFormat::stripFallback(post->message);
        blocks.append(post->getDisplayAuthorName() + QStringLiteral("\t[")
            + QLocale().toString(QDateTime::fromMSecsSinceEpoch(qint64(post->create_at)), QLocale::ShortFormat)
            + QStringLiteral("]\n") + text);
    }
    if (blocks.isEmpty())
        return false;
    QGuiApplication::clipboard()->setText(blocks.join(QStringLiteral("\n\n")));
    clearPostSelection();
    return true;
}

bool MobileController::deleteSelectedPosts(const QStringList& expected)
{
    if (!selectedPostsDeletable() || expected != selectedPostIds())
        return false;
    const auto context = postActionContext();
    for (const auto& key : expected) {
        // Existing per-post permission and context validation is repeated
        // for each operation, including synchronous model changes.
        if (!performPostAction(key, context, QStringLiteral("delete")))
            return false;
    }
    clearPostSelection();
    return true;
}

QVariantMap MobileController::postActionDetails(const QString& key) const
{
    const auto* post = actionablePost(key);
    if (!post)
        return {};
    const bool online = canSend();
    const auto root = post->root_id.isEmpty() ? post->id : post->root_id;
    return {{QStringLiteral("context"), postActionContext()},
            {QStringLiteral("online"), online},
            {QStringLiteral("own"), post->isOwnPost()},
            {QStringLiteral("quote"), _editPostId.isEmpty() && _scheduledEdit.isEmpty()},
            {QStringLiteral("edit"), online && post->isOwnPost() && _editPostId.isEmpty()
                && _scheduledEdit.isEmpty() && !scheduling() && !voiceBusy() && !importingFiles()},
            {QStringLiteral("reminder"), online && QVersionNumber::fromString(_account->backend()->serverVersion()) >= QVersionNumber(7, 2)},
            {QStringLiteral("message"), QuotedReplyFormat::stripFallback(post->message)},
            {QStringLiteral("follow"), online && !ThreadFollowModel::teamFor(
                *_account, *_channel, root, _composerTeamContext).isEmpty()},
            {QStringLiteral("saved"), online && _account->backend()->isPostFlagged(key)},
            {QStringLiteral("pinned"), post->is_pinned},
            {QStringLiteral("thread"), _rootId.isEmpty() && post->root_id.isEmpty()}};
}

QString MobileController::selectionQuote(const QString& key, const QString& context, const QString& selection) const
{
    const auto* post = context == postActionContext() ? actionablePost(key) : nullptr;
    if (!post || !_editPostId.isEmpty() || !_scheduledEdit.isEmpty() || scheduling() || voiceBusy())
        return {};
    return QuotedReplyFormat::buildSelection(post->id, post->getDisplayAuthorName(), selection);
}

QVariantMap MobileController::insertSelectionQuote(const QString& text, int cursor,
    const QString& quote, const QString& context) const
{
    if (!_channel || context != composerContext() || !_editPostId.isEmpty()
        || !_scheduledEdit.isEmpty() || scheduling() || voiceBusy())
        return {};
    const auto edit = QuotedReplyFormat::insertSelection(text, cursor, quote);
    if (edit.cursor < 0)
        return {};
    return {{QStringLiteral("start"), cursor}, {QStringLiteral("end"), cursor},
        {QStringLiteral("replacement"), edit.text}, {QStringLiteral("selectionStart"), edit.cursor},
        {QStringLiteral("selectionEnd"), edit.cursor}};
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
        if (!_scheduledEdit.isEmpty() || !_editPostId.isEmpty()) return false;
        auto entry = _draftSession.snapshot();
        entry.replyToPostId = key;
        return updateComposerDraft(entry);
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
    } else if (action == QLatin1String("remind")) {
        const auto when = PostTimeChoice::resolve(value);
        if (!when.isValid() || when <= QDateTime::currentDateTime())
            return false;
        const QPointer<MobileController> guard(this);
        const QPointer<Backend> session(backend);
        backend->postCreator().remindPost(key, when.toSecsSinceEpoch(),
            [guard, session, context](bool success, const QString& error) {
                if (guard && guard->conversationRequestCurrent(session.data(), context) && !success)
                    guard->setConversationNotice(error);
            });
    } else if (action == QLatin1String("save")) {
        backend->setPostSaved(key, !backend->isPostFlagged(key));
    } else if (action == QLatin1String("pin")) {
        backend->setPostPinned(key, channelId(), !post->is_pinned);
    } else if (action == QLatin1String("delete") && post->isOwnPost()) {
        backend->deletePost(key);
    } else if (action == QLatin1String("edit")) {
        return beginPostEdit(*post);
    } else if (action == QLatin1String("unread")) {
        // Install the visibility gate before the REST/WS response can arrive.
        resetReadCheckpoint();
        activeTimeline().resetReadObservation(key, false, false);
        const auto generation = _readCheckpointGeneration;
        const QPointer<MobileController> guard(this);
        const QPointer<QObject> channelContext(_channelContext);
        _account->following().requestMarkUnread(_account->conversations(), *_channel,
            _rootId, key, post->create_at, _channel->team ? _channel->team->id : QString(),
            [guard, channelContext, generation](bool success) {
                if (!guard || !channelContext)
                    return;
                if (!success && guard->_readCheckpointGeneration == generation) {
                    guard->activeTimeline().resetReadObservation();
                    guard->setStatus(tr("Could not mark message as unread."));
                }
                guard->refreshUnreadEdge();
            });
    } else {
        return false;
    }
    return true;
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
    cancelPendingNavigation();
    _pendingNavigation = {NavigationTarget::Post, target, {}};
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
