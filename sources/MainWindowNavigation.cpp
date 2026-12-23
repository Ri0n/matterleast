#include "mainwindow.h"

#include <memory>

#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/ChannelTree.h"
#include "chat-area/ChatArea.h"
#include "navigation/NavigationUiController.h"
#include "ui_mainwindow.h"

namespace Mattermost {
namespace {

Q_LOGGING_CATEGORY(lcNavigationJump, "mattermost.navigation.jump", QtWarningMsg)

} // namespace

void MainWindow::beginSemanticNavigation()
{
    beginSemanticNavigationFrom(nullptr);
}

void MainWindow::beginSemanticNavigationFrom(Backend* source)
{
    if (source && !admitsNavigationBackend(*source)) return;
    if (auto* controller = findChild<NavigationUiController*>(
            QStringLiteral("navigationUiController"), Qt::FindDirectChildrenOnly)) {
        if (source && !controller->canPresentBackend(*source)) return;
        controller->cancelOtherNavigationRequests(source);
    }
    ++semanticNavigationGeneration;
    if (semanticNavigationGeneration == 0) {
        ++semanticNavigationGeneration;
    }
}

void MainWindow::openDraft(const QString& channelId,
                           const QString& rootId,
                           const QString& draftKey)
{
    if (auto* source = backendOrNull())
        openDraftForBackend(*source, channelId, rootId, draftKey);
}

void MainWindow::openDraftForBackend(Backend& source, const QString& channelId,
                                     const QString& rootId, const QString& draftKey)
{
    if (!NavigationUiController::instance(*this).canPresentBackend(source)
        || channelId.isEmpty() || !source.getStorage().getChannelById(channelId)) {
        return;
    }

    beginSemanticNavigation();
    const QPointer<Backend> sourceGuard(&source);
    const quint64 generation = semanticNavigationGeneration;

    auto& navigation = NavigationUiController::instance(*this);
    auto* account = navigationAccountForBackend(source);
    auto* channel = source.getStorage().getChannelById(channelId);
    if (!account || !channel) return;
    if (rootId.isEmpty()) {
        if (auto* area = navigation.activateChannel(*account, *channel)) {
            navigation.presentChannel(area);
            area->restoreDraftAndFocus(draftKey);
        }
        return;
    }

    openChannelPostForBackend(source, channelId, {}, rootId, {}, false, false, false);
    QTimer::singleShot(0, this, [this, sourceGuard, channelId, rootId, draftKey, generation] {
        if (!sourceGuard || generation != semanticNavigationGeneration) return;
        if (auto* thread = NavigationUiController::instance(*this)
                               .findThreadForBackend(*sourceGuard, channelId, rootId))
            thread->restoreDraftAndFocus(draftKey);
    });
}

void MainWindow::openChannelPost(const QString& channelId,
                                 const QString& postId,
                                 const QString& rootId,
                                 const QStringList& contextPostIds,
                                 bool reachedOldest,
                                 bool reachedNewest,
                                 bool preserveIfOpen)
{
    if (!backendOrNull()) return;
    openChannelPostForBackend(backendInstance(), channelId, postId, rootId, contextPostIds,
                              reachedOldest, reachedNewest, preserveIfOpen);
}

void MainWindow::revealDockRoot(ChatArea* thread, quint64 navigationGeneration)
{
    auto* parent = NavigationUiController::instance(*this).visibleParentForDock(thread);
    if (!parent) return;

    const QString rootId = thread->root_id;
    parent->preparePostNavigation();
    auto readHold = parent->holdReadObservation();
    const auto current = [window = QPointer<MainWindow>(this), navigationGeneration,
                          dock = QPointer<ChatArea>(thread),
                          page = QPointer<ChatArea>(parent)] {
        return window && page && dock
            && window->semanticNavigationGeneration == navigationGeneration
            && NavigationUiController::instance(*window).visibleParentForDock(dock) == page;
    };
    // Let the splitter settle and the channel install its source first.
    const auto reveal = [current, parent, rootId, readHold] {
        (void)readHold;
        if (!current()) return;
        if (parent->lockNavigationToPost(rootId, 0)) {
            parent->highlightPostWhenReady(rootId, {}, false);
            return;
        }
        parent->account()->posts().loadChannelAround(parent->getChannel(), rootId,
            [current, parent, rootId, readHold](const PostRepository::Context& context) {
                (void)readHold;
                if (current() && context.success
                    && parent->ensurePinnedPostVisible(rootId, context.postIds,
                                                       context.reachedOldest, context.reachedNewest)
                    && parent->lockNavigationToPost(rootId, 0))
                    parent->highlightPostWhenReady(rootId, {}, false);
            }, true, 0, false, channelHistoryMode(parent->inlineThreads()));
    };
    if (parent->getChannel().postIdToPost.contains(rootId)) {
        QTimer::singleShot(0, parent, reveal);
    } else {
        parent->account()->posts().loadPost(rootId, [reveal](const PostRepository::PostResult& result) {
            if (result.success) reveal();
        });
    }
}

void MainWindow::openChannelPostForBackend(Backend& source, const QString& channelId,
                                           const QString& postId, const QString& rootId,
                                           const QStringList& contextPostIds,
                                           bool reachedOldest, bool reachedNewest,
                                           bool preserveIfOpen, bool revealRootInParent,
                                           bool unreadTarget)
{
    auto* account = navigationAccountForBackend(source);
    if (!account) return;
    const QPointer<Backend> sourceGuard(&source);
    const quint64 navigationGeneration = semanticNavigationGeneration;
    if (channelId.isEmpty()) {
        return;
    }

    BackendChannel* channel = source.getStorage().getChannelById(channelId);
    if (!channel || source.getStorage().channelMembershipUnconfirmed(channelId)) {
        return;
    }

    if (!postId.isEmpty()) {
        QStringList indexedContext;
        indexedContext.reserve(contextPostIds.size());
        for (int index = 0; index < contextPostIds.size(); ++index) {
            indexedContext.push_back(QString::number(index) + QLatin1Char(':')
                                     + contextPostIds.at(index));
        }
        qCDebug(lcNavigationJump).nospace()
            << "JUMP_OPEN channel=" << channelId
            << " post=" << postId
            << " root=" << rootId
            << " contextCount=" << contextPostIds.size()
            << " reachedOldest=" << reachedOldest
            << " reachedNewest=" << reachedNewest
            << " preserveIfOpen=" << preserveIfOpen
            << " context=[" << indexedContext.join(QLatin1Char(',')) << ']';
    }

    auto& navigationUi = NavigationUiController::instance(*this);
    if (!navigationUi.canPresentAccount(*account)) return;

    // Contextual navigation first chooses the thread's parent channel tab,
    // irrespective of whether the active tab is pinned. Explicit thread-only
    // tabs (middle click / move to tab) and detached windows stay independent.
    const ChannelPostTarget target{postId, contextPostIds, reachedOldest, reachedNewest,
                                   rootId.isEmpty(), unreadTarget};
    if (!rootId.isEmpty()) {
        const bool parentTarget = revealRootInParent && postId == rootId && !contextPostIds.isEmpty();
        navigationUi.selectContextualThreadTab(*account, channelId, rootId, parentTarget);
        const bool independentThread =
            navigationUi.hasIndependentThreadPresentation(*account, channelId, rootId);
        ChatArea* centralArea = ui->channelList->getCurrentPage();
        if (!independentThread
            && (!centralArea
                || navigationUi.shouldOpenParentChannelForThread(*account, channelId))) {
            centralArea = navigationUi.activateChannel(*account, *channel,
                                                       parentTarget ? &target : nullptr);
            if (!centralArea) return;
            // Only the thread history entry needs to wait. The parent already
            // owns the target and must not request or reveal it again.
            if (parentTarget)
                revealRootInParent = false;

            // ChannelTree records the newly activated main-channel location on
            // the next event-loop turn. Let that settle before presenting the
            // thread, otherwise its delayed history update can arrive after the
            // thread record and make the parent channel look like the active
            // semantic destination.
            auto readHold = revealRootInParent && (postId.isEmpty() || postId == rootId)
                ? centralArea->holdReadObservation() : nullptr;
            QPointer<MainWindow> guard(this);
            QTimer::singleShot(0, this,
                [guard, sourceGuard, channelId, postId, rootId, contextPostIds, readHold,
                 reachedOldest, reachedNewest, preserveIfOpen, revealRootInParent, unreadTarget, navigationGeneration] {
                    (void)readHold;
                    if (guard && sourceGuard && navigationGeneration == guard->semanticNavigationGeneration) {
                        guard->openChannelPostForBackend(*sourceGuard, channelId, postId, rootId,
                                               contextPostIds, reachedOldest,
                                               reachedNewest, preserveIfOpen, revealRootInParent, unreadTarget);
                    }
                });
            return;
        }

        ChatArea* threadArea = navigationUi.findThreadForBackend(source, channelId, rootId);
        if (threadArea && preserveIfOpen) {
            navigationUi.presentThread(threadArea);
            threadArea->refreshReadState();
            return;
        }

        const bool created = !threadArea;
        if (!threadArea) {
            ChatArea* parentArea = centralArea;
            if (!parentArea || &parentArea->getChannel() != channel) {
                parentArea = nullptr;
            }


            threadArea = new ChatArea(account, *channel, rootId, parentArea,
                                      ui->channelList->teamContextFor(*channel));
            if (parentArea) {
                parentArea->threadsAreas.insert(threadArea);
            }
        }

        // Only a dock beside its own channel can delegate the root jump.
        // Explicit replies keep their thread-local position and highlight.
        const bool rootTarget = postId == rootId && !independentThread
            && centralArea && !centralArea->isThread && &centralArea->getChannel() == channel;
        if (postId.isEmpty() || rootTarget) {
            navigationUi.presentThread(threadArea);
            if (created || (!preserveIfOpen && !rootTarget)) {
                threadArea->goToNewest();
            }
            threadArea->refreshReadState();
            if (rootTarget && parentTarget)
                centralArea->positionChannelPost(target);
            else if (revealRootInParent)
                revealDockRoot(threadArea, navigationGeneration);
            return;
        }

        // A permalink/notification/queue activation is an explicit semantic
        // target and may reposition an existing thread. Callers that truly want
        // presentation-only behaviour can still opt into preserveIfOpen above.
        threadArea->preparePostNavigation();
        auto readHold = threadArea->holdReadObservation();
        navigationUi.presentThread(threadArea);

        QPointer<ChatArea> threadGuard(threadArea);
        QPointer<MainWindow> windowGuard(this);
        QTimer::singleShot(0, threadArea,
            [threadGuard, windowGuard, postId, navigationGeneration, readHold] {
                (void)readHold;
                if (!threadGuard || !windowGuard
                    || navigationGeneration != windowGuard->semanticNavigationGeneration
                    || !threadGuard->lockNavigationToPost(postId, 0)) {
                    return;
                }
                threadGuard->highlightPostWhenReady(postId);
            });
        return;
    }

    ChatArea* area = navigationUi.activateChannel(*account, *channel,
                                                   postId.isEmpty() ? nullptr : &target);
    if (!area) return;
    navigationUi.presentChannel(area);
    if (postId.isEmpty())
        area->refreshReadState();
}

} // namespace Mattermost
