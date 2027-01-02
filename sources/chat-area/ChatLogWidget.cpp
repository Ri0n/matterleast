#include "ChatLogWidget.h"
#include "LatestResponsePostSource_p.h"
#include "AttentionFlashLifetime.h"

#include <functional>
#include <algorithm>

#include <QCache>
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
#include "Settings.h"
#include "options/MLOptions.h"
#include "TypingIndicatorToast.h"
#include "channel-tree/AttentionActivationPolicy.h"
#include "OutboxPostSource.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ReadReceiptService.h"
#include "backend/ServerUiService.h"
#include "backend/FollowingModel.h"
#include "backend/PendingPostService.h"
#include "backend/ConversationsManager.h"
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

// Owned by the account so reopening a page can reuse estimates without keeping
// a source, a backend post or any part of the old widget tree alive.
class ChatHeightCache final : public QObject
{
    Q_OBJECT
public:
    explicit ChatHeightCache(Account& account) : QObject(&account)
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        connect(theme, &MLOptionObject::changed, this, [this] { rows.clear(); });
        connect(&account, &Account::retainedDataClearing, this, [this] { rows.clear(); });
    }

    struct Entry {
        QSize size;
        QFont font;
        quint64 updated;
        quint64 edited;
        int context;
    };
    QCache<QString, Entry> rows{1024};
};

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

bool latestResponseAtEnd(const AbstractPostSource& source, const BackendChannel& channel,
                         const ConversationsManager& conversations, quint64 at, const QString& id)
{
    const auto* latest = dynamic_cast<const LatestResponsePostSource*>(source.authoritativeSource());
    if (!latest || !latest->isNewestRoot(at, id))
        return false;

    // Match FollowingModel::observeVisiblePost for DMs whose unread span includes replies.
    const bool direct = channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel;
    return !direct || conversations.usesRootUnreadCounts(channel) || at >= channel.last_post_at;
}

} // namespace

ChatLogWidget::ChatLogWidget(QWidget* parent)
    : PostListWidget(parent, [this](int index) { return estimatePostHeight(index); })
{
    _attentionFlashLifetime = std::make_unique<AttentionFlashLifetime>();
    setDefaultItemHeight(96);
    readProgressTimer_ = new QTimer(this);
    readProgressTimer_->setObjectName(
        QStringLiteral("unreadProgressSyncTimer"));
    readProgressTimer_->setSingleShot(true);
    connect(readProgressTimer_, &QTimer::timeout,
            this, &ChatLogWidget::flushReadProgress);
    // Layout, deferred materialization and navigation can move the scrollbar
    // backwards without any upward user scroll. Preserve the arrow sequence.
    connect(this, &LongListWidget::userScrolledUp, this, [this] {
        unreadEdgeShortcut_.reset();
    });

    // Wheel steps can stay inside a tall post or hit an unmoving edge.
    // The active cursor walk already continues until it fills the visible
    // starter budget, so repeated steps must not queue another full walk.
    connect(this, &LongListWidget::userScrollStep, this, [this](int direction) {
        if (direction >= 0 || !chatArea || !chatArea->latestResponse() || !postSource
            || !postSource->canRequestBeforeFirst())
            return;
        const auto visible = visibleRange();
        if (visible.isValid() && visible.first <= std::clamp(2 * visible.count(), 15, 100))
            requestOlderActivity();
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

        const auto plan = scrollPlan();
        const int lead = plan.direction < 0 ? std::min(plan.rows, (last - first + 1) * plan.screens) : 1;
        if (!postSource || first < 0 || first > lead || !postSource->canRequestBeforeFirst()) {
            return;
        }
        if (chatArea && chatArea->latestResponse())
            requestOlderActivity();
        else
            postSource->authoritativeSource()->requestEarlier(plan.direction < 0 ? plan.rows : 10);
    });

    connect(this, &LongListWidget::materializedRangeChanged, this,
            [this](int first, int last) {
        qCDebug(lcTimelineTrace).nospace()
            << "MATERIALIZED_RANGE list=" << static_cast<const void*>(this)
            << " source=" << sourceName(postSource)
            << " range=[" << first << ',' << last << ']'
            << " count=" << materializedCount();
        if (historyToast_ && historyToast_->isVisible())
            historyToast_->raise();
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
        pendingUnread_ = {};
        if (!navigationLockPending) {
            return;
        }
        navigationPostId.clear();
        pendingHighlightPostId.clear();
        navigationLogicalIndex = -1;
        navigationLockPending = false;
        navigationRecenterPending = false;
        scheduleReadCursorUpdate();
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
    // Retire rows while the derived hooks and source state are alive, but
    // never emit geometry or visibility changes during parent destruction.
    _attentionFlashLifetime.reset();
    for (const QMetaObject::Connection& connection : sourceConnections) {
        disconnect(connection);
    }
    destroyMaterializedWidgets();
}

void ChatLogWidget::configure(Account& account, ChatArea& chatAreaInstance)
{
    chatArea = &chatAreaInstance;
    heights_ = account.findChild<ChatHeightCache*>(QString(), Qt::FindDirectChildrenOnly);
    if (!heights_)
        heights_ = new ChatHeightCache(account);
    following_ = &account.following();
    conversations_ = &account.conversations();
    outbox_ = &account.outbox();
    connect(&account, &Account::sessionChanged, this, &ChatLogWidget::bindSession);
    bindSession(account.backend());

    // A main conversation's oldest edge is not a useful permanent destination:
    // channel history keeps extending backwards as it is loaded. Threads are
    // bounded semantic conversations, so they keep the generic top-edge action.
    OverlayScrollBarManager::setScrollToStartButtonEnabled(
        *this, chatAreaInstance.isThread);

    // Both the badge and semantic bottom-action are generic overlay hooks.
    // ChatLogWidget supplies the meaning, not OverlayScrollBarManager.
    connect(conversations_.data(), &ConversationsManager::channelActivityChanged, this,
            [this](const QString& id) {
        if (!chatArea || chatArea->getChannel().id != id) {
            return;
        }
        refreshUnreadEdgeBadge();
    });
    connect(conversations_.data(), &ConversationsManager::channelUnreadRewound, this,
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
        unreadEdgeShortcut_.reset();
        pendingUnread_ = {};
        manualUnreadGate_.markUnread(
            postId, isPostLowerEdgeVisible(postId));
    });
    connect(following_.data(), &FollowingModel::changed, this, [this](const QString& id) {
        if (id.isEmpty() || (chatArea && chatArea->getChannel().id == id))
            refreshUnreadEdgeBadge();
    });
    refreshUnreadEdgeBadge();
}

void ChatLogWidget::bindSession(Backend* session)
{
    if (backend == session && (session || !sessionEndingConnection_)) return;
    if (backend)
        ServerUiService::instance(*backend).unregisterEphemeralPostHandler(this);
    disconnect(sessionEndingConnection_);
    disconnect(sessionDestroyedConnection_);
    sessionEndingConnection_ = {};
    sessionDestroyedConnection_ = {};
    ++readProgressGeneration_;
    readProgressInFlight_ = false;
    readProgressTimer_->stop();
    backend = session;
    if (!session) {
        ephemeralMentions_.clear();
        return;
    }
    sessionEndingConnection_ = connect(session, &Backend::sessionEnding, this,
                                      [this] { bindSession(nullptr); });
    sessionDestroyedConnection_ = connect(session, &QObject::destroyed, this,
                                         [this] { bindSession(nullptr); });
    ServerUiService::instance(*session).registerEphemeralPostHandler(
        this, [this](const QJsonObject& post) { return receiveEphemeralMention(post); });
    scheduleReadCursorUpdate();
}

void ChatLogWidget::requestOlderActivity()
{
    if (!historyToast_) {
        historyToast_ = new TypingIndicatorToast(viewport(), TypingIndicatorToast::Purpose::LoadingHistory);
        const QString label = tr("Loading older messages");
        historyToast_->setMessage(label);
        historyToast_->setAccessibleName(label);
        historyDelay_ = new QTimer(historyToast_);
        historyDelay_->setSingleShot(true);
        connect(historyDelay_, &QTimer::timeout, this, [this] {
            positionHistoryToast();
            setLeadingSpacer(historyToast_);
            historyToast_->raise();
        });
        const auto done = [this] {
            historyDelay_->stop();
            setLeadingSpacer(nullptr);
        };
        sourceConnections.push_back(connect(postSource, &AbstractPostSource::beforeFirstRequestFinished,
                                            this, done));
        sourceConnections.push_back(connect(postSource, &QObject::destroyed, this, done));
    }
    historyDelay_->start(150);
    postSource->requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 0);
}

void ChatLogWidget::positionHistoryToast()
{
    if (!historyToast_)
        return;
    const int width = std::min(historyToast_->preferredWidth(), std::max(0, viewport()->width() - 16));
    const int height = std::max(36, historyToast_->fontMetrics().height() + 16);
    historyToast_->resize(width, height);
    historyToast_->move((viewport()->width() - width) / 2, historyToast_->y());
}

int ChatLogWidget::estimatePostHeight(int index) const
{
    if (!postSource || !heights_ || heights_->rows.isEmpty())
        return defaultItemHeight();

    // Consult only resident data. An estimate must never cause a history request.
    const auto* entry = heights_->rows.object(postSource->postIdAt(index));
    if (entry && entry->size.width() == viewport()->width()
        && entry->context == int(layoutContext_) && entry->font == font()) {
        const auto* post = postSource->postAt(index);
        if (post && !post->isDeleted && post->update_at == entry->updated
            && post->edit_at == entry->edited)
            return entry->size.height();
    }
    return defaultItemHeight();
}

void ChatLogWidget::setSource(AbstractPostSource* sourceInstance)
{
    if (postSource == sourceInstance && (sourceInstance || itemCount() == 0))
        return;

    qCDebug(lcTimelineTrace).nospace()
        << "SET_SOURCE list=" << static_cast<const void*>(this)
        << " old=" << sourceName(postSource)
        << " oldPtr=" << static_cast<const void*>(postSource)
        << " new=" << sourceName(sourceInstance)
        << " newPtr=" << static_cast<const void*>(sourceInstance)
        << " newCount=" << (sourceInstance ? sourceInstance->itemCount() : 0);

    ++sourceRevision_;
    // Clear the old source before resetting geometry/viewport locks. Those
    // operations can synchronously publish visibility or range demand.
    // Neither a retired source nor the new source may receive that demand.
    postSource = nullptr;
    for (const QMetaObject::Connection& connection : sourceConnections)
        disconnect(connection);
    sourceConnections.clear();
    setLeadingSpacer(nullptr);
    delete historyToast_;
    historyToast_ = nullptr;
    historyDelay_ = nullptr;
    navigationFinalizePending_ = false;
    clearNavigationLock();
    cancelMessageSelection();
    // A reused list must not accept a late completion from its old source.
    _attentionFlashLifetime = std::make_unique<AttentionFlashLifetime>();
    unreadBoundaryPostId_.clear();
    unreadBoundaryEntryPending_ = true;
    manualUnreadGate_.clear();
    unreadEdgeShortcut_.reset();
    pendingUnread_ = {};
    observedReadAt_ = 0;
    observedReadPostId_.clear();
    readProgressSentAt_ = 0;
    ++readProgressGeneration_;
    readProgressInFlight_ = false;
    readProgressTimer_->stop();
    // A different source can have the same count and entirely different rows.
    // Reattaching the retained instance above remains a no-op.
    setItemCount(0);
    postSource = sourceInstance;
    if (postSource && chatArea) {
        layoutContext_ = chatArea->isThread ? LayoutContext::Thread
            : chatArea->inlineThreads() ? LayoutContext::Inline
            : chatArea->latestResponse() ? LayoutContext::Latest : LayoutContext::Classic;
    }

    setItemCount(postSource ? postSource->itemCount() : 0);
    if (!postSource) {
        refreshUnreadEdgeBadge();
        return;
    }

    reconnectSource();
    const auto available = postSource->availableIndices();
    for (int i = 0; i < available.size();) {
        const int first = available.at(i++);
        while (i < available.size() && available.at(i) == available.at(i - 1) + 1)
            ++i;
        setRangeAvailable(first, available.at(i - 1), true);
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

    pendingUnread_ = {};
    scrollToIndex(index, alignment);
    return true;
}

void ChatLogWidget::flashVisibleAttention()
{
    if (!following_ || !conversations_ || !chatArea || !postSource || !isVisible()
        || !chatArea->isActiveWindow()
        || !chatArea->property("sessionBookmark").toString().isEmpty()) {
        return;
    }

    const QString channelId = chatArea->getChannel().id;
    const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
    const auto& entries = following_->entries();
    const std::uint64_t channelLastViewed =
        conversations_->channelLastViewedTime(channelId);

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
                if (!guard->chatArea->isThread && guard->following_) {
                    (*guard->following_)
                        .acknowledgeVisibleSyntheticMention(
                            guard->chatArea->getChannel().id, postId);
                }
                guard->refreshReadState();
            }
        });
    }
}

void ChatLogWidget::highlightPost(const QString& postId, bool focusPost)
{
    if (!postSource || postId.isEmpty()) {
        return;
    }
    const int index = postSource->indexOfPost(postId);
    if (index >= 0 && !postSource->isAuthoritativeRow(index)) {
        return;
    }

    if (PostWidget* widget = findPost(postId)) {
        if (focusPost)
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
    pendingHighlightFocus = focusPost;
    scheduleNavigationFinalize();
}

void ChatLogWidget::refreshPost(const QString& postId)
{
    if (heights_)
        heights_->rows.remove(postId);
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
    // Tab/page changes hide the actual timeline, including retained thread
    // views whose source is not detached. Window activation alone is not a
    // new entry, nor is a spontaneous window-system hide (e.g. minimize).
    if (event->type() == QEvent::Hide && !event->spontaneous()) {
        unreadBoundaryEntryPending_ = true;
        setUnreadBoundaryPost({});
    } else if (event->type() == QEvent::Show && !event->spontaneous()) {
        scheduleReadCursorUpdate();
    }
    if (event->type() == OverlayScrollToEndEvent::eventType()
        && navigateToUnreadEdge()) {
        event->accept();
        return true;
    }
    return PostListWidget::event(event);
}

uint64_t ChatLogWidget::unreadEdgeCount(bool span) const
{
    if (!following_ || !conversations_ || !chatArea || !postSource) {
        return 0;
    }
    const QString channelId = chatArea->getChannel().id;
    const FollowingModel::Entry* entry =
        following_->findEntry(
            channelId, chatArea->isThread ? chatArea->root_id : QString());
    uint64_t count = chatArea->isThread
        ? (entry ? static_cast<uint64_t>(std::max(0, entry->unreadReplies)) : 0)
        : conversations_->channelUnreadSpan(
              chatArea->getChannel(), true);

    if (chatArea->latestResponse()) {
        if (latestResponseAtEnd(*postSource, chatArea->getChannel(), *conversations_,
                                observedReadAt_, observedReadPostId_))
            return 0;
        if (auto* source = dynamic_cast<LatestResponsePostSource*>(postSource->authoritativeSource()))
            return source->remainingRoots(count, conversations_->channelLastViewedTime(channelId),
                observedReadAt_, observedReadPostId_,
                span ? QHash<QString, quint64>{} : conversations_->readRoots(channelId));
        return count;
    }
    if (!chatArea->isThread) {
        return postSource->unreadCountAfter(count, observedReadPostId_,
            span ? QHash<QString, quint64>{} : conversations_->readRoots(channelId),
            conversations_->channelLastViewedTime(channelId));
    }
    return postSource->unreadCountAfter(count, observedReadPostId_);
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
    if (!postSource)
        return -1;
    QString firstUnreadPostId;
    if (chatArea && following_) {
        const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
        if (const auto* entry = following_->findEntry(
                chatArea->getChannel().id, threadId)) {
            firstUnreadPostId = entry->firstUnreadPostId;
        }
    }
    const auto roots = chatArea && !chatArea->isThread && conversations_
        ? conversations_->readRoots(chatArea->getChannel().id) : QHash<QString, quint64>{};
    if (chatArea && chatArea->latestResponse()) {
        const auto count = unreadEdgeCount(true);
        if (!count) return -1;
        const int explicitRow = postSource->indexOfPost(firstUnreadPostId);
        if (const auto* post = explicitRow >= 0 ? postSource->postAt(explicitRow) : nullptr) {
            if (!post->isDeleted && !post->delete_at && !post->isOwnPost()
                && !roots.contains(firstUnreadPostId) && (post->create_at > observedReadAt_
                || (post->create_at == observedReadAt_ && post->id > observedReadPostId_)))
                return explicitRow;
        }
        if (auto* source = dynamic_cast<LatestResponsePostSource*>(postSource->authoritativeSource()))
            return postSource->indexOfPost(source->firstRemainingRoot(
                count, observedReadAt_, observedReadPostId_, roots));
        return -1;
    }
    return postSource->firstUnreadIndex(unreadEdgeCount(true), observedReadPostId_, firstUnreadPostId, roots);
}

bool ChatLogWidget::navigateToUnreadEdge()
{
    if (!postSource || !chatArea || unreadEdgeCount() == 0) {
        return false; // Let the generic overlay jump to the bottom.
    }
    const int first = firstUnreadEdgeIndex();
    if (first < 0 || first >= postSource->authoritativeItemCount()) {
        return false;
    }
    const UnreadEdgeShortcut::Target target{first, postSource->postIdAt(first)};
    const auto* widget = qobject_cast<PostWidget*>(itemWidget(first));
    const auto alignment = unreadEdgeShortcut_.press(*postSource, target,
        {widget && widget->post.id == target.id ? widget->height() : 0,
         itemVisibility(first).testFlag(ItemVisibility::Body)},
        viewport()->height(), manualUnreadGate_.active());
    if (!alignment) {
        pendingUnread_ = {};
        clearNavigationLock();
        scrollToEnd();
        scheduleReadCursorUpdate();
        return true;
    }

    pendingUnread_ = target;
    scrollToIndex(first, static_cast<Alignment>(*alignment));
    QTimer::singleShot(0, this, &ChatLogWidget::finalizeUnreadEdgeTarget);
    return true;
}

void ChatLogWidget::finalizeUnreadEdgeTarget()
{
    reconcileUnreadTarget();
    if (!postSource || pendingUnread_.index < 0)
        return;
    const int index = pendingUnread_.index;
    auto* widget = qobject_cast<PostWidget*>(itemWidget(index));
    BackendPost* post = postSource->postAt(index);
    if (!widget || !post || widget->post.id != post->id
        || !postSource->isAuthoritativeRow(index)) {
        return;
    }
    if (unreadBoundaryPostId_.isEmpty()) {
        unreadBoundaryEntryPending_ = false;
        setUnreadBoundaryPost(post->id);
    }
    const auto alignment = UnreadEdgeShortcut::alignment(widget->sizeHint().height(), viewport()->height());
    const UnreadEdgeShortcut::Target target{index, post->id};
    if (lockNavigationToPost(target.id, static_cast<Alignment>(alignment), 0))
        unreadEdgeShortcut_.resolved(target);
}

void ChatLogWidget::reconcileUnreadTarget(bool remapped)
{
    if (!postSource || pendingUnread_.index < 0)
        return;
    if (!pendingUnread_.id.isEmpty())
        pendingUnread_.index = postSource->indexOfPost(pendingUnread_.id);
    else if (remapped)
        pendingUnread_.index = firstUnreadEdgeIndex();
    if (pendingUnread_.index < 0 || !postSource->isAuthoritativeRow(pendingUnread_.index)) {
        pendingUnread_ = {};
        return;
    }
    pendingUnread_.id = postSource->postIdAt(pendingUnread_.index);
    if (remapped && !itemWidget(pendingUnread_.index))
        scrollToIndex(pendingUnread_.index, Alignment::Top);
}

bool ChatLogWidget::lockNavigationToPost(const QString& postId,
                                         Alignment alignment,
                                         int quietPeriodMs,
                                         std::optional<SemanticViewportBookmark> semanticBookmark,
                                         bool markUnreadEntry)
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
    pendingUnread_ = {};
    navigationPostId = postId;
    navigationLogicalIndex = index;
    navigationAlignment = alignment;
    _navigationSemanticBookmark = semanticBookmark;
    navigationQuietPeriodMs = std::max(0, quietPeriodMs);
    navigationLockPending = true;
    navigationRecenterPending = false;
    // Activity has already resolved the unread ID. A count-derived row can
    // differ after filtering or sparse placement. Keep both cues on that ID.
    if (markUnreadEntry && postSource->isAuthoritativeRow(index)) {
        unreadBoundaryEntryPending_ = false;
        setUnreadBoundaryPost(postId);
    }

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
        highlightPost(pendingHighlightPostId, pendingHighlightFocus);
    }
    scheduleReadCursorUpdate();
    return true;
}

void ChatLogWidget::scheduleNavigationFinalize()
{
    if (navigationFinalizePending_ || !postSource
        || (!navigationLockPending && !navigationRecenterPending
            && pendingHighlightPostId.isEmpty()))
        return;

    navigationFinalizePending_ = true;
    const auto revision = sourceRevision_;
    QTimer::singleShot(0, this, [this, revision] {
        if (revision != sourceRevision_)
            return;
        navigationFinalizePending_ = false;
        if (navigationLockPending || navigationRecenterPending)
            finalizeNavigationLock();
        // Do not post another zero-timeout callback for an unavailable row.
        // A materialization/source change will wake the deferred highlight.
        if (!pendingHighlightPostId.isEmpty() && findPost(pendingHighlightPostId))
            highlightPost(pendingHighlightPostId, pendingHighlightFocus);
    });
}

void ChatLogWidget::captureUnreadEntryBoundary()
{
    if (!unreadBoundaryEntryPending_ || !isVisible() || !postSource
        || !following_ || !conversations_ || !chatArea)
        return;
    // A retained/reopened timeline can have a newer semantic read-through
    // cursor in Following than this particular viewport. In particular, CRT
    // unread counts may still reflect the old server snapshot until the
    // read acknowledgement completes. Do not reconstruct a false boundary
    // from that count alone.
    const auto* entry = following_->findEntry(
        chatArea->getChannel().id, chatArea->isThread ? chatArea->root_id : QString());
    QString readThrough = observedReadPostId_;
    if (entry && entry->hasLocalProgress()
        && (entry->readThroughCreateAt > observedReadAt_
            || (entry->readThroughCreateAt == observedReadAt_
                && entry->readThroughPostId > observedReadPostId_)
            || readThrough.isEmpty())) {
        readThrough = entry->readThroughPostId;
    }
    const auto count = chatArea->latestResponse() ? unreadEdgeCount(true)
        : postSource->unreadCountAfter(unreadEdgeCount(true), readThrough);
    if (!count) {
        unreadBoundaryEntryPending_ = false;
        return;
    }
    const int index = chatArea->latestResponse() ? firstUnreadEdgeIndex() : postSource->firstUnreadIndex(
        count, readThrough, entry ? entry->firstUnreadPostId : QString(),
        chatArea->isThread ? QHash<QString, quint64>{} : conversations_->readRoots(chatArea->getChannel().id));
    if (index < 0 || !postSource->isAuthoritativeRow(index))
        return;
    const auto postId = postSource->postIdAt(index);
    if (postId.isEmpty())
        return; // Wait for the authoritative identity, not a provisional slot.
    unreadBoundaryEntryPending_ = false;
    setUnreadBoundaryPost(postId);
}

void ChatLogWidget::setUnreadBoundaryPost(const QString& postId)
{
    if (unreadBoundaryPostId_ == postId)
        return;
    const auto previous = unreadBoundaryPostId_;
    unreadBoundaryPostId_ = postId;
    // Only the old/new boundary rows need a geometry update. Offscreen
    // rows recover the marker from the semantic ID on materialization.
    for (const auto& id : {previous, postId}) {
        if (auto* widget = findPost(id))
            applyAuthorRunPresentation(postSource->indexOfPost(id), *widget);
    }
}

void ChatLogWidget::applyAuthorRunPresentation(int index, PostWidget& widget)
{
    const BackendPost* previous = postSource ? postSource->previousAvailablePost(index) : nullptr;
    QDate boundary;
    if (chatArea && postSource && index >= 0 && index < postSource->itemCount()
        && postSource->isAvailable(index)) {
        boundary = PostDateBoundaryPresentation::boundaryDate(widget.post, previous, index == 0);
    }
    widget.setDayBoundary(boundary);
    const bool unreadBoundary = postSource && !unreadBoundaryPostId_.isEmpty()
        && widget.post.id == unreadBoundaryPostId_ && postSource->isAuthoritativeRow(index);
    widget.setUnreadBoundary(unreadBoundary);
    const auto* current = previous ? postSource->postAt(index) : nullptr;
    widget.setAuthorRunContinuation(!unreadBoundary && current
        && PostAuthorRunPolicy::continues(*previous, *current));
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
    // Snapshot the entry boundary before visibility can consume its unread
    // state. This also covers a reopened thread retaining its old source.
    captureUnreadEntryBoundary();
    if (!following_ || !conversations_ || !chatArea || !postSource || !chatArea->isVisible()
        || !chatArea->isActiveWindow()
        || chatArea->readObservationHeld()
        || navigationLockPending || navigationRecenterPending
        || !chatArea->property("sessionBookmark").toString().isEmpty()) {
        return;
    }

    // Reading is a viewport fact, not a navigation fact. LongListWidget owns
    // pixels and translates concrete geometry into ItemVisibility. Among posts
    // whose Bottom edge is visible, advance through the newest semantic
    // (create_at, id) boundary.
    int readIndex = -1;
    BackendPost* readPost = postSource->newestAuthoritativePost(
        materializedIndices(), [this](int index) {
            if (chatArea->latestResponse()
                && !postSource->isPostPositionAuthoritative(postSource->postIdAt(index))) return false;
            if (chatArea->inlineThreads()) {
                const auto* post = postSource->postAt(index);
                if (!post || !post->root_id.isEmpty()) return false;
            }
            return itemVisibility(index).testFlag(ItemVisibility::Bottom);
        }, readIndex);

    if (manualUnreadGate_.active()) {
        const QString gatedPostId = manualUnreadGate_.postId();
        const int gatedIndex = postSource->indexOfPost(gatedPostId);
        if (gatedIndex < 0) {
            manualUnreadGate_.clear();
        } else {
            const auto position = [](const BackendPost* post) -> ManualUnreadVisibilityGate::Position {
                return post ? ManualUnreadVisibilityGate::Position{post->id, post->create_at}
                            : ManualUnreadVisibilityGate::Position{};
            };
            const bool lowerEdgeVisible = isPostLowerEdgeVisible(gatedPostId);
            const auto observation = manualUnreadGate_.observe(lowerEdgeVisible,
                position(postSource->postAt(gatedIndex)), position(readPost));
            if (observation.blocked) {
                qCDebug(lcTimelineTrace).nospace()
                    << "READ_CURSOR_MANUAL_UNREAD_BLOCK list="
                    << static_cast<const void*>(this)
                    << " post=" << gatedPostId
                    << " lowerEdgeVisible=" << lowerEdgeVisible
                    << " highWater=" << observation.highWaterPostId;
                return;
            }

            // Resume from the newest real lower edge observed during the
            // excursion, resolving its current source index by semantic ID.
            if (!observation.highWaterPostId.isEmpty()) {
                const int highWaterIndex = postSource->indexOfPost(observation.highWaterPostId);
                BackendPost* highWaterPost = highWaterIndex >= 0
                    && postSource->isAuthoritativeRow(highWaterIndex)
                    ? postSource->postAt(highWaterIndex) : nullptr;
                if (highWaterPost && (!readPost || AbstractPostSource::isPostChronologicallyAfter(*highWaterPost, *readPost))) {
                    readIndex = highWaterIndex;
                    readPost = highWaterPost;
                }
                qCDebug(lcTimelineTrace).nospace()
                    << "READ_CURSOR_MANUAL_UNREAD_RELEASE list="
                    << static_cast<const void*>(this)
                    << " marker=" << gatedPostId
                    << " highWater=" << observation.highWaterPostId
                    << " effective=" << (readPost ? readPost->id : QString());
            }
        }
    }

    if (!readPost || readIndex < 0) {
        return;
    }

    if (chatArea->isThread && conversations_ && !chatArea->root_id.isEmpty()) {
        const auto& id = chatArea->root_id;
        const int row = postSource->indexOfPost(id);
        if (row >= 0 && postSource->isAuthoritativeRow(row)
            && postSource->isPostPositionAuthoritative(id)
            && itemVisibility(row).testFlag(ItemVisibility::Bottom)) {
            if (const auto* root = postSource->postAt(row); root && root->id == id)
                conversations_->observeThreadRoot(chatArea->getChannel(), *root);
        }
    }

    // Mention receipts require evidence for each actual post, not merely
    // the newest read watermark. Never include offscreen or missing rows.
    if (backend && backend->loggedIn()) {
        for (int index : materializedIndices()) {
            if (!postSource->isAuthoritativeRow(index)
                || !itemVisibility(index).testFlag(ItemVisibility::Bottom)) continue;
            const auto* visible = postSource->postAt(index);
            if (visible && (!chatArea->inlineThreads() || visible->root_id.isEmpty())
                && postSource->isPostPositionAuthoritative(visible->id))
                backend->readReceipts().observeRead(*visible);
        }
    }

    const int first = firstUnreadEdgeIndex();
    unreadEdgeShortcut_.observeFirstUnread(*postSource, first, readIndex,
        first >= 0 && itemVisibility(first).testFlag(ItemVisibility::Bottom));
    const bool advanced = readPost->create_at > observedReadAt_
        || (readPost->create_at == observedReadAt_ && readPost->id > observedReadPostId_);
    if (advanced) {
        observedReadAt_ = readPost->create_at;
        observedReadPostId_ = readPost->id;
    }
    refreshUnreadEdgeBadge();
    // Layout and page arrivals can report the same bottom edge repeatedly.
    // Debounce actual progress, but allow a retry when the next row arrives.
    if (advanced || !readProgressTimer_->isActive()
        || (!chatArea->latestResponse() && readIndex >= postSource->authoritativeItemCount() - 1))
        queueReadProgress(*readPost, readIndex);

    BackendChannel& channel = chatArea->getChannel();
    auto& followingModel = (*following_);
    auto& sidebar = (*conversations_);
    const int authoritativeCount = postSource->authoritativeItemCount();
    const bool sourceTailRead = chatArea->latestResponse()
        ? latestResponseAtEnd(*postSource, channel, sidebar, readPost->create_at, readPost->id)
        : readIndex == authoritativeCount - 1;
    qCDebug(lcTimelineTrace).nospace()
        << "READ_CURSOR list=" << static_cast<const void*>(this)
        << " source=" << sourceName(postSource)
        << " channel=" << channel.id
        << " thread=" << (chatArea->isThread ? chatArea->root_id : QString())
        << " post=" << readPost->id
        << " createAt=" << readPost->create_at
        << " index=" << readIndex
        << " sourceTailRead=" << sourceTailRead
        << " exact=" << postSource->isPostPositionAuthoritative(readPost->id)
        << " viewedAt=" << sidebar.channelLastViewedTime(channel.id)
        << " unreadSpan=" << sidebar.channelUnreadSpan(channel, true)
        << " badge=" << property("mattermostOverlayBottomBadgeText").toString();

    followingModel.observeVisiblePost(sidebar, channel,
        chatArea->isThread ? chatArea->root_id : QString(), *readPost, sourceTailRead,
        postSource->isPostPositionAuthoritative(readPost->id));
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
    if (!following_ || !conversations_ || !chatArea || !postSource)
        return;
    const bool atEnd = chatArea->latestResponse()
        ? latestResponseAtEnd(*postSource, chatArea->getChannel(), *conversations_, post.create_at, post.id)
        : index >= postSource->authoritativeItemCount() - 1;
    if (atEnd) {
        readProgressTimer_->stop(); // Full read owns the authoritative tail.
        return;
    }
    if (!manualUnreadGate_.active() && !readProgressInFlight_
        && unreadEdgeCount() && post.create_at > readProgressSentAt_)
        readProgressTimer_->start(1500);
}

void ChatLogWidget::flushReadProgress()
{
    if (!backend || !following_ || !conversations_ || !chatArea || !postSource
        || readProgressInFlight_ || manualUnreadGate_.active()
        || observedReadPostId_.isEmpty() || observedReadAt_ <= readProgressSentAt_)
        return;
    const int index = postSource->indexOfPost(observedReadPostId_);
    if (index < 0 || !postSource->isAuthoritativeRow(index))
        return;
    const bool atEnd = chatArea->latestResponse()
        ? latestResponseAtEnd(*postSource, chatArea->getChannel(), *conversations_,
                              observedReadAt_, observedReadPostId_)
        : index >= postSource->authoritativeItemCount() - 1;
    if (atEnd)
        return;

    const QString channelId = chatArea->getChannel().id;
    const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
    const quint64 timestamp = observedReadAt_;
    const auto generation = ++readProgressGeneration_;
    QPointer<ChatLogWidget> guard(this);
    readProgressInFlight_ = true;
    const auto completed = [guard, timestamp, generation, threadId](bool success) {
        if (!guard || !guard->readProgressInFlight_
            || guard->readProgressGeneration_ != generation)
            return;
        guard->readProgressInFlight_ = false;
        const bool latest = guard->chatArea && guard->chatArea->latestResponse();
        const bool latestAtEnd = latest && guard->postSource && guard->conversations_
            && latestResponseAtEnd(*guard->postSource, guard->chatArea->getChannel(),
                                   *guard->conversations_, guard->observedReadAt_, guard->observedReadPostId_);
        if (success) {
            guard->readProgressSentAt_ = std::max<uint64_t>(guard->readProgressSentAt_, timestamp);
            if (guard->following_ && guard->conversations_ && guard->chatArea && guard->postSource) {
                const auto* source = guard->postSource.data();
                const int tail = source->authoritativeItemCount() - 1;
                const auto& id = guard->observedReadPostId_;
                const bool repairTail = latest
                    ? latestAtEnd && source->isPostPositionAuthoritative(id)
                    : tail >= 0 && !id.isEmpty()
                    && source->isAuthoritativeRow(tail) && source->postIdAt(tail) == id
                    && source->isPostPositionAuthoritative(id);
                guard->following_->reconcileReadCheckpoint(*guard->conversations_,
                    guard->chatArea->getChannel(), threadId,
                    repairTail ? guard->observedReadAt_ : 0);
            }
            guard->refreshUnreadEdgeBadge();
        }
        if (guard->postSource && !(latest ? latestAtEnd : guard->isAtEnd())
            && (!success || guard->observedReadAt_ > timestamp))
            guard->readProgressTimer_->start(success ? 1500 : 3000);
    };

    QString nextUnreadPostId;
    if (chatArea->latestResponse()) {
        if (auto* source = dynamic_cast<LatestResponsePostSource*>(postSource->authoritativeSource()))
            nextUnreadPostId = source->nextRoot(timestamp, observedReadPostId_);
    } else if (threadId.isEmpty() && postSource->isAuthoritativeRow(index + 1)) {
        if (const auto* next = postSource->postAt(index + 1))
            nextUnreadPostId = next->id;
    }
    if (!following_->checkpointReadThrough(*conversations_, channelId, threadId,
            timestamp, nextUnreadPostId, completed)
        && readProgressGeneration_ == generation)
        readProgressInFlight_ = false;
}

void ChatLogWidget::markPostUnread(const QString& postId)
{
    if (!following_ || !conversations_ || !chatArea || !postSource || postId.isEmpty())
        return;
    const int index = postSource->indexOfPost(postId);
    BackendPost* post = index >= 0 && postSource->isAuthoritativeRow(index)
        ? postSource->postAt(index) : nullptr;
    if (!post) {
        return;
    }

    const QString threadId = chatArea->isThread ? chatArea->root_id : QString();
    const uint64_t createAt = post->create_at;
    unreadEdgeShortcut_.reset();
    pendingUnread_ = {};
    observedReadAt_ = 0;
    observedReadPostId_.clear();
    readProgressSentAt_ = 0;
    ++readProgressGeneration_;
    // The superseded completion is generation-fenced; it will no longer clear
    // this flag. A new marker (including in a thread) must allow future reads.
    readProgressInFlight_ = false;
    readProgressTimer_->stop();
    manualUnreadGate_.markUnread(postId, isPostLowerEdgeVisible(postId));

    const auto revision = sourceRevision_;
    const auto generation = readProgressGeneration_;
    QPointer<ChatLogWidget> guard(this);
    following_->requestMarkUnread(*conversations_, chatArea->getChannel(), threadId,
        postId, createAt, chatArea->teamContextId(),
        [guard, revision, generation, postId](bool success) {
            if (!guard || guard->sourceRevision_ != revision)
                return;
            if (!success && guard->readProgressGeneration_ == generation
                && guard->manualUnreadGate_.postId() == postId) {
                guard->manualUnreadGate_.clear();
            }
            guard->scheduleReadCursorUpdate();
        });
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

void ChatLogWidget::stepMessage(int direction)
{
    int target = adjacentBottomIndex(direction);
    while (target >= 0 && target < itemCount() && isItemAvailable(target)
           && isLocalPresentationIndex(target))
        target += direction;
    scrollToUserBottom(target, direction);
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
    if (!chatArea || !postSource) {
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

    const QString postId = post->id;
    PostWidget* widget = nullptr;
    if (pending) {
        widget = new PostWidget(
            *chatArea->account(), *post, viewport(), chatArea,
            PostWidget::PresentationMode::Pending);
        applyPendingPresentation(*widget, *pending);
    } else {
        widget = new InteractivePostWidget(
            *chatArea->account(), *post, viewport(), chatArea);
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
            << " minHint=" << widget->minimumSizeHint().height()
            << " scroll=" << verticalScrollBar()->value()
            << '/' << verticalScrollBar()->maximum()
            << " atEnd=" << isAtEnd()
            << " viewportLock=" << hasViewportLock()
            << " navigationPost=" << navigationPostId;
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
            qCDebug(lcTimelineTrace).nospace()
                << "DIMENSIONS_COMMITTED list=" << static_cast<const void*>(this)
                << " postId=" << postId << " index=" << currentIndex
                << " scroll=" << verticalScrollBar()->value()
                << '/' << verticalScrollBar()->maximum()
                << " atEnd=" << isAtEnd()
                << " viewportLock=" << hasViewportLock()
                << " navigationPost=" << navigationPostId;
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

    // Filling an interior gap need not change materializedRangeChanged.
    if (postId == pendingHighlightPostId || postId == navigationPostId)
        scheduleNavigationFinalize();
    if (index == pendingUnread_.index)
        QTimer::singleShot(0, this, &ChatLogWidget::finalizeUnreadEdgeTarget);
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

    // The source may already be detached. Use the retiring row's own identity.
    if (heights_ && dynamic_cast<const InteractivePostWidget*>(postWidget)
        && editedPostWidget != widget && !widget->size().isEmpty()) {
        const auto& post = postWidget->post;
        if (!post.isDeleted && !post.id.isEmpty())
            heights_->rows.insert(post.id, new ChatHeightCache::Entry{
                widget->size(), font(), post.update_at, post.edit_at, int(layoutContext_)});
    }
    if (editedPostWidget == widget) {
        editedPostWidget.clear();
    }
    PostListWidget::destroyItemWidget(index, widget);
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

void ChatLogWidget::applyPendingPresentation(PostWidget& widget, const PendingPost& pending)
{
    if (!outbox_)
        return;
    const QString pendingId = pending.pendingPostId;
    const QPointer<PendingPostService> service = outbox_;
    widget.setPendingAttachmentLabels(service->attachmentUploadLabels(pending));
    widget.setPendingDeliveryPresentation(
        PendingPostService::stateText(pending.state, pending.attemptCount,
            pending.interveningPostCount, pending.failureText,
            service->attachmentUploadProgress(pending)),
        pending.state == PendingPostState::Failed,
        [service, pendingId] { if (service) service->retry(pendingId); },
        pending.state == PendingPostState::Sending ? std::function<void()>{}
            : std::function<void()>{[service, pendingId] { if (service) service->cancel(pendingId); }});
}

void ChatLogWidget::reconnectSource()
{
    if (!postSource) {
        return;
    }

    if (auto* outboxSource =
            qobject_cast<OutboxPostSource*>(postSource.data())) {
        sourceConnections.push_back(connect(
            outboxSource, &OutboxPostSource::outgoingPostConfirmed, this, [this] {
                // Hidden tabs take a fresh snapshot the next time they open.
                if (!isVisible()) return;
                unreadBoundaryEntryPending_ = false;
                setUnreadBoundaryPost({});
            }));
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
        reconcileUnreadTarget();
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
        if (pendingUnread_.index >= first)
            pendingUnread_.index += count;
        if (first == 0 && historyDelay_)
            historyDelay_->stop();
        insertItems(first, count, viewportPolicy);
        reconcileUnreadTarget();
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
        if (pendingUnread_.index >= first) {
            if (pendingUnread_.index - first < count) {
                pendingUnread_ = {};
            } else {
                pendingUnread_.index -= count;
            }
        }
        removeItems(first, count);
        reconcileUnreadTarget();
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
        reconcileItemLayout(first, last, postSource->itemCount(), chatArea && chatArea->latestResponse());
        reconcileUnreadTarget(true);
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
        for (int next = std::max(0, first); postSource && next <= std::min(itemCount() - 1, last);) {
            const auto run = postSource->nextAvailableRun(next, std::min(itemCount() - 1, last),
                [this](int index) { return !isItemAvailable(index); });
            if (run.first < 0)
                break;
            qCDebug(lcTimelineTrace).nospace()
                << "SOURCE_RECONCILE_AVAILABLE list="
                << static_cast<const void*>(this)
                << " source=" << sourceName(postSource)
                << " range=[" << run.first << ',' << run.second << ']';
            setRangeAvailable(run.first, run.second, true);
            next = run.second + 1;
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
            qCDebug(lcTimelineTrace).nospace()
                << "REACTION_REFLOW list=" << static_cast<const void*>(this)
                << " postId=" << post.id
                << " scroll=" << verticalScrollBar()->value()
                << '/' << verticalScrollBar()->maximum()
                << " atEnd=" << isAtEnd()
                << " viewportLock=" << hasViewportLock()
                << " navigationPost=" << navigationPostId;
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
        navigationLockPending = true;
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
    positionHistoryToast();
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
        if (selectionToolbar_)
            selectionToolbar_->hide();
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

#include "ChatLogWidget.moc"
