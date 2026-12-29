# SPDX-License-Identifier: MIT

target_sources(matterleast-core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/TimelineReadBinding.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/TimelineReadBinding.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/TimelineModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/TimelineModel.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/ProjectedUserStatusWatch.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/AbstractPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/IndexedPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ChannelPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ThreadPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/FilteredPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/OutboxPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/QuotedReplyFormat.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/MentionAutocomplete.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/post/PostForwardPolicy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/post/PostPermalinkService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/post/PostStructuredProjection.cpp")

if(TARGET matterleast-widgets)
    target_sources(matterleast-widgets PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelHeaderTextLabel.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/BookmarkBar.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/BookmarkPageDialog.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTopicEditDialog.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatArea.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaComposer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaFind.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatLinkHints.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaNavigation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaPostActions.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaProfile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaReadState.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaThreadTitle.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatAreaTyping.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChatLogWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/FormattingToolbarOverlay.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/PostListWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/QuotedAttachmentSummary.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/InlineThreadExcerpt.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/QuotedPostPreview.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/QuotedReplyController.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/AttachmentImageDialog.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/AttachmentImageDialog.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/MessageTextEditWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/NewPollDialog.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/OutgoingAttachmentList.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/OutgoingPostCreator.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/OutgoingPostCreatorClipboard.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/OutgoingPostCreatorImages.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/OutgoingPostCreatorPoll.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/outgoing-post/OutgoingPostCreatorPriority.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post-separator/PostDaySeparatorWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post-separator/PostSeparatorWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/ForwardPostDialog.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/InteractivePostWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/MessageContentWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/PostContextMenuRouter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/PostStructuredContent.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/PostWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/PostWidgetPermalinks.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/PostWidgetProfile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/ThreadSummaryWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/UserMentionChannelNames.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachedBinaryFile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachedImageFile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachedVideoFile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachmentBatchSave.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachmentMediaOpener.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachmentPresentation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/AttachmentSaveFile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/CompactAttachmentRow.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/PostAttachmentList.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/PostAttachmentListWidget.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/attachments/PostPoll.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/reactions/PostReaction.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/reactions/PostReactionList.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/post/reactions/ReactionQuickBarController.cpp")
endif()

# The recorder is shared by the two frontends, but is deliberately outside
# the headless core and optional for desktop distributions.
if(BUILD_MULTIMEDIA OR MATTERLEAST_BUILD_QUICK_FRONTEND)
    add_library(matterleast-voice STATIC outgoing-post/VoiceMessageRecorder.cpp
        outgoing-post/VoiceMessageRecorder.h)
    set_target_properties(matterleast-voice PROPERTIES AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(matterleast-voice PUBLIC Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Multimedia)
    target_compile_definitions(matterleast-voice PRIVATE MATTERLEAST_VOICE_RECORDING)
endif()
