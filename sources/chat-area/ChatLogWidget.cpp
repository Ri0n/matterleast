#include "ChatLogWidget.h"
#include "AttentionFlashLifetime.h"

#include <functional>
#include <algorithm>

#include <QLoggingCategory>
#include <QResizeEvent>
#include <QPushButton>
#include <QLabel>
#include <QHBoxLayout>
#include <QFrame>
#include <QClipboard>
#include <QApplication>
#include <QTimer>
#include <QScrollBar>
#include <QEvent>

#include "ChatArea.h"
#include "channel-tree/AttentionActivationPolicy.h"
#include "OutboxPostSource.h"
#include "backend/Backend.h"
#include "backend/ServerUiService.h"
#include "backend/FollowingModel.h"
#include "backend/PendingPostService.h"
#include "backend/ConversationsManager.h"
#include "backend/ThreadFollowService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "post/InteractivePostWidget.h"
#include "post/PostAuthorRunPolicy.h"
#include "post/PostDateBoundaryPresentation.h"
#include "post/PostWidget.h"
#include "post/PostSelectionPolicy.h"
#include "ui/IconUtils.h"
#include "ui/OverlayScrollBarManager.h"

namespace Mattermost {

namespace {

Q_LOGGING_CATEGORY(lcTimelineTrace, "mattermost.timeline.trace", QtWarningMsg)

const char* requestReasonName(LongListWidget::RequestReason reason)
{
    switch (reason) {
    case LongListWidget::RequestReason::Initial:
        return "initial";
    case LongListWidget::RequestReason::Scroll:
        return "scroll";
    case LongListWidget::RequestReason::Seek:
        return "seek";
    case LongListWidget::RequestReason::EnsureVisible:
        return "ensure-visible";
    }
    return "unknown";
}

const char* sourceName(const AbstractPostSource* source)
{
    return source ? source->metaObject()->className() : "none";
}

bool isAfter(const BackendPost& lhs, const BackendPost& rhs)
{
    if (lhs.create_at != rhs.create_at) {
        return lhs.create_at > rhs.create_at;
    }
    return lhs.id > rhs.id;
}

void acknowledgeChannelRead(Backend& backend, BackendChannel& channel)
{
    auto& sidebar = ConversationsManager::instance(backend);
    if (!sidebar.isChannelUnread(channel) && !sidebar.hasUnreadMention(channel.id)) {
        return;
    }

    sidebar.markChannelViewedLocally(channel);
    backend.markChannelAsViewed(channel);
}

} // namespace

ChatLogWidget::ChatLogWidget(QWidget* parent)
    : PostListWidget(parent)
{
    _attentionFlashLifetime = std::make_unique<AttentionFlashLifetime>();
    setDefaultItemHeight(96);
    readProgressTimer_ = new QTimer(this);
    readProgressTimer_->setObjectName(
        QStringLiteral("unreadProgressSyncTimer"));
    readProgressTimer_->setSingleShot(true);
    readProgressTimer_->setInterval(1500);
    connect(readProgressTimer_, &QTimer::timeout,
            this, &ChatLogWidget::flushReadProgress);
    previousScrollValue_ = verticalScrollBar()->value();
    connect(verticalScrollBar(), &QScrollBar::valueChanged,
            this, [this](int value) {
        if (value < previousScrollValue_) {
            autoUnreadHeadConsumed_ = false;
        }
        previousScrollValue_ = value;
    });

    connect(this, &LongListWidget::rangeRequested, this,
            [this](int first, int last, RequestReason reason, quint64 generation) {
        const Range visible = visibleRange();
        const Range concrete = materializedRange();
        qCDebug(lcTimelineTrace).nospace()
            << "RANGE_REQUEST list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " sourcePtr=" << static_cast<const void*>(postSource)
            << " requested=[" << first << ',' << last << ']'
            << " reason=" << requestReasonName(reason)
            << " generation=" << generation
            << " itemCount=" << itemCount()
            << " visible=[" << visible.first << ',' << visible.last << ']'
            << " materialized=[" << concrete.first << ',' << concrete.last << ']'
            << " materializedCount=" << materializedCount();

        if (!postSource) {
            finishRangeRequest(first, last);
            return;
        }
        postSource->requestRange(first, last, toSourceReason(reason), generation);
    });

    connect(this, &LongListWidget::visibleRangeChanged, this,
            [this](int first, int last) {
        qCDebug(lcTimelineTrace).nospace()
            << "VISIBLE_RANGE list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']'
            << " itemCount=" << itemCount();

        if (!postSource || first < 0 || first > 1 || !postSource->canRequestBeforeFirst()) {
            return;
        }
        postSource->requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 0);
    });

    connect(this, &LongListWidget::materializedRangeChanged, this,
            [this](int first, int last) {
        qCDebug(lcTimelineTrace).nospace()
            << "MATERIALIZED_RANGE list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']'
            << " count=" << materializedCount();
        if (_initialScrollBarPulsePending && first >= 0 && last >= first
            && OverlayScrollBarManager::pulse(*this)) {
            _initialScrollBarPulsePending = false;
        }
        scheduleNavigationFinalize();
        QTimer::singleShot(0, this, &ChatLogWidget::finalizeUnreadEdgeTarget);
    });

    connect(this, &LongListWidget::itemVisibilityChanged, this,
            [this](int, ItemVisibilities, VisibilityChangeReason) {
        scheduleReadCursorUpdate();
        refreshUnreadEdgeBadge();
    });

    // A direct user gesture wins even while semantic navigation is waiting for
    // the target widget to materialize. Once the real viewport lock exists,
    // LongListWidget releases it and the viewportLockReleased handler below
    // clears the same semantic state.
    connect(this, &LongListWidget::userScrollStarted, this, [this] {
        // A physical user gesture always supersedes a deferred unread seek.
        pendingUnreadIndex_ = -1;
        if (!navigationLockPending) {
            return;
        }
        navigationPostId.clear();
        pendingHighlightPostId.clear();
        navigationLogicalIndex = -1;
        navigationLockPending = false;
        navigationRecenterPending = false;
    });

    // LongListWidget owns the lock lifetime and recognizes all real user scroll
    // gestures. ChatLogWidget only drops the corresponding semantic post ID.
    connect(this, &LongListWidget::viewportLockReleased, this, [this] {
        qCDebug(lcTimelineTrace).nospace()
            << "VIEWPORT_LOCK_RELEASED list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " postId=" << navigationPostId
            << " index=" << navigationLogicalIndex;
        navigationPostId.clear();
        pendingHighlightPostId.clear();
        navigationLogicalIndex = -1;
        navigationLockPending = false;
        navigationRecenterPending = false;
        scheduleReadCursorUpdate();
    });
}

ChatLogWidget::~ChatLogWidget()
{
    if (backend) {
        ServerUiService::instance(*backend).unregisterEphemeralPostHandler(this);
    }
    // QObject's automatic receiver cleanup happens only in QObject::~QObject.
    // LongListWidget destroys materialized posts before then, after our C++
    // members have gone away. Disconnect row callbacks while they are alive.
    _attentionFlashLifetime.reset();
    for (const QMetaObject::Connection& connection : sourceConnections) {
        disconnect(connection);
    }
}

void ChatLogWidget::configure(Backend& backendInstance, ChatArea& chatAreaInstance)
{
    backend = &backendInstance;
    chatArea = &chatAreaInstance;

    ServerUiService::instance(backendInstance).registerEphemeralPostHandler(
        this, [this](const QJsonObject& post) {
            return receiveEphemeralMention(post);
        });

    // A main conversation's oldest edge is not a useful permanent destination:
    // channel history keeps extending backwards as it is loaded. Threads are
    // bounded semantic conversations, so they keep the generic top-edge action.
    OverlayScrollBarManager::setScrollToStartButtonEnabled(
        *this, chatAreaInstance.isThread);

    // Both the badge and semantic bottom-action are generic overlay hooks.
    // ChatLogWidget supplies the meaning, not OverlayScrollBarManager.
    auto& sidebar = ConversationsManager::instance(backendInstance);
    lastServerBoundarySeen_ = sidebar.channelLastViewedTime(
        chatAreaInstance.getChannel().id);
    connect(&sidebar, &ConversationsManager::channelActivityChanged, this,
            [this](const QString& id) {
        if (!chatArea || chatArea->getChannel().id != id) {
            return;
        }
        lastServerBoundarySeen_ =
            ConversationsManager::instance(*backend).channelLastViewedTime(id);
        refreshUnreadEdgeBadge();
    });
    connect(&sidebar, &ConversationsManager::channelUnreadRewound, this,
            [this](const QString& channelId, const QString& postId) {
        if (!chatArea || chatArea->isThread
            || chatArea->getChannel().id != channelId) {
            return;
        }
        // Unlike a partial read checkpoint, a real mark-as-unread rewinds
        // the cursor and invalidates any previously observed high-water.
        observedReadAt_ = 0;
        observedReadPostId_.clear();
        readProgressSentAt_ = 0;
        ++readProgressGeneration_;
        readProgressInFlight_ = false;
        readProgressTimer_->stop();
        manualUnreadTail_ = true;
        autoUnreadHeadConsumed_ = false;
        manualUnreadGate_.markUnread(
            postId, isPostLowerEdgeVisible(postId));
    });
    connect(&FollowingModel::instance(backendInstance),
            &FollowingModel::changed, this,
            &ChatLogWidget::refreshUnreadEdgeBadge);
    refreshUnreadEdgeBadge();
}

void ChatLogWidget::setSource(AbstractPostSource* sourceInstance)
{
    if (postSource == sourceInstance) {
        return;
    }

    qCDebug(lcTimelineTrace).nospace()
        << "SET_SOURCE list=" << static_cast<const void*>(this)
        << " old=" << sourceName(postSource)
        << " oldPtr=" << static_cast<const void*>(postSource)
        << " new=" << sourceName(sourceInstance)
        << " newPtr=" << static_cast<const void*>(sourceInstance)
        << " newCount=" << (sourceInstance ? sourceInstance->itemCount() : 0);

    clearNavigationLock();
    // A reused list must not accept a late completion from its old source.
    _attentionFlashLifetime = std::make_unique<AttentionFlashLifetime>();
    manualUnreadGate_.clear();
    manualUnreadHighWaterPostId_.clear();
    manualUnreadHighWaterCreateAt_ = 0;
    manualUnreadExitedViewport_ = false;
    manualUnreadTail_ = false;
    autoUnreadHeadConsumed_ = false;
    pendingUnreadIndex_ = -1;
    observedReadAt_ = 0;
    observedReadPostId_.clear();
    readProgressSentAt_ = 0;
    ++readProgressGeneration_;
    readProgressInFlight_ = false;
    readProgressTimer_->stop();
    for (const QMetaObject::Connection& connection : sourceConnections) {
        disconnect(connection);
    }
    sourceConnections.clear();
    postSource = sourceInstance;

    setItemCount(postSource ? postSource->itemCount() : 0);
    if (!postSource) {
        refreshUnreadEdgeBadge();
        return;
    }

    reconnectSource();
    for (int index = 0; index < postSource->itemCount(); ++index) {
        if (postSource->isAvailable(index)) {
            setRangeAvailable(index, index, true);
        }
    }
    scheduleAuthorRunRefresh();
    scheduleReadCursorUpdate();
    refreshUnreadEdgeBadge();
}

PostWidget* ChatLogWidget::findPost(const QString& postId) const
{
    if (!postSource || postId.isEmpty()) {
        return nullptr;
    }
    const int index = postSource->indexOfPost(postId);
    return index >= 0 ? qobject_cast<PostWidget*>(itemWidget(index)) : nullptr;
}

bool ChatLogWidget::captureSemanticViewportBookmark(
    SemanticViewportBookmark& result) const
{
    result = {};
    if (!postSource || itemCount() <= 0) return false;

    const bool atEnd = isAtEnd();
    const auto point = atEnd ? SemanticAnchorPoint::ItemBottom
                             : SemanticAnchorPoint::ItemCenter;
    const Range visible = visibleRange();
    if (!visible.isValid()) return false;

    auto choose = [this, &result, point](int index) {
        if (index < 0 || isLocalPresentationIndex(index) || !itemWidget(index))
            return false;
        // Only a concrete, measured post can supply a trustworthy geometry
        // anchor. Estimated rows do not count as seen inside the viewport.
        BackendPost* post = postSource->postAt(index);
        if (!post || post->id.isEmpty()) return false;
        qreal fraction = 0;
        if (!captureSemanticAnchorFraction(index, point, fraction)) return false;
        result.postId = post->id;
        result.point = point;
        result.fraction = fraction;
        return true;
    };

    if (atEnd) {
        for (int index = visible.last; index >= visible.first; --index) {
            if (choose(index)) return true;
        }
        return false;
    }
    const int center = viewportCenterIndex();
    if (center >= visible.first && center <= visible.last && choose(center)) {
        return true;
    }
    for (int distance = 1; distance <= visible.count(); ++distance) {
        if (center - distance >= visible.first && choose(center - distance)) return true;
        if (center + distance <= visible.last && choose(center + distance)) return true;
    }
    return false;
}

bool ChatLogWidget::restoreSemanticViewportBookmark(
    const SemanticViewportBookmark& bookmark)
{
    if (!postSource || !bookmark.isValid()) return false;
    const auto alignment = bookmark.point == SemanticAnchorPoint::ItemBottom
        ? Alignment::Bottom : Alignment::Center;
    // The saved identity can initially occupy a provisional (unrenderable)
    // thread index. Keep its semantic offset while the source requests and
    // confirms the surrounding server window.
    return lockNavigationToPost(bookmark.postId, alignment, 0, bookmark);
}

bool ChatLogWidget::captureViewportBookmark(QString& postId,
                                            qreal* topFraction) const
{
    postId.clear();
    if (!postSource || itemCount() <= 0) {
        return false;
    }

    auto choose = [this, &postId, topFraction](int index) {
        if (index < 0 || isLocalPresentationIndex(index)) {
            return false;
        }
        BackendPost* post = postSource->postAt(index);
        if (!post || post->id.isEmpty()) {
            return false;
        }
        qreal fraction = 0;
        if (topFraction && !captureSemanticAnchorFraction(
                index, SemanticAnchorPoint::ItemCenter, fraction)) {
            return false;
        }
        postId = post->id;
        if (topFraction) *topFraction = fraction;
        return true;
    };

    if (choose(viewportCenterIndex())) {
        return true;
    }

    // A sparse estimated window may have no body at the centre; use the
    // nearest concrete visible post while retaining its actual viewport Y.
    const Range visible = visibleRange();
    if (!visible.isValid()) {
        return false;
    }
    const int center = (visible.first + visible.last) / 2;
    for (int distance = 0; distance <= visible.count(); ++distance) {
        if (center - distance >= visible.first && choose(center - distance)) {
            return true;
        }
        if (distance != 0 && center + distance <= visible.last
            && choose(center + distance)) {
            return true;
        }
    }
    return false;
}

bool ChatLogWidget::restoreViewportBookmark(const QString& postId,
                                            std::optional<qreal> topFraction)
{
    if (!postSource || postId.isEmpty()) {
        return false;
    }

    // Reuse the measured-row semantic navigation path, but deliberately do not
    // request a navigation flash for an ordinary channel revisit.
    if (topFraction) {
        return lockNavigationToPost(postId, Alignment::Center, 0,
            SemanticViewportBookmark{postId, SemanticAnchorPoint::ItemCenter,
                                     *topFraction});
    }
    return lockNavigationToPost(postId, Alignment::Center, 0);
}

bool ChatLogWidget::ensurePostVisible(const QString& postId, Alignment alignment)
{
    if (!postSource || postId.isEmpty()) {
        return false;
    }
    const int index = postSource->ensurePostIndex(postId);
    if (index < 0 || !postSource->isAuthoritativeRow(index)) {
        return false;
    }

    // Once semantic navigation established a viewport lock, repeated
    // ensure/go-to calls must not re-apply Center/Top and move the post again.
    // Only an authoritative identity remap updates the locked logical index.
    if (navigationPostId == postId && hasViewportLock()) {
        if (index != navigationLogicalIndex) {
            if (!remapViewportLockedItem(index)) {
                return false;
            }
            navigationLogicalIndex = index;
        }
        return true;
    }

    scrollToIndex(index, alignment);
    return true;
}

void ChatLogWidget::flashVisibleAttention()
{
    if (!backend || !chatArea || !postSource || !isVisible()
        || !chatArea->isActiveWindow()
        || !chatArea->property("sessionBookmark").toString().isEmpty()) {
        return;
    }

    const QString channelId = chatArea->getChannel().id;
    const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
    const auto& entries = FollowingModel::instance(*backend).entries();
    const std::uint64_t channelLastViewed =
        ConversationsManager::instance(*backend).channelLastViewedTime(channelId);

    // The virtual list owns the actual visible geometry. Neither Attention nor
    // this method requests missing posts, changes scroll position or creates a
    // hidden tab's ChatArea.
    for (int index : materializedIndices()) {
        if (isLocalPresentationIndex(index)
            || !itemVisibility(index).testFlag(ItemVisibility::Body)
            || !postSource->isAuthoritativeRow(index)) {
            continue;
        }

        BackendPost* post = postSource->postAt(index);
        auto* widget = dynamic_cast<InteractivePostWidget*>(itemWidget(index));
        if (!post || !widget || post->id.isEmpty()
            || _attentionFlashLifetime->isFlashing(post->id)) {
            continue;
        }

        bool matches = false;
        for (const FollowingModel::Entry& entry : entries) {
            if (entry.channelId != channelId) {
                continue;
            }
            const int firstUnreadIndex =
                entry.firstUnreadPostId.isEmpty()
                ? -1 : postSource->indexOfPost(entry.firstUnreadPostId);
            const bool firstUnreadOrLater =
                firstUnreadIndex >= 0
                && postSource->isAuthoritativeRow(firstUnreadIndex)
                && index >= firstUnreadIndex;
            if (shouldFlashAttentionPost(entry,
                    AttentionViewportPost {
                        channelId, threadId, post->id, post->root_id,
                        post->create_at, channelLastViewed, firstUnreadOrLater
                    })) {
                matches = true;
                break;
            }
        }
        if (!matches) {
            continue;
        }

        const QString postId = post->id;
        if (!_attentionFlashLifetime->begin(*widget, postId)) {
            continue;
        }
        QPointer<ChatLogWidget> guard(this);
        QPointer<AttentionFlashLifetime> lifetime(_attentionFlashLifetime.get());
        widget->animateNavigationHighlight([guard, lifetime, postId] {
            // ChatLogWidget's QObject remains valid while its C++ fields are
            // being destroyed. The lifetime context is explicitly deleted
            // first, so this also protects against that destruction window.
            if (!lifetime || !guard) {
                return;
            }
            lifetime->finish(postId);
            // A post may have been scrolled away or this window deactivated
            // during the animation. Read acknowledgement remains a fact about
            // the currently visible lower edge, never a timer alone.
            if (guard->isPostLowerEdgeVisible(postId)
                && guard->chatArea && guard->chatArea->isActiveWindow()) {
                if (!guard->chatArea->isThread && guard->backend) {
                    FollowingModel::instance(*guard->backend)
                        .acknowledgeVisibleSyntheticMention(
                            guard->chatArea->getChannel().id, postId);
                }
                guard->refreshReadState();
            }
        });
    }
}

void ChatLogWidget::highlightPost(const QString& postId)
{
    if (!postSource || postId.isEmpty()) {
        return;
    }

    const int index = postSource->indexOfPost(postId);
    if (index >= 0 && !postSource->isAuthoritativeRow(index)) {
        return;
    }

    if (PostWidget* widget = findPost(postId)) {
        widget->setFocus(Qt::OtherFocusReason);
        if (auto* interactive = dynamic_cast<InteractivePostWidget*>(widget)) {
            interactive->animateNavigationHighlight();
        }
        widget->update();
        if (pendingHighlightPostId == postId) {
            pendingHighlightPostId.clear();
        }
        return;
    }

    // Semantic navigation can request the visual cue before LongListWidget has
    // materialized the newly loaded target. Keep only the latest target and
    // deliver the cue after the same post becomes a concrete widget.
    pendingHighlightPostId = postId;
    scheduleNavigationFinalize();
}

void ChatLogWidget::refreshPost(const QString& postId)
{
    if (!postSource || postId.isEmpty()) {
        return;
    }

    const int index = postSource->indexOfPost(postId);
    if (isLocalPresentationIndex(index)) {
        return;
    }
    PostWidget* widget = findPost(postId);
    BackendPost* post = index >= 0 ? postSource->postAt(index) : nullptr;
    if (!widget || !post) {
        return;
    }

    // BackendPost is the model object already referenced by PostWidget. Refresh
    // presentation in-place so focus, selection, hover and navigation animation
    // survive ordinary data updates.
    if (post->isDeleted) {
        widget->markAsDeleted();
        scheduleAuthorRunRefresh();
        return;
    }

    widget->setEdited(post->message);
    widget->updateReactions();
    if (chatArea && !chatArea->isThread && post->root_id.isEmpty()) {
        widget->addThreadButton();
    }
    itemsChanged(index, index);
    scheduleAuthorRunRefresh();
}

void ChatLogWidget::followOwnPost(const QString& postId)
{
    // This policy belongs to the Mattermost-specific list, not to the generic
    // LongListWidget: a locally confirmed outgoing post means the user wants the
    // live edge even if the list was not considered sticky-bottom a moment ago.
    // Defer one event-loop turn so source insertion and availability signals have
    // completed before the final content height is used.
    QTimer::singleShot(0, this, [this, postId] {
        if (!postSource || postId.isEmpty() || postSource->indexOfPost(postId) < 0) {
            return;
        }
        qCDebug(lcTimelineTrace).nospace()
            << "FOLLOW_OWN_POST list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " postId=" << postId;
        clearNavigationLock();
        // Optimistic tail insertion deliberately preserves the old concrete
        // viewport so the pending row can settle just below it. Reveal that
        // nearby tail with a short programmatic animation; LongListWidget falls
        // back to an immediate jump if the user sent from far back in history.
        if (!isAtEnd()) {
            scrollToEndAnimated();
        }
        scheduleReadCursorUpdate();
    });
}

void ChatLogWidget::refreshReadState()
{
    scheduleReadCursorUpdate();
    refreshUnreadEdgeBadge();
}

bool ChatLogWidget::event(QEvent* event)
{
    if (event->type() == OverlayScrollToEndEvent::eventType()
        && navigateToUnreadEdge()) {
        event->accept();
        return true;
    }
    return PostListWidget::event(event);
}

uint64_t ChatLogWidget::unreadEdgeCount() const
{
    if (!backend || !chatArea || !postSource) {
        return 0;
    }
    const QString channelId = chatArea->getChannel().id;
    const FollowingModel::Entry* entry =
        FollowingModel::instance(*backend).findEntry(
            channelId, chatArea->isThread ? chatArea->root_id : QString());
    uint64_t count = chatArea->isThread
        ? (entry ? static_cast<uint64_t>(std::max(0, entry->unreadReplies)) : 0)
        : ConversationsManager::instance(*backend).channelUnreadMessageCount(
              chatArea->getChannel(), true);

    // Local viewport progress wins over a server count that has not yet been
    // sent/acknowledged. Source rows represent real server posts except for
    // transient outbox items, excluded by authoritativeItemCount().
    if (count && !observedReadPostId_.isEmpty()) {
        const int index = postSource->indexOfPost(observedReadPostId_);
        if (index >= 0 && postSource->isAuthoritativeRow(index)) {
            const int remaining = std::max(0,
                postSource->authoritativeItemCount() - index - 1);
            count = std::min(count, static_cast<uint64_t>(remaining));
        }
    }
    return count;
}

void ChatLogWidget::refreshUnreadEdgeBadge()
{
    const uint64_t count = unreadEdgeCount();
    const QString label = count ? QString::number(count) : QString();
    if (property("mattermostOverlayBottomBadgeText").toString() != label) {
        setProperty("mattermostOverlayBottomBadgeText", label);
    }
}

int ChatLogWidget::firstUnreadEdgeIndex() const
{
    if (!postSource) {
        return -1;
    }
    const uint64_t unreadCount = unreadEdgeCount();
    const int count = postSource->authoritativeItemCount();
    if (!unreadCount || !count) {
        return -1;
    }
    if (!observedReadPostId_.isEmpty()) {
        const int index = postSource->indexOfPost(observedReadPostId_);
        if (index >= 0 && index + 1 < count) {
            return index + 1;
        }
    }
    const QString threadId = chatArea && chatArea->isThread
        ? chatArea->root_id : QString();
    if (chatArea && backend) {
        if (const auto* entry = FollowingModel::instance(*backend).findEntry(
                chatArea->getChannel().id, threadId)) {
            if (!entry->firstUnreadPostId.isEmpty()) {
                const int index = postSource->indexOfPost(entry->firstUnreadPostId);
                if (index >= 0 && postSource->isAuthoritativeRow(index)) {
                    return index;
                }
            }
        }
    }
    return static_cast<int>(
        count - std::min(static_cast<uint64_t>(count), unreadCount));
}

bool ChatLogWidget::navigateToUnreadEdge()
{
    if (!postSource || !chatArea || unreadEdgeCount() == 0) {
        return false; // Let the generic overlay jump to the bottom.
    }
    if (autoUnreadHeadConsumed_ && !manualUnreadTail_) {
        pendingUnreadIndex_ = -1;
        scrollToEnd();
        scheduleReadCursorUpdate();
        return true;
    }

    const int first = firstUnreadEdgeIndex();
    if (first < 0 || first >= postSource->authoritativeItemCount()) {
        return false;
    }
    pendingUnreadIndex_ = first;
    auto* target = qobject_cast<PostWidget*>(itemWidget(first));
    // An unloaded row has only an estimated height. Start at its top so a
    // potentially oversized post is never prematurely consumed at its bottom;
    // once measured, finalizeUnreadEdgeTarget places fitting posts at bottom.
    const Alignment initialAlignment = !target
        || target->height() > viewport()->height()
        ? Alignment::Top : Alignment::Bottom;
    scrollToIndex(first, initialAlignment);
    QTimer::singleShot(0, this, &ChatLogWidget::finalizeUnreadEdgeTarget);
    return true;
}

void ChatLogWidget::finalizeUnreadEdgeTarget()
{
    if (!postSource || pendingUnreadIndex_ < 0) {
        return;
    }
    const int index = pendingUnreadIndex_;
    auto* widget = qobject_cast<PostWidget*>(itemWidget(index));
    BackendPost* post = postSource->postAt(index);
    if (!widget || !post || !postSource->isAuthoritativeRow(index)) {
        return;
    }
    const Alignment alignment = widget->height() > viewport()->height()
        ? Alignment::Top : Alignment::Bottom;
    if (lockNavigationToPost(post->id, alignment, 0)) {
        pendingUnreadIndex_ = -1;
    }
}

bool ChatLogWidget::lockNavigationToPost(const QString& postId,
                                         Alignment alignment,
                                         int quietPeriodMs,
                                         std::optional<SemanticViewportBookmark> semanticBookmark)
{
    if (!postSource || postId.isEmpty()) {
        clearNavigationLock();
        return false;
    }

    const int index = postSource->ensurePostIndex(postId);
    // Explicit navigation still requires an authoritative position. Reopening
    // a tab, however, can start from a provisional logical slot whose identity
    // and measured offset are already known. The source then loads context and
    // corrects the index before materializing its PostWidget.
    if (index < 0 || (!semanticBookmark && !postSource->isAuthoritativeRow(index))) {
        clearNavigationLock();
        return false;
    }

    // Drop the old physical lock before assigning the new semantic target;
    // viewportLockReleased is allowed to clear only the previous navigation.
    clearViewportLock();
    navigationPostId = postId;
    navigationLogicalIndex = index;
    navigationAlignment = alignment;
    _navigationSemanticBookmark = semanticBookmark;
    navigationQuietPeriodMs = std::max(0, quietPeriodMs);
    navigationLockPending = true;
    navigationRecenterPending = false;

    // First move the correct logical identity into the materialization window.
    // At this point its height may still be the generic 96px estimate. The real
    // Center/Top/Bottom lock is installed only after createItemWidget() has run
    // and LongListWidget has measured the concrete post.
    if (!itemWidget(index)) {
        scrollToIndex(index, alignment);
        scheduleNavigationFinalize();
        return true;
    }

    return finalizeNavigationLock();
}

bool ChatLogWidget::finalizeNavigationLock()
{
    if (!postSource || navigationPostId.isEmpty()) {
        return false;
    }

    const int index = postSource->indexOfPost(navigationPostId);
    if (index < 0) {
        return false;
    }
    navigationLogicalIndex = index;

    if (!itemWidget(index)) {
        if (navigationLockPending) {
            scrollToIndex(index, navigationAlignment);
        }
        return false;
    }

    if (navigationLockPending || navigationRecenterPending || !hasViewportLock()) {
        navigationLockPending = false;
        navigationRecenterPending = false;
        const bool anchored = _navigationSemanticBookmark
            ? lockViewportToSemanticAnchor(
                index, _navigationSemanticBookmark->point,
                _navigationSemanticBookmark->fraction, navigationQuietPeriodMs)
            : lockViewportToItem(index, navigationAlignment, navigationQuietPeriodMs);
        if (!anchored) {
            return false;
        }
    }

    if (pendingHighlightPostId == navigationPostId) {
        highlightPost(pendingHighlightPostId);
    }
    scheduleReadCursorUpdate();
    return true;
}

void ChatLogWidget::scheduleNavigationFinalize()
{
    if ((!navigationLockPending && !navigationRecenterPending
         && pendingHighlightPostId.isEmpty())
        || (!postSource && pendingHighlightPostId.isEmpty())) {
        return;
    }

    QTimer::singleShot(0, this, [this] {
        if (navigationLockPending || navigationRecenterPending) {
            finalizeNavigationLock();
        }
        if (!pendingHighlightPostId.isEmpty()) {
            highlightPost(pendingHighlightPostId);
        }
    });
}

bool ChatLogWidget::shouldContinueAuthorRun(int index) const
{
    if (!postSource || index <= 0 || index >= postSource->itemCount()) {
        return false;
    }

    // Sparse/paged history must be conservative. If the immediately preceding
    // presented row is not available yet, the current post is temporarily the
    // start of a run. range/body availability will schedule a re-evaluation.
    if (!postSource->isAvailable(index)
        || !postSource->isAvailable(index - 1)) {
        return false;
    }

    BackendPost* current = postSource->postAt(index);
    BackendPost* previous = postSource->postAt(index - 1);
    return current && previous
        && PostAuthorRunPolicy::continues(*previous, *current);
}

void ChatLogWidget::applyAuthorRunPresentation(int index, PostWidget& widget)
{
    // All conversation timelines, including threads, show the first post of
    // each local calendar day with a date divider. Timestamp presentation is
    // independent: threads continue to show their relative post times.
    QDate boundary;
    if (chatArea && postSource
        && index >= 0 && index < postSource->itemCount()
        && postSource->isAvailable(index)) {
        const BackendPost* previous = index > 0 && postSource->isAvailable(index - 1)
            ? postSource->postAt(index - 1) : nullptr;
        boundary = PostDateBoundaryPresentation::boundaryDate(
            widget.post, previous, index == 0);
    }
    widget.setDayBoundary(boundary);
    widget.setAuthorRunContinuation(shouldContinueAuthorRun(index));
}

void ChatLogWidget::refreshMaterializedAuthorRuns()
{
    if (!postSource) {
        return;
    }

    // Recompute from the current presented sequence instead of carrying a
    // cached "first" bit. Insert/remove/filter/page operations can make either
    // side of a seam change classification without recreating the surviving row.
    for (int index : materializedIndices()) {
        auto* widget = qobject_cast<PostWidget*>(itemWidget(index));
        if (widget) {
            applyAuthorRunPresentation(index, *widget);
        }
    }
}

void ChatLogWidget::scheduleAuthorRunRefresh()
{
    if (authorRunRefreshPending_) {
        return;
    }
    authorRunRefreshPending_ = true;
    QTimer::singleShot(0, this, [this] {
        authorRunRefreshPending_ = false;
        refreshMaterializedAuthorRuns();
    });
}

void ChatLogWidget::scheduleReadCursorUpdate()
{
    if (readCursorUpdatePending_) {
        return;
    }
    readCursorUpdatePending_ = true;
    QTimer::singleShot(0, this, [this] {
        readCursorUpdatePending_ = false;
        updateReadCursorFromVisibility();
    });
}

void ChatLogWidget::updateReadCursorFromVisibility()
{
    if (!backend || !chatArea || !postSource || !chatArea->isVisible()
        || !chatArea->isActiveWindow()
        || !chatArea->property("sessionBookmark").toString().isEmpty()) {
        return;
    }

    // Reading is a viewport fact, not a navigation fact. LongListWidget owns
    // pixels and translates concrete geometry into ItemVisibility. Among posts
    // whose Bottom edge is visible, advance through the newest semantic
    // (create_at, id) boundary.
    int readIndex = -1;
    BackendPost* readPost = nullptr;
    for (int index : materializedIndices()) {
        if (isLocalPresentationIndex(index)) {
            continue;
        }
        if (!itemVisibility(index).testFlag(ItemVisibility::Bottom)) {
            continue;
        }
        BackendPost* post = postSource->postAt(index);
        if (!post || post->id.isEmpty()) {
            continue;
        }
        if (!readPost || isAfter(*post, *readPost)) {
            readIndex = index;
            readPost = post;
        }
    }

    if (manualUnreadGate_.active()) {
        const QString gatedPostId = manualUnreadGate_.postId();
        const int gatedIndex = postSource->indexOfPost(gatedPostId);
        if (gatedIndex < 0) {
            manualUnreadGate_.clear();
            manualUnreadTail_ = false;
            manualUnreadHighWaterPostId_.clear();
            manualUnreadHighWaterCreateAt_ = 0;
            manualUnreadExitedViewport_ = false;
        } else {
            const auto phaseBefore = manualUnreadGate_.phase();
            const bool lowerEdgeVisible = isPostLowerEdgeVisible(gatedPostId);
            const bool blocked = manualUnreadGate_.update(lowerEdgeVisible);
            if (phaseBefore == ManualUnreadVisibilityGate::Phase::WaitForExit
                && manualUnreadGate_.phase()
                    == ManualUnreadVisibilityGate::Phase::WaitForEntry) {
                manualUnreadExitedViewport_ = true;
            }

            if (blocked) {
                BackendPost* gatedPost = postSource->postAt(gatedIndex);
                if (manualUnreadExitedViewport_ && readPost && gatedPost
                    && isAfter(*readPost, *gatedPost)) {
                    const bool afterHighWater = manualUnreadHighWaterPostId_.isEmpty()
                        || readPost->create_at > manualUnreadHighWaterCreateAt_
                        || (readPost->create_at == manualUnreadHighWaterCreateAt_
                            && readPost->id > manualUnreadHighWaterPostId_);
                    if (afterHighWater) {
                        manualUnreadHighWaterPostId_ = readPost->id;
                        manualUnreadHighWaterCreateAt_ = readPost->create_at;
                    }
                }

                qCDebug(lcTimelineTrace).nospace()
                    << "READ_CURSOR_MANUAL_UNREAD_BLOCK list="
                    << static_cast<const void*>(this)
                    << " post=" << gatedPostId
                    << " lowerEdgeVisible=" << lowerEdgeVisible
                    << " highWater=" << manualUnreadHighWaterPostId_;
                return;
            }

            // Mark-as-unread intentionally suppresses cursor updates while its
            // visible marker is being moved out and back into the viewport. Do
            // not throw away the newer posts that were genuinely read during
            // that excursion: once the marker is re-entered, resume from the
            // newest lower edge observed after it left the viewport.
            if (!manualUnreadHighWaterPostId_.isEmpty()) {
                const int highWaterIndex =
                    postSource->indexOfPost(manualUnreadHighWaterPostId_);
                BackendPost* highWaterPost = highWaterIndex >= 0
                    ? postSource->postAt(highWaterIndex) : nullptr;
                if (highWaterPost && (!readPost || isAfter(*highWaterPost, *readPost))) {
                    readIndex = highWaterIndex;
                    readPost = highWaterPost;
                }
                qCDebug(lcTimelineTrace).nospace()
                    << "READ_CURSOR_MANUAL_UNREAD_RELEASE list="
                    << static_cast<const void*>(this)
                    << " marker=" << gatedPostId
                    << " highWater=" << manualUnreadHighWaterPostId_
                    << " effective=" << (readPost ? readPost->id : QString());
            }
            manualUnreadHighWaterPostId_.clear();
            manualUnreadHighWaterCreateAt_ = 0;
            manualUnreadExitedViewport_ = false;
            // The server represents an explicit unread marker as the start of
            // the same continuous unread suffix. Once the visibility gate
            // releases the marker, subsequent navigation uses the ordinary
            // automatic-head rule rather than a separate unread island.
            manualUnreadTail_ = false;
        }
    }

    if (!readPost || readIndex < 0) {
        return;
    }

    // The automatic unread-head shortcut becomes armed only when that
    // specific first unread post's lower edge was actually visible. Merely
    // positioning a newer row in the viewport cannot consume the head.
    const int firstUnreadIndex = firstUnreadEdgeIndex();
    if (!manualUnreadTail_ && !autoUnreadHeadConsumed_
        && firstUnreadIndex >= 0 && firstUnreadIndex <= readIndex
        && itemVisibility(firstUnreadIndex).testFlag(ItemVisibility::Bottom)) {
        autoUnreadHeadConsumed_ = true;
    }
    if (readPost->create_at > observedReadAt_) {
        observedReadAt_ = readPost->create_at;
        observedReadPostId_ = readPost->id;
    }
    refreshUnreadEdgeBadge();
    queueReadProgress(*readPost, readIndex);

    BackendChannel& channel = chatArea->getChannel();
    auto& followingModel = FollowingModel::instance(*backend);
    auto& sidebar = ConversationsManager::instance(*backend);
    const int authoritativeCount = postSource->authoritativeItemCount();
    const bool sourceTailRead = readIndex == authoritativeCount - 1;
    const bool rootUnreadConversation = sidebar.usesRootUnreadCounts(channel);

    qCDebug(lcTimelineTrace).nospace()
        << "READ_CURSOR list=" << static_cast<const void*>(this)
        << " source=" << sourceName(postSource)
        << " channel=" << channel.id
        << " thread=" << (chatArea->isThread ? chatArea->root_id : QString())
        << " post=" << readPost->id
        << " createAt=" << readPost->create_at
        << " index=" << readIndex
        << " sourceTailRead=" << sourceTailRead;

    if (chatArea->isThread) {
        const bool threadAtEnd = sourceTailRead
            && postSource->isPostPositionAuthoritative(readPost->id);

        const FollowingModel::Entry* threadEntry =
            followingModel.findEntry(channel.id, chatArea->root_id);
        const bool shouldAcknowledgeThread = threadAtEnd && threadEntry
            && (threadEntry->requiresAttention()
                || threadEntry->resumeState == FollowingModel::ResumeState::FirstUnread);
        const QString threadTeamId = threadEntry ? threadEntry->teamId : QString();

        followingModel.observeReadThrough(channel.id, chatArea->root_id,
                                          *readPost, threadAtEnd);

        if (shouldAcknowledgeThread && !threadTeamId.isEmpty()) {
            const FollowingModel::Entry* current =
                followingModel.findEntry(channel.id, chatArea->root_id);
            if (current && current->resumeState == FollowingModel::ResumeState::AtEnd) {
                followingModel.markThreadRead(threadTeamId, chatArea->root_id);
            }
        }

        // With CRT root counters, replies are owned by the thread unread
        // domain and must not advance or acknowledge the parent DM/GM. On
        // servers/modes where replies still count for the channel, preserve
        // the legacy whole-conversation behavior.
        if ((channel.type == BackendChannel::directChannel
             || channel.type == BackendChannel::groupChannel)
            && !rootUnreadConversation) {
            const bool channelAtEnd = threadAtEnd
                && (channel.last_post_at == 0
                    || readPost->create_at >= channel.last_post_at);
            followingModel.observeReadThrough(channel.id, QString(),
                                              *readPost, channelAtEnd);
            if (channelAtEnd) {
                acknowledgeChannelRead(*backend, channel);
            }
        }
        return;
    }

    // The main ChannelPostSource contains roots only. When CRT root counters
    // define parent unread state, compare its tail with last_root_post_at; a
    // newer hidden reply belongs to the thread domain and must not keep a
    // DM/GM permanently unread. With CRT off (or root counters unavailable),
    // replies still belong to the whole conversation and last_post_at remains
    // the correct acknowledgement watermark.
    bool channelAtEnd = sourceTailRead;
    if (channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel) {
        const uint64_t conversationTail = rootUnreadConversation
            ? channel.last_root_post_at : channel.last_post_at;
        channelAtEnd = channelAtEnd
            && (conversationTail == 0
                || readPost->create_at >= conversationTail);
    }

    const bool unreadBefore = sidebar.isChannelUnread(channel);
    const bool mentionedBefore = sidebar.hasUnreadMention(channel.id);
    followingModel.observeReadThrough(
        channel.id, QString(), *readPost, channelAtEnd, rootUnreadConversation);
    if (channelAtEnd) {
        acknowledgeChannelRead(*backend, channel);
    }

    const FollowingModel::Entry* remaining = followingModel.findEntry(channel.id);
    qCDebug(lcTimelineTrace).nospace()
        << "READ_CHANNEL_DECISION list=" << static_cast<const void*>(this)
        << " channel=" << channel.id
        << " sourceTailRead=" << sourceTailRead
        << " rootUnreadCounts=" << rootUnreadConversation
        << " readPostAt=" << readPost->create_at
        << " lastRootPostAt=" << channel.last_root_post_at
        << " lastPostAt=" << channel.last_post_at
        << " channelAtEnd=" << channelAtEnd
        << " unreadBefore=" << unreadBefore
        << " mentionedBefore=" << mentionedBefore
        << " unreadAfter=" << sidebar.isChannelUnread(channel)
        << " mentionedAfter=" << sidebar.hasUnreadMention(channel.id)
        << " modelAttentionAfter=" << (remaining && remaining->requiresAttention())
        << " modelResumeState=" << (remaining ? static_cast<int>(remaining->resumeState) : -1)
        << " modelFirstUnread=" << (remaining ? remaining->firstUnreadPostId : QString());
}

bool ChatLogWidget::isPostLowerEdgeVisible(const QString& postId) const
{
    if (!postSource || postId.isEmpty()) {
        return false;
    }
    const int index = postSource->indexOfPost(postId);
    return index >= 0
        && itemVisibility(index).testFlag(ItemVisibility::Bottom);
}

void ChatLogWidget::queueReadProgress(const BackendPost& post, int index)
{
    if (!backend || !chatArea || !postSource || manualUnreadGate_.active()
        || readProgressInFlight_ || unreadEdgeCount() == 0
        || index >= postSource->authoritativeItemCount() - 1) {
        // Reaching the authoritative tail already uses the full-read API.
        if (readProgressTimer_
            && index >= postSource->authoritativeItemCount() - 1) {
            readProgressTimer_->stop();
        }
        return;
    }
    if (post.create_at > readProgressSentAt_) {
        readProgressTimer_->start();
    }
}

void ChatLogWidget::flushReadProgress()
{
    if (!backend || !chatArea || !postSource
        || readProgressInFlight_ || manualUnreadGate_.active()
        || observedReadPostId_.isEmpty()
        || observedReadAt_ <= readProgressSentAt_) {
        return;
    }
    const int index = postSource->indexOfPost(observedReadPostId_);
    if (index < 0 || !postSource->isAuthoritativeRow(index)
        || index >= postSource->authoritativeItemCount() - 1) {
        return; // Full read owns tail acknowledgement.
    }

    const QString channelId = chatArea->getChannel().id;
    const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
    const uint64_t timestamp = observedReadAt_;
    const int generation = readProgressGeneration_;
    QPointer<ChatLogWidget> guard(this);

    readProgressInFlight_ = true;
    const auto completed = [guard, timestamp, generation, channelId,
                            threadId](bool success) {
        if (!guard || guard->readProgressGeneration_ != generation) {
            return;
        }
        guard->readProgressInFlight_ = false;
        if (success) {
            guard->readProgressSentAt_ =
                std::max(guard->readProgressSentAt_, timestamp);
            if (guard->backend) {
                auto& following = FollowingModel::instance(*guard->backend);
                if (!threadId.isEmpty()) {
                    following.refreshThreads();
                } else {
                    following.refresh();
                }
            }
            guard->refreshUnreadEdgeBadge();
        }

        // A full-read acknowledgement may have raced this intermediate
        // checkpoint. If the user is now at the live edge, restore the
        // full-read server boundary rather than leave it partially unread.
        if (success && guard->backend && guard->chatArea
            && guard->postSource && guard->isAtEnd()) {
            if (threadId.isEmpty()) {
                acknowledgeChannelRead(*guard->backend,
                                       guard->chatArea->getChannel());
            } else if (const auto* entry =
                FollowingModel::instance(*guard->backend).findEntry(
                    channelId, threadId)) {
                if (!entry->teamId.isEmpty()) {
                    FollowingModel::instance(*guard->backend)
                        .markThreadRead(entry->teamId, threadId);
                }
            }
        }
        if (guard->postSource && !guard->isAtEnd()
            && (!success || guard->observedReadAt_ > timestamp)) {
            // Back off and retry one coalesced checkpoint after a network
            // error or another view's in-flight request.
            guard->readProgressTimer_->start(3000);
        }
    };

    if (chatArea->isThread) {
        const auto* entry = FollowingModel::instance(*backend)
                                .findEntry(channelId, threadId);
        if (!entry || entry->teamId.isEmpty()
            || entry->lastViewedAt >= timestamp) {
            readProgressInFlight_ = false;
            return;
        }
        ThreadFollowService::instance(*backend).markThreadReadThrough(
            entry->teamId, threadId, timestamp, completed);
        return;
    }

    auto& sidebar = ConversationsManager::instance(*backend);
    if (sidebar.channelLastViewedTime(channelId) >= timestamp) {
        readProgressInFlight_ = false;
        return;
    }
    const int nextIndex = index + 1;
    BackendPost* nextUnread = postSource->postAt(nextIndex);
    if (!nextUnread || nextUnread->id.isEmpty()
        || !postSource->isAuthoritativeRow(nextIndex)) {
        readProgressInFlight_ = false;
        return; // Do not guess a checkpoint in a sparse timeline.
    }
    // Mattermost exposes a channel-wide view API and set_unread(postId),
    // not a partial read-through endpoint. Choosing the NEXT unread post
    // moves the server's single read watermark forward without consuming
    // the unread suffix. Throttle this path; never call it per wheel tick.
    sidebar.checkpointChannelRead(channelId, nextUnread->id, completed);
}

void ChatLogWidget::markPostUnread(const QString& postId)
{
    if (!backend || !chatArea || !postSource || postId.isEmpty()) {
        return;
    }
    const int index = postSource->indexOfPost(postId);
    BackendPost* post = index >= 0 ? postSource->postAt(index) : nullptr;
    if (!post) {
        return;
    }

    const QString channelId = chatArea->getChannel().id;
    const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
    const uint64_t createAt = post->create_at;
    manualUnreadHighWaterPostId_.clear();
    manualUnreadHighWaterCreateAt_ = 0;
    manualUnreadExitedViewport_ = false;
    manualUnreadTail_ = true;
    autoUnreadHeadConsumed_ = false;
    pendingUnreadIndex_ = -1;
    observedReadAt_ = 0;
    observedReadPostId_.clear();
    readProgressSentAt_ = 0;
    ++readProgressGeneration_;
    readProgressTimer_->stop();
    manualUnreadGate_.markUnread(postId, isPostLowerEdgeVisible(postId));

    QPointer<ChatLogWidget> guard(this);
    const auto completed =
        [guard, channelId, threadId, postId, createAt](bool success) {
            if (!guard || !guard->backend) {
                return;
            }
            if (!success) {
                if (guard->manualUnreadGate_.postId() == postId) {
                    guard->manualUnreadGate_.clear();
                    guard->manualUnreadHighWaterPostId_.clear();
                    guard->manualUnreadHighWaterCreateAt_ = 0;
                    guard->manualUnreadExitedViewport_ = false;
                    guard->scheduleReadCursorUpdate();
                }
                return;
            }

            auto& following = FollowingModel::instance(*guard->backend);
            following.markPostUnread(channelId, threadId, postId, createAt);
            if (!threadId.isEmpty()) {
                following.refreshThreads();
            }
            guard->scheduleReadCursorUpdate();
        };

    if (threadId.isEmpty()) {
        ConversationsManager::instance(*backend).markPostUnread(postId, completed);
        return;
    }

    // CRT owns thread unread state independently from the parent channel.
    // Mattermost exposes a dedicated thread endpoint; using the channel
    // set_unread endpoint here creates state that markThreadRead() can never
    // acknowledge. Prefer the model's authoritative team identity and fall
    // back to the channel/current team for a newly synthesized thread entry.
    QString teamId;
    auto& following = FollowingModel::instance(*backend);
    if (const auto* entry = following.findEntry(channelId, threadId)) {
        teamId = entry->teamId;
    }
    if (teamId.isEmpty() && chatArea->getChannel().team) {
        teamId = chatArea->getChannel().team->id;
    }
    if (teamId.isEmpty()) {
        teamId = backend->getCurrentTeamContextId();
    }
    ThreadFollowService::instance(*backend).markThreadUnread(
        teamId, threadId, postId, completed);
}

void ChatLogWidget::clearNavigationLock()
{
    navigationPostId.clear();
    pendingHighlightPostId.clear();
    navigationLogicalIndex = -1;
    navigationLockPending = false;
    navigationRecenterPending = false;
    _navigationSemanticBookmark.reset();
    clearViewportLock();
}

bool ChatLogWidget::editLastOwnPost()
{
    if (!postSource) {
        return false;
    }

    QVector<int> indices = materializedIndices();
    std::sort(indices.begin(), indices.end(), std::greater<int>());
    for (int index : indices) {
        if (isLocalPresentationIndex(index)) {
            continue;
        }
        BackendPost* post = postSource->postAt(index);
        if (!post || !post->isOwnPost()) {
            continue;
        }
        editedPostWidget = qobject_cast<PostWidget*>(itemWidget(index));
        if (editedPostWidget) {
            emit postEditInitiated(*post);
            return true;
        }
    }
    return false;
}

void ChatLogWidget::postEditFinished()
{
    editedPostWidget.clear();
}

QWidget* ChatLogWidget::createItemWidget(int index)
{
    if (!backend || !chatArea || !postSource) {
        return nullptr;
    }

    std::shared_ptr<BackendPost> pendingSnapshotLease;
    const PendingPost* pending = nullptr;
    if (auto* outboxSource =
            qobject_cast<OutboxPostSource*>(postSource.data())) {
        pending = outboxSource->pendingPostAt(index);
        if (pending) {
            pendingSnapshotLease =
                outboxSource->pendingSnapshotAt(index);
        }
    }

    BackendPost* post = pendingSnapshotLease
        ? pendingSnapshotLease.get() : postSource->postAt(index);
    if (!post) {
        return nullptr;
    }

    BackendPost* lastRootPost = nullptr;
    if (index > 0) {
        if (BackendPost* previous = postSource->postAt(index - 1)) {
            // Pending thread replies still participate in the same visual
            // root-grouping rule as authoritative replies. They are a
            // presentation tail, not a reason to repeat the root quote frame.
            lastRootPost = previous->rootPost;
        }
    }

    const QString postId = post->id;
    PostWidget* widget = nullptr;
    if (pending) {
        widget = new PostWidget(
            *backend, *post, viewport(), chatArea, lastRootPost,
            PostWidget::PresentationMode::Pending,
            std::move(pendingSnapshotLease));
        applyPendingPresentation(*widget, *pending);
    } else {
        widget = new InteractivePostWidget(
            *backend, *post, viewport(), chatArea, lastRootPost);
    }

    applyAuthorRunPresentation(index, *widget);

    qCDebug(lcTimelineTrace).nospace()
        << "CREATE_WIDGET list=" << static_cast<const void*>(this)
        << " source=" << sourceName(postSource)
        << " index=" << index
        << " postId=" << postId
        << " rootId=" << post->root_id
        << " pending=" << (pending != nullptr)
        << " widget=" << static_cast<const void*>(widget)
        << " sizeHint=" << widget->sizeHint().height()
        << " minHint=" << widget->minimumSizeHint().height();

    connect(widget, &PostWidget::dimensionsChanged, this, [this, postId, widget] {
        if (!postSource) {
            return;
        }
        const int currentIndex = postSource->indexOfPost(postId);
        qCDebug(lcTimelineTrace).nospace()
            << "DIMENSIONS_CHANGED list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " index=" << currentIndex
            << " postId=" << postId
            << " widget=" << static_cast<const void*>(widget)
            << " y=" << widget->y()
            << " height=" << widget->height()
            << " sizeHint=" << widget->sizeHint().height()
            << " minHint=" << widget->minimumSizeHint().height();
        if (currentIndex >= 0) {
            // Same-index replacement may already exist as a hidden staged
            // widget while the old row is still resident at this index. Only
            // the currently materialized widget may mutate LongList geometry;
            // the staged replacement settles privately and is measured by
            // replaceItem() immediately before the atomic swap.
            if (itemWidget(currentIndex) != widget) {
                return;
            }

            // PostWidget::dimensionsChanged is stronger than a generic Qt
            // LayoutRequest: its size hints are already final. Commit the
            // measured height immediately so a queued scroll/sync cannot lay
            // this row out again using the stale default estimate.
            commitItemGeometryNow(currentIndex);
            if (!isLocalPresentationIndex(currentIndex)) {
                scheduleReadCursorUpdate();
            }
            if (postId == navigationPostId && hasViewportLock()) {
                navigationRecenterPending = true;
                scheduleNavigationFinalize();
            }
        }
    });

    if (!pending) {
        attachEphemeralMention(*widget);
        widget->setWholeMessageSelectionMode(messageSelectionMode_);
        widget->setWholeMessageSelected(selectedPostIds_.contains(postId));
        connect(widget, &PostWidget::wholeMessageSelectionToggled,
                this, [this](const QString& id, bool selected) {
            setMessagePostSelected(id, selected);
        });
        connect(widget, &PostWidget::markUnreadRequested,
                this, &ChatLogWidget::markPostUnread);
        if (selectedPostIds_.contains(postId)) {
            cacheSelectedPost(postId);
        }
    }

    return widget;
}

void ChatLogWidget::attachEphemeralMention(PostWidget& widget)
{
    if (!chatArea || !backend || !widget.post.isOwnPost()
        || widget.post.isDeleted || widget.post.channel_id != chatArea->channel.id
        || widget.post.root_id != (chatArea->isThread ? chatArea->root_id : QString())) {
        return;
    }

    const auto it = ephemeralMentions_.constFind(widget.post.create_at);
    if (it == ephemeralMentions_.cend()) {
        return;
    }

    widget.setEphemeralMentionNotice(it.value());
    connect(&widget, &PostWidget::ephemeralInviteDismissed, this,
            [this](quint64 sourceCreateAt) {
        ephemeralMentions_.remove(sourceCreateAt);
    });
}

bool ChatLogWidget::receiveEphemeralMention(const QJsonObject& ephemeralPost)
{
    if (!backend || !chatArea
        || ephemeralPost.value(QStringLiteral("type")).toString()
               != QStringLiteral("system_ephemeral")
        || ephemeralPost.value(QStringLiteral("channel_id")).toString()
               != chatArea->channel.id
        || ephemeralPost.value(QStringLiteral("root_id")).toString()
               != (chatArea->isThread ? chatArea->root_id : QString())) {
        return false;
    }

    const QJsonObject props = ephemeralPost.value(QStringLiteral("props")).toObject()
        .value(QStringLiteral("add_channel_member")).toObject();
    if (props.isEmpty()
        || !props.value(QStringLiteral("not_in_channel_user_ids")).isArray()
        || !props.value(QStringLiteral("not_in_channel_usernames")).isArray()) {
        return false;
    }

    const quint64 ephemeralAt = static_cast<quint64>(
        ephemeralPost.value(QStringLiteral("create_at")).toDouble());
    if (ephemeralAt == 0) {
        return false;
    }
    const quint64 originalAt = ephemeralAt - 1;
    ephemeralMentions_.insert(originalAt, ephemeralPost);
    // These UI hints are meaningful only for the current session and must
    // not grow indefinitely if many users are mentioned in inactive chats.
    while (ephemeralMentions_.size() > 64) {
        auto oldest = ephemeralMentions_.begin();
        for (auto it = ephemeralMentions_.begin(); it != ephemeralMentions_.end(); ++it) {
            if (it.key() < oldest.key()) {
                oldest = it;
            }
        }
        ephemeralMentions_.erase(oldest);
    }

    if (!postSource) {
        return true; // Reattach on materialization if the chat tab is inactive.
    }

    // Only touch materialized rows, never scan the logical (potentially
    // million-message) source and never change its server-backed topology.
    const Range range = materializedRange();
    if (!range.isValid()) {
        return true;
    }
    for (int index = range.first; index <= range.last; ++index) {
        auto* widget = qobject_cast<PostWidget*>(itemWidget(index));
        if (widget && widget->post.create_at == originalAt) {
            attachEphemeralMention(*widget);
            break;
        }
    }
    return true;
}

QString ChatLogWidget::itemIdentity(const QWidget* widget) const
{
    const auto* postWidget = qobject_cast<const PostWidget*>(widget);
    return postWidget ? postWidget->post.id : QString();
}

int ChatLogWidget::indexOfItemIdentity(const QString& identity) const
{
    return postSource && !identity.isEmpty()
        ? postSource->indexOfPost(identity) : -1;
}

bool ChatLogWidget::isModelItemAvailable(int index) const
{
    return postSource && postSource->isAvailable(index);
}

void ChatLogWidget::destroyItemWidget(int index, QWidget* widget)
{
    const auto* postWidget = qobject_cast<const PostWidget*>(widget);
    qCDebug(lcTimelineTrace).nospace()
        << "DESTROY_WIDGET list=" << static_cast<const void*>(this)
        << " source=" << sourceName(postSource)
        << " index=" << index
        << " postId=" << (postWidget ? postWidget->post.id : QString())
        << " widget=" << static_cast<const void*>(widget)
        << " y=" << (widget ? widget->y() : 0)
        << " height=" << (widget ? widget->height() : 0);

    if (editedPostWidget == widget) {
        editedPostWidget.clear();
    }
    LongListWidget::destroyItemWidget(index, widget);
}

AbstractPostSource::RequestReason ChatLogWidget::toSourceReason(RequestReason reason)
{
    switch (reason) {
    case RequestReason::Initial:
        return AbstractPostSource::RequestReason::Initial;
    case RequestReason::Seek:
        return AbstractPostSource::RequestReason::Seek;
    case RequestReason::EnsureVisible:
        return AbstractPostSource::RequestReason::EnsureVisible;
    case RequestReason::Scroll:
    default:
        return AbstractPostSource::RequestReason::Scroll;
    }
}

bool ChatLogWidget::isLocalPresentationIndex(int index) const
{
    return postSource && index >= 0 && index < postSource->itemCount()
        && !postSource->isAuthoritativeRow(index);
}

bool ChatLogWidget::isLocalPresentationId(const QString& postId) const
{
    if (!postSource || postId.isEmpty()) {
        return false;
    }
    return isLocalPresentationIndex(postSource->indexOfPost(postId));
}

void ChatLogWidget::applyPendingPresentation(
    PostWidget& widget,
    const PendingPost& pending)
{
    if (!backend) {
        return;
    }

    const QString pendingId = pending.pendingPostId;
    PendingPostService& pendingService =
        PendingPostService::instance(*backend);
    widget.setPendingDeliveryPresentation(
        PendingPostService::stateText(
            pending.state,
            pending.attemptCount,
            pending.interveningPostCount,
            pending.failureText,
            pendingService.attachmentUploadProgress(pending)),
        pending.state == PendingPostState::Failed,
        [backend = this->backend, pendingId] {
            if (backend) {
                PendingPostService::instance(*backend).retry(pendingId);
            }
        },
        pending.state == PendingPostState::Sending
            ? std::function<void()> {}
            : std::function<void()> {[backend = this->backend, pendingId] {
                if (backend) {
                    PendingPostService::instance(*backend).cancel(pendingId);
                }
            }});
}

void ChatLogWidget::reconnectSource()
{
    if (!postSource) {
        return;
    }

    if (auto* outboxSource =
            qobject_cast<OutboxPostSource*>(postSource.data())) {
        sourceConnections.push_back(connect(
            outboxSource, &OutboxPostSource::pendingPromoted,
            this, [this](int index,
                         const QString& pendingPostId,
                         const QString& serverPostId) {
                qCDebug(lcTimelineTrace).nospace()
                    << "SOURCE_REPLACED list="
                    << static_cast<const void*>(this)
                    << " source=" << sourceName(postSource)
                    << " index=" << index
                    << " oldPostId=" << pendingPostId
                    << " newPostId=" << serverPostId;
                replaceItem(index);
                scheduleAuthorRunRefresh();
                scheduleReadCursorUpdate();
            }));
        sourceConnections.push_back(connect(
            outboxSource, &OutboxPostSource::pendingPresentationChanged,
            this, [this, outboxSource](const QString& pendingPostId) {
            const int index = outboxSource->indexOfPost(pendingPostId);
            if (index < 0) {
                return;
            }
            auto* widget = qobject_cast<PostWidget*>(itemWidget(index));
            const PendingPost* pending =
                outboxSource->pendingPost(pendingPostId);
            if (widget && pending) {
                applyPendingPresentation(*widget, *pending);
            }
        }));
    }

    sourceConnections.push_back(connect(postSource, &AbstractPostSource::itemCountChanged,
                                        this, [this](int count) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_ITEM_COUNT list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " count=" << count;
        setItemCount(count);
        restoreNavigationTarget();
        scheduleAuthorRunRefresh();
        scheduleReadCursorUpdate();
    }));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::itemsInserted,
                                        this, [this](int first, int count) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_INSERTED list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " first=" << first
            << " count=" << count;
        InsertViewportPolicy viewportPolicy = InsertViewportPolicy::PreserveIntent;
        if (auto* outboxSource = qobject_cast<OutboxPostSource*>(postSource.data());
            outboxSource && count == 1 && first == itemCount()
            && outboxSource->isPendingIndex(first)) {
            viewportPolicy = InsertViewportPolicy::PreserveVisibleContent;
        }
        insertItems(first, count, viewportPolicy);
        restoreNavigationTarget();
        scheduleAuthorRunRefresh();
        scheduleReadCursorUpdate();
    }));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::itemsRemoved,
                                        this, [this](int first, int count) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_REMOVED list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " first=" << first
            << " count=" << count;
        removeItems(first, count);
        restoreNavigationTarget();
        scheduleAuthorRunRefresh();
        scheduleReadCursorUpdate();
    }));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::rangeAvailable,
                                        this, [this](int first, int last) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_AVAILABLE list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']';
        setRangeAvailable(first, last, true);
        restoreNavigationTarget();
        scheduleAuthorRunRefresh();
        scheduleReadCursorUpdate();
    }));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::bodyAvailabilityChanged,
                                        this, [this](int first, int last, bool bodyAvailable) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_BODY_AVAILABILITY list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']'
            << " available=" << bodyAvailable;
        setRangeAvailable(first, last, bodyAvailable);
        scheduleAuthorRunRefresh();
        if (bodyAvailable) {
            restoreNavigationTarget();
            scheduleReadCursorUpdate();
        }
    }));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::seekTargetResolved,
                                        this, &LongListWidget::resolveSeekTarget));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::layoutChanged,
                                        this, [this](int first, int last) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_LAYOUT_CHANGED list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']';
        reconcileItemLayout(first, last, postSource->itemCount());
        restoreNavigationTarget();
        scheduleAuthorRunRefresh();
        scheduleReadCursorUpdate();
    }));
    sourceConnections.push_back(connect(postSource, &AbstractPostSource::rangeRequestFinished,
                                        this, [this](int first, int last) {
        qCDebug(lcTimelineTrace).nospace()
            << "SOURCE_REQUEST_FINISHED list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']';

        // Source and view availability can momentarily diverge when an exact
        // identity/body is already resident by the time LongList's sparse range
        // request reaches the source. A source is then allowed to finish without
        // another network operation, but the view still needs the availability
        // transition that caused the request to become unnecessary.
        if (postSource && itemCount() > 0) {
            const int boundedFirst = std::max(0, first);
            const int boundedLast = std::min(itemCount() - 1, last);
            int availableRunFirst = -1;
            for (int index = boundedFirst; index <= boundedLast; ++index) {
                const bool reconcile = postSource->isAvailable(index)
                    && !isItemAvailable(index);
                if (reconcile) {
                    if (availableRunFirst < 0) {
                        availableRunFirst = index;
                    }
                    continue;
                }
                if (availableRunFirst >= 0) {
                    qCDebug(lcTimelineTrace).nospace()
                        << "SOURCE_RECONCILE_AVAILABLE list="
                        << static_cast<const void*>(this)
                        << " source=" << sourceName(postSource)
                        << " range=[" << availableRunFirst << ',' << (index - 1) << ']';
                    setRangeAvailable(availableRunFirst, index - 1, true);
                    availableRunFirst = -1;
                }
            }
            if (availableRunFirst >= 0) {
                qCDebug(lcTimelineTrace).nospace()
                    << "SOURCE_RECONCILE_AVAILABLE list="
                    << static_cast<const void*>(this)
                    << " source=" << sourceName(postSource)
                    << " range=[" << availableRunFirst << ',' << boundedLast << ']';
                setRangeAvailable(availableRunFirst, boundedLast, true);
            }
        }

        finishRangeRequest(first, last);
        scheduleAuthorRunRefresh();
        scheduleReadCursorUpdate();
    }));

    if (!chatArea) {
        return;
    }

    BackendChannel& channel = chatArea->getChannel();
    sourceConnections.push_back(connect(&channel, &BackendChannel::onPostEdited,
                                        this, [this](BackendPost& post) {
        if (PostWidget* widget = findPost(post.id)) {
            widget->setEdited(post.message);
            const int index = postSource ? postSource->indexOfPost(post.id) : -1;
            if (index >= 0) {
                itemsChanged(index, index);
            }
        }
        // Author/type compatibility can affect the following surviving row
        // even when the edited row itself is outside the materialized window.
        scheduleAuthorRunRefresh();
    }));
    sourceConnections.push_back(connect(&channel, &BackendChannel::onPostReactionUpdated,
                                        this, [this](BackendPost& post) {
        if (PostWidget* widget = findPost(post.id)) {
            widget->updateReactions();
            const int index = postSource ? postSource->indexOfPost(post.id) : -1;
            if (index >= 0) {
                itemsChanged(index, index);
            }
        }
    }));
    sourceConnections.push_back(connect(&channel, &BackendChannel::onPostDeleted,
                                        this, [this](const QString& postId) {
        if (PostWidget* widget = findPost(postId)) {
            widget->markAsDeleted();
        }
        // Deletion is a hard author-run boundary for both this row and the
        // following row, regardless of whether the deleted row is resident.
        scheduleAuthorRunRefresh();
    }));
    sourceConnections.push_back(connect(&channel, &BackendChannel::onThreadSummaryChanged,
                                        this, [this](BackendPost& rootPost) {
        if (!chatArea || chatArea->isThread) {
            return;
        }
        if (PostWidget* widget = findPost(rootPost.id)) {
            widget->addThreadButton();
            const int index = postSource ? postSource->indexOfPost(rootPost.id) : -1;
            if (index >= 0) {
                itemsChanged(index, index);
            }
        }
    }));
    sourceConnections.push_back(connect(&channel, &BackendChannel::onNewPost,
                                        this, [this](BackendPost& post) {
        // A genuinely new row is materialized from the already-current model.
        // If this is instead a duplicate/confirmation for an existing resident
        // identity, refresh that same physical widget in place.
        if (findPost(post.id)) {
            refreshPost(post.id);
        }
    }));
}

bool ChatLogWidget::restoreNavigationTarget()
{
    if (!postSource || navigationPostId.isEmpty()) {
        return false;
    }

    const int index = postSource->indexOfPost(navigationPostId);
    if (index < 0) {
        return false;
    }

    if (navigationLockPending || !hasViewportLock()) {
        if (index != navigationLogicalIndex) {
            navigationLogicalIndex = index;
            scrollToIndex(index, navigationAlignment);
        }
        scheduleNavigationFinalize();
        return true;
    }

    if (index == navigationLogicalIndex) {
        return true;
    }

    qCDebug(lcTimelineTrace).nospace()
        << "NAV_REMAP list=" << static_cast<const void*>(this)
        << " source=" << sourceName(postSource)
        << " postId=" << navigationPostId
        << " oldIndex=" << navigationLogicalIndex
        << " newIndex=" << index;

    if (!remapViewportLockedItem(index)) {
        return false;
    }
    navigationLogicalIndex = index;
    return true;
}

void ChatLogWidget::resizeEvent(QResizeEvent* event)
{
    PostListWidget::resizeEvent(event);
    positionSelectionToolbar();
}

void ChatLogWidget::beginMessageSelectionDrag(const QString& anchorPostId,
                                              const QString& currentPostId)
{
    if (!postSource || anchorPostId.isEmpty() || currentPostId.isEmpty()
        || isLocalPresentationId(anchorPostId)
        || isLocalPresentationId(currentPostId)) {
        return;
    }
    messageSelectionMode_ = true;
    messageSelectionDragActive_ = true;
    messageSelectionAnchorPostId_ = anchorPostId;
    setMessageSelectionRange(currentPostId);
}

void ChatLogWidget::updateMessageSelectionDrag(const QString& currentPostId)
{
    if (!messageSelectionDragActive_ || currentPostId.isEmpty()) {
        return;
    }
    setMessageSelectionRange(currentPostId);
}

void ChatLogWidget::suspendMessageSelectionDrag()
{
    if (!messageSelectionDragActive_) {
        return;
    }
    selectedPostIds_.clear();
    selectedOwnPostIds_.clear();
    selectedFormattedPosts_.clear();
    const Range range = materializedRange();
    if (range.isValid()) {
        for (int index = range.first; index <= range.last; ++index) {
            if (auto* widget = qobject_cast<PostWidget*>(itemWidget(index))) {
                widget->setWholeMessageSelected(false);
            }
        }
    }
    // Keep the checkbox gutter and row geometry stable until mouse release.
    if (selectionToolbar_) {
        selectionToolbar_->hide();
    }
}

void ChatLogWidget::finishMessageSelectionDrag()
{
    messageSelectionDragActive_ = false;
}

void ChatLogWidget::setMessageSelectionRange(const QString& currentPostId)
{
    if (!postSource) {
        return;
    }
    const int anchor = postSource->indexOfPost(messageSelectionAnchorPostId_);
    const int current = postSource->indexOfPost(currentPostId);
    const PostSelectionRange range = postSelectionRange(anchor, current);
    if (!range.isValid()) {
        return;
    }

    selectedPostIds_.clear();
    selectedOwnPostIds_.clear();
    selectedFormattedPosts_.clear();
    for (int index = range.first; index <= range.last; ++index) {
        if (isLocalPresentationIndex(index)) {
            continue;
        }
        BackendPost* selected = postSource->postAt(index);
        if (!selected || selected->id.isEmpty()) {
            continue;
        }
        selectedPostIds_.insert(selected->id);
        if (selected->isOwnPost() && !selected->isDeleted) {
            selectedOwnPostIds_.insert(selected->id);
        }
    }
    applyMessageSelectionVisuals();
}

void ChatLogWidget::setMessagePostSelected(const QString& postId, bool selected)
{
    if (!messageSelectionMode_ || postId.isEmpty()
        || isLocalPresentationId(postId)) {
        return;
    }
    if (selected) {
        selectedPostIds_.insert(postId);
        cacheSelectedPost(postId);
        if (postSource) {
            const int index = postSource->indexOfPost(postId);
            BackendPost* post = index >= 0 ? postSource->postAt(index) : nullptr;
            if (post && post->isOwnPost() && !post->isDeleted) {
                selectedOwnPostIds_.insert(postId);
            }
        }
    } else {
        selectedPostIds_.remove(postId);
        selectedOwnPostIds_.remove(postId);
        selectedFormattedPosts_.remove(postId);
    }

    if (postSelectionShouldExit(selectedPostIds_.size())) {
        cancelMessageSelection();
        return;
    }
    applyMessageSelectionVisuals();
}

void ChatLogWidget::cacheSelectedPost(const QString& postId)
{
    if (isLocalPresentationId(postId)) {
        return;
    }
    PostWidget* widget = findPost(postId);
    if (!widget) {
        return;
    }
    selectedFormattedPosts_.insert(
        postId, widget->formatForClipboardSelection(PostWidget::entirePost));
    if (widget->post.isOwnPost() && !widget->post.isDeleted) {
        selectedOwnPostIds_.insert(postId);
    }
}

void ChatLogWidget::applyMessageSelectionVisuals()
{
    const Range range = materializedRange();
    if (range.isValid()) {
        for (int index = range.first; index <= range.last; ++index) {
            auto* widget = qobject_cast<PostWidget*>(itemWidget(index));
            if (!widget) {
                continue;
            }
            if (isLocalPresentationIndex(index)) {
                widget->setWholeMessageSelectionMode(false);
                widget->setWholeMessageSelected(false);
                continue;
            }
            widget->setWholeMessageSelectionMode(messageSelectionMode_);
            widget->setWholeMessageSelected(selectedPostIds_.contains(widget->post.id));
            if (messageSelectionMode_) {
                widget->clearTextSelection();
                if (selectedPostIds_.contains(widget->post.id)) {
                    cacheSelectedPost(widget->post.id);
                }
            }
        }
        // LongListWidget captures/restores the viewport anchor for remeasurement;
        // widgets are retained and only their geometry changes for the checkbox gutter.
        itemsChanged(range.first, range.last);
    }
    updateSelectionToolbar();
}

void ChatLogWidget::cancelMessageSelection()
{
    if (!messageSelectionMode_ && selectedPostIds_.isEmpty()) {
        return;
    }
    messageSelectionMode_ = false;
    messageSelectionDragActive_ = false;
    messageSelectionAnchorPostId_.clear();
    selectedPostIds_.clear();
    selectedOwnPostIds_.clear();
    selectedFormattedPosts_.clear();
    applyMessageSelectionVisuals();
}

void ChatLogWidget::ensureSelectionToolbar()
{
    if (selectionToolbar_) {
        return;
    }
    selectionToolbar_ = new QFrame(viewport());
    selectionToolbar_->setFrameShape(QFrame::StyledPanel);
    selectionToolbar_->setAutoFillBackground(true);
    auto* layout = new QHBoxLayout(selectionToolbar_);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(6);

    selectionCountLabel_ = new QLabel(selectionToolbar_);
    layout->addWidget(selectionCountLabel_);

    selectionDeleteButton_ = new QPushButton(
        IconUtils::symbolicIcon(QStringLiteral(":/icons/trash")), tr("Delete"), selectionToolbar_);
    selectionCopyButton_ = new QPushButton(
        IconUtils::symbolicIcon(QStringLiteral(":/icons/copy")), tr("Copy"), selectionToolbar_);
    auto* cancelButton = new QPushButton(tr("Cancel"), selectionToolbar_);
    layout->addWidget(selectionDeleteButton_);
    layout->addWidget(selectionCopyButton_);
    layout->addWidget(cancelButton);

    connect(selectionDeleteButton_, &QPushButton::clicked,
            this, &ChatLogWidget::deleteSelectedOwnPosts);
    connect(selectionCopyButton_, &QPushButton::clicked,
            this, &ChatLogWidget::copySelectedPosts);
    connect(cancelButton, &QPushButton::clicked,
            this, &ChatLogWidget::cancelMessageSelection);
    selectionToolbar_->hide();
}

void ChatLogWidget::updateSelectionToolbar()
{
    if (!messageSelectionMode_) {
        if (selectionToolbar_) {
            selectionToolbar_->hide();
        }
        return;
    }
    ensureSelectionToolbar();
    selectionCountLabel_->setText(tr("%1 selected").arg(selectedPostIds_.size()));
    selectionDeleteButton_->setEnabled(!selectedOwnPostIds_.isEmpty());
    selectionCopyButton_->setEnabled(!selectedPostIds_.isEmpty());
    selectionToolbar_->adjustSize();
    positionSelectionToolbar();
    selectionToolbar_->show();
    selectionToolbar_->raise();
}

void ChatLogWidget::positionSelectionToolbar()
{
    if (!selectionToolbar_ || !viewport()) {
        return;
    }
    selectionToolbar_->adjustSize();
    const int x = std::max(8, (viewport()->width() - selectionToolbar_->width()) / 2);
    selectionToolbar_->move(x, 8);
}

void ChatLogWidget::copySelectedPosts()
{
    if (!postSource || selectedPostIds_.isEmpty()) {
        return;
    }
    QStringList blocks;
    for (int index = 0; index < postSource->itemCount(); ++index) {
        if (isLocalPresentationIndex(index)) {
            continue;
        }
        BackendPost* post = postSource->postAt(index);
        if (!post || !selectedPostIds_.contains(post->id)) {
            continue;
        }
        QString formatted = selectedFormattedPosts_.value(post->id);
        if (formatted.isEmpty()) {
            if (PostWidget* widget = findPost(post->id)) {
                formatted = widget->formatForClipboardSelection(PostWidget::entirePost);
            }
        }
        if (!formatted.isEmpty()) {
            blocks.push_back(formatted);
        }
    }
    if (!blocks.isEmpty()) {
        QApplication::clipboard()->setText(blocks.join(QStringLiteral("\n\n")));
    }
}

void ChatLogWidget::deleteSelectedOwnPosts()
{
    if (!backend) {
        return;
    }
    const QSet<QString> ownPosts = selectedOwnPostIds_;
    for (const QString& postId : ownPosts) {
        backend->deletePost(postId);
    }
    cancelMessageSelection();
}


} // namespace Mattermost
