# SPDX-License-Identifier: MIT

target_sources(matterleast-core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/AbstractPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/IndexedPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ChannelPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ThreadPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/FilteredPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/OutboxPostSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/QuotedReplyFormat.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/post/PostForwardPolicy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/post/PostPermalinkService.cpp")
