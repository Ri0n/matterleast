# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

# Actual current ownership, not the final architecture. The mixed desktop
# target shrinks as sources are extracted into frontend-independent targets.
# Use explicit lists; source discovery below is only a coverage check.
set(MATTERLEAST_DESKTOP_MIXED_SOURCES
    sources/MainWindowNavigation.cpp
    sources/MainWindowProfile.cpp
    sources/MainWindowRealtime.cpp
    sources/MainWindowRecentMentions.cpp
    sources/SettingsWindow.cpp
    sources/SettingsWindowPlugins.cpp
    sources/backend/Account.cpp
    sources/backend/AccountManager.cpp
    sources/backend/AttachmentService.cpp
    sources/backend/AttachmentUploadService.cpp
    sources/backend/Backend.cpp
    sources/backend/BackendAccountData.cpp
    sources/backend/BackendChannelMembers.cpp
    sources/backend/BackendChannelTopic.cpp
    sources/backend/BackendOwnStatus.cpp
    sources/backend/BackendPostCreate.cpp
    sources/backend/BackendTeamDirectory.cpp
    sources/backend/CallsMessagePack.cpp
    sources/backend/ChannelActivityTracker.cpp
    sources/backend/ChannelReferenceService.cpp
    sources/backend/CustomEmojiService.cpp
    sources/backend/DraftService.cpp
    sources/backend/DraftStore.cpp
    sources/backend/FollowingModel.cpp
    sources/backend/HTTPConnector.cpp
    sources/backend/HttpResponseCallback.cpp
    sources/backend/LocalContentKeyStore.cpp
    sources/backend/LocalMessageCrypto.cpp
    sources/backend/LocalPostDeleteTracker.cpp
    sources/backend/MentionGroupService.cpp
    sources/backend/NetworkRequest.cpp
    sources/backend/NetworkSessionContext.cpp
    sources/backend/PendingPostService.cpp
    sources/backend/PostCacheService.cpp
    sources/backend/PostCacheStore.cpp
    sources/backend/PostCreateService.cpp
    sources/backend/PostRepository.cpp
    sources/backend/PostRepositoryCachePolicy.cpp
    sources/backend/PostRepositoryNavigation.cpp
    sources/backend/PostRepositoryRecentMentions.cpp
    sources/backend/PostRepositoryResidency.cpp
    sources/backend/PreferencesEventHandler.cpp
    sources/backend/QByteArrayCreator.cpp
    sources/backend/RealtimeFallbackService.cpp
    sources/backend/RecentMentionsService.cpp
    sources/backend/RequestTracker.cpp
    sources/backend/ServerDialogsMap.cpp
    sources/backend/ServerUiService.cpp
    sources/backend/SessionTokenStore.cpp
    sources/backend/SidebarService.cpp
    sources/backend/SidebarServiceDirectConversations.cpp
    sources/backend/Storage.cpp
    sources/backend/ThreadFollowService.cpp
    sources/backend/UploadTrace.cpp
    sources/backend/UserActivityMonitor.cpp
    sources/backend/UserProfileService.cpp
    sources/backend/UserProfileServiceChannelMembers.cpp
    sources/backend/UserProfileServiceGroupChannel.cpp
    sources/backend/WebSocketConnector.cpp
    sources/backend/WebSocketEventHandler.cpp
    sources/backend/WebSocketEventHandlerCustom.cpp
    sources/backend/WebSocketEventHandlerEphemeral.cpp
    sources/backend/WebappPluginService.cpp
    sources/backend/emoji/EmojiInfo.cpp
    sources/backend/emoji/EmojiMap.cpp
    sources/backend/emoji/EmojiRegistry.cpp
    sources/backend/events/ChannelCreatedEvent.cpp
    sources/backend/events/ChannelUpdatedEvent.cpp
    sources/backend/events/ChannelViewedEvent.cpp
    sources/backend/events/MultipleChannelsViewedEvent.cpp
    sources/backend/events/NewDirectChannelEvent.cpp
    sources/backend/events/NewUserEvent.cpp
    sources/backend/events/OpenDialogEvent.cpp
    sources/backend/events/PostDeletedEvent.cpp
    sources/backend/events/PostEditedEvent.cpp
    sources/backend/events/PostEvent.cpp
    sources/backend/events/PostReactionAddedEvent.cpp
    sources/backend/events/StatusChangeEvent.cpp
    sources/backend/events/ThreadFollowChangedEvent.cpp
    sources/backend/events/ThreadReadChangedEvent.cpp
    sources/backend/events/ThreadUpdatedEvent.cpp
    sources/backend/events/TypingEvent.cpp
    sources/backend/events/UserAddedToChannelEvent.cpp
    sources/backend/events/UserRemovedFromChannelEvent.cpp
    sources/backend/events/UserTeamEvent.cpp
    sources/backend/events/UserUpdatedEvent.cpp
    sources/backend/types/BackendChannel.cpp
    sources/backend/types/BackendChannelDeletion.cpp
    sources/backend/types/BackendChannelDisplay.cpp
    sources/backend/types/BackendChannelMember.cpp
    sources/backend/types/BackendDirectChannelsTeam.cpp
    sources/backend/types/BackendError.cpp
    sources/backend/types/BackendFile.cpp
    sources/backend/types/BackendNotifyPreps.cpp
    sources/backend/types/BackendPoll.cpp
    sources/backend/types/BackendPost.cpp
    sources/backend/types/BackendTeam.cpp
    sources/backend/types/BackendTeamMember.cpp
    sources/backend/types/BackendTimeZone.cpp
    sources/backend/types/BackendUser.cpp
    sources/backend/types/BackendUserProps.cpp
    sources/channel-tree-dialogs/CreateChannelDialog.cpp
    sources/channel-tree-dialogs/EditChannelPropertiesDialog.cpp
    sources/channel-tree-dialogs/FilterListDialog.cpp
    sources/channel-tree-dialogs/TeamChannelsListDialog.cpp
    sources/channel-tree-dialogs/UserGroupEditorDialog.cpp
    sources/channel-tree-dialogs/UserGroupsDialog.cpp
    sources/channel-tree-dialogs/UserListDialog.cpp
    sources/channel-tree-dialogs/UserSearchDialog.cpp
    sources/channel-tree-dialogs/ViewChannelMembersListDialog.cpp
    sources/channel-tree-dialogs/ViewTeamMembersListDialog.cpp
    sources/channel-tree/AttentionList.cpp
    sources/channel-tree/ChannelItem.cpp
    sources/channel-tree/ChannelItemDelegate.cpp
    sources/channel-tree/ChannelItemWidget.cpp
    sources/channel-tree/ChannelQuickList.cpp
    sources/channel-tree/ChannelTree.cpp
    sources/channel-tree/ChannelTreeBackend.cpp
    sources/channel-tree/ChannelTreeBranches.cpp
    sources/channel-tree/ChannelTreeChannelUpdates.cpp
    sources/channel-tree/ChannelTreeDragVisuals.cpp
    sources/channel-tree/ChannelTreeGroupDisplay.cpp
    sources/channel-tree/ChannelTreeNavigation.cpp
    sources/channel-tree/ChannelTreeReadState.cpp
    sources/channel-tree/ChannelTreeRealtime.cpp
    sources/channel-tree/ChannelTreeRecentMentions.cpp
    sources/channel-tree/ChannelTreeReconcile.cpp
    sources/channel-tree/ChannelTreeTheme.cpp
    sources/channel-tree/SidebarQueueSources.cpp
    sources/channel-tree/team-item/DirectTeamItem.cpp
    sources/channel-tree/team-item/GroupTeamItem.cpp
    sources/channel-tree/team-item/TeamItem.cpp
    sources/chat-area/AbstractPostSource.cpp
    sources/chat-area/ChannelHeaderTextLabel.cpp
    sources/chat-area/ChannelPostSource.cpp
    sources/chat-area/ChannelTopicEditDialog.cpp
    sources/chat-area/ChatArea.cpp
    sources/chat-area/ChatAreaComposer.cpp
    sources/chat-area/ChatAreaNavigation.cpp
    sources/chat-area/ChatAreaPostActions.cpp
    sources/chat-area/ChatAreaProfile.cpp
    sources/chat-area/ChatAreaReadState.cpp
    sources/chat-area/ChatAreaThreadTitle.cpp
    sources/chat-area/ChatAreaTyping.cpp
    sources/chat-area/ChatLogWidget.cpp
    sources/chat-area/FilteredPostSource.cpp
    sources/chat-area/FormattingToolbarOverlay.cpp
    sources/chat-area/IndexedPostSource.cpp
    sources/chat-area/OutboxPostSource.cpp
    sources/chat-area/PostListWidget.cpp
    sources/chat-area/QuotedAttachmentSummary.cpp
    sources/chat-area/QuotedPostPreview.cpp
    sources/chat-area/QuotedReplyController.cpp
    sources/chat-area/QuotedReplyFormat.cpp
    sources/chat-area/ThreadPostSource.cpp
    sources/chat-area/outgoing-post/MentionAutocomplete.cpp
    sources/chat-area/outgoing-post/MessageTextEditWidget.cpp
    sources/chat-area/outgoing-post/NewPollDialog.cpp
    sources/chat-area/outgoing-post/OutgoingAttachmentList.cpp
    sources/chat-area/outgoing-post/OutgoingPostCreator.cpp
    sources/chat-area/outgoing-post/OutgoingPostCreatorClipboard.cpp
    sources/chat-area/outgoing-post/OutgoingPostCreatorImages.cpp
    sources/chat-area/outgoing-post/OutgoingPostCreatorPoll.cpp
    sources/chat-area/outgoing-post/OutgoingPostCreatorPriority.cpp
    sources/chat-area/outgoing-post/VoiceMessageRecorder.cpp
    sources/chat-area/post-separator/PostDaySeparatorWidget.cpp
    sources/chat-area/post-separator/PostSeparatorWidget.cpp
    sources/chat-area/post/ForwardPostDialog.cpp
    sources/chat-area/post/InteractivePostWidget.cpp
    sources/chat-area/post/MessageContentWidget.cpp
    sources/chat-area/post/MessageFormatter.cpp
    sources/chat-area/post/PostContextMenuRouter.cpp
    sources/chat-area/post/PostForwardPolicy.cpp
    sources/chat-area/post/PostPermalinkService.cpp
    sources/chat-area/post/PostQuoteFrame.cpp
    sources/chat-area/post/PostStructuredContent.cpp
    sources/chat-area/post/PostWidget.cpp
    sources/chat-area/post/PostWidgetPermalinks.cpp
    sources/chat-area/post/PostWidgetProfile.cpp
    sources/chat-area/post/ThreadSummaryWidget.cpp
    sources/chat-area/post/UserMentionChannelNames.cpp
    sources/chat-area/post/UserMentionLinkifier.cpp
    sources/chat-area/post/attachments/AttachedBinaryFile.cpp
    sources/chat-area/post/attachments/AttachedImageFile.cpp
    sources/chat-area/post/attachments/AttachedVideoFile.cpp
    sources/chat-area/post/attachments/AttachmentBatchSave.cpp
    sources/chat-area/post/attachments/AttachmentMediaOpener.cpp
    sources/chat-area/post/attachments/AttachmentPresentation.cpp
    sources/chat-area/post/attachments/AttachmentSaveFile.cpp
    sources/chat-area/post/attachments/CompactAttachmentRow.cpp
    sources/chat-area/post/attachments/PostAttachmentList.cpp
    sources/chat-area/post/attachments/PostAttachmentListWidget.cpp
    sources/chat-area/post/attachments/PostPoll.cpp
    sources/chat-area/post/reactions/PostReaction.cpp
    sources/chat-area/post/reactions/PostReactionList.cpp
    sources/chat-area/post/reactions/ReactionQuickBarController.cpp
    sources/choose-emoji-dialog/ChooseEmojiDialog.cpp
    sources/choose-emoji-dialog/EmojiPickerWidget.cpp
    sources/config/Config.cpp
    sources/crypto/RsaSha256Verifier.cpp
    sources/info-dialogs/ChannelInfoDialog.cpp
    sources/info-dialogs/UserProfileDialog.cpp
    sources/integrations/KTalkIntegration.cpp
    sources/integrations/KTalkMeetingWidget.cpp
    sources/login/LoginDialog.cpp
    sources/mainwindow.cpp
    sources/migrations/MigrationManager.cpp
    sources/navigation/AppNavigationService.cpp
    sources/navigation/ChannelPageHost.cpp
    sources/navigation/NavigationUiController.cpp
    sources/navigation/NavigationUiSession.cpp
    sources/notifications/AccountNotifications.cpp
    sources/notifications/NotificationManager.cpp
    sources/options/MLOptions.cpp
    sources/plugins/IncomingCalls.cpp
    sources/plugins/PluginHost.cpp
    sources/plugins/PluginManager.cpp
    sources/plugins/PluginSignature.cpp
    sources/post-collection/PostCollectionView.cpp
    sources/preview-window/FilePreview.cpp
    sources/reactions/ReactionUsageTracker.cpp
    sources/server-dialog/ServerDialog.cpp
    sources/ui/AccountTrayBadgeModel.cpp
    sources/ui/AccountTrayBadgeMonitor.cpp
    sources/ui/ApplicationFont.cpp
    sources/ui/BusyIndicator.cpp
    sources/ui/ClickableLabel.cpp
    sources/ui/ConversationActionsMenu.cpp
    sources/ui/CustomStatusEditorDialog.cpp
    sources/ui/FlowLayout.cpp
    sources/ui/FontSettingsWidget.cpp
    sources/ui/IconUtils.cpp
    sources/ui/OverlayScrollBarManager.cpp
    sources/ui/OverlayScrollBarPulse.cpp
    sources/ui/PresenceAvatarLabel.cpp
    sources/ui/RankedEmojiPresentation.cpp
    sources/ui/ServersSidebarPage.cpp
    sources/ui/SidebarUpdateBanner.cpp
    sources/ui/TeamSelectorLabel.cpp
    sources/ui/ThemeIconWidgets.cpp
    sources/ui/ThinSplitter.cpp
    sources/ui/TrayBadgePainter.cpp
    sources/update/UpdateTrustPolicy.cpp
    sources/update/WindowsZipInstaller.cpp
    sources/widgets/InteractiveTextEdit.cpp
    sources/widgets/LongListWidget.cpp
    sources/widgets/LongListWidgetLayout.cpp
)

set(MATTERLEAST_DESKTOP_AI_SOURCES
    sources/ai/AcpClient.cpp
    sources/ai/AgentThreadChatDialog.cpp
    sources/ai/AiThreadMcpServer.cpp
)

set(MATTERLEAST_DESKTOP_UPDATE_SOURCES
    sources/update/WindowsUpdateController.cpp
)

set(MATTERLEAST_SPELLCHECK_SOURCES
    sources/spellcheck/SpellBackendFallback.cpp
    sources/spellcheck/SpellBackendHunspell.cpp
    sources/spellcheck/SpellBackendWindows.cpp
    sources/spellcheck/SpellChecker.cpp
)

set(MATTERLEAST_SPELLCHECK_MAC_SOURCES
    sources/spellcheck/SpellBackendMac.mm
)

set(MATTERLEAST_DESKTOP_ENTRYPOINT sources/main.cpp)
set(MATTERLEAST_MCP_ENTRYPOINT sources/ai/McpStdioBridge.cpp)
set(MATTERLEAST_LAUNCHER_ENTRYPOINT sources/update/win/launcher.cpp)
set(MATTERLEAST_UPDATER_ENTRYPOINT sources/update/win/updater.cpp)

# The caller supplies the source root and the already-extracted model list.
# All paths in the coverage check are canonical repository-relative paths.
function(matterleast_check_source_ownership root)
    set(owned ${ARGN})
    list(LENGTH owned count)
    list(REMOVE_DUPLICATES owned)
    list(LENGTH owned unique_count)
    if(NOT count EQUAL unique_count)
        message(FATAL_ERROR "Duplicate production source ownership")
    endif()
    if(CMAKE_SCRIPT_MODE_FILE)
        file(GLOB_RECURSE discovered RELATIVE "${root}"
            "${root}/sources/*.cpp" "${root}/sources/*.cc"
            "${root}/sources/*.cxx" "${root}/sources/*.c"
            "${root}/sources/*.mm" "${root}/sources/*.m")
    else()
        file(GLOB_RECURSE discovered CONFIGURE_DEPENDS RELATIVE "${root}"
            "${root}/sources/*.cpp" "${root}/sources/*.cc"
            "${root}/sources/*.cxx" "${root}/sources/*.c"
            "${root}/sources/*.mm" "${root}/sources/*.m")
    endif()
    list(FILTER discovered EXCLUDE REGEX "^sources/deprecated/")
    set(unclassified ${discovered})
    set(stale ${owned})
    if(owned)
        list(REMOVE_ITEM unclassified ${owned})
    endif()
    if(discovered)
        list(REMOVE_ITEM stale ${discovered})
    endif()
    if(unclassified OR stale)
        message(FATAL_ERROR
            "Production source ownership mismatch. Unclassified: ${unclassified}; stale: ${stale}")
    endif()
endfunction()

function(matterleast_select_desktop_mixed_sources out enable_ai enable_update)
    set(selected ${MATTERLEAST_DESKTOP_MIXED_SOURCES})
    if(enable_ai)
        list(APPEND selected ${MATTERLEAST_DESKTOP_AI_SOURCES})
    endif()
    if(enable_update)
        list(APPEND selected ${MATTERLEAST_DESKTOP_UPDATE_SOURCES})
    endif()
    set(${out} "${selected}" PARENT_SCOPE)
endfunction()

function(matterleast_validate_desktop_source_ownership root)
    set(model_relative)
    foreach(source IN LISTS MATTERLEAST_MODEL_SOURCES)
        file(RELATIVE_PATH relative "${root}" "${source}")
        list(APPEND model_relative "${relative}")
    endforeach()
    matterleast_check_source_ownership("${root}"
        ${MATTERLEAST_DESKTOP_MIXED_SOURCES}
        ${MATTERLEAST_DESKTOP_AI_SOURCES}
        ${MATTERLEAST_DESKTOP_UPDATE_SOURCES}
        ${MATTERLEAST_SPELLCHECK_SOURCES}
        ${MATTERLEAST_SPELLCHECK_MAC_SOURCES}
        ${MATTERLEAST_DESKTOP_ENTRYPOINT}
        ${MATTERLEAST_MCP_ENTRYPOINT}
        ${MATTERLEAST_LAUNCHER_ENTRYPOINT}
        ${MATTERLEAST_UPDATER_ENTRYPOINT}
        ${model_relative})
endfunction()
