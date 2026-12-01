#include "mainwindow.h"

#include <memory>

#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>

#include "backend/Backend.h"
#include "backend/Account.h"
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
    const QString accountId = ui->channelList->accountIdForBackend(&source);
    const quint64 generation = semanticNavigationGeneration;

    if (rootId.isEmpty()) {
        auto completion = std::make_shared<QMetaObject::Connection>();
        QPointer<MainWindow> guard(this);
        *completion = connect(
            ui->channelList, &ChannelTree::storedChannelOpenFinished, this,
            [guard, completion, sourceGuard, accountId, channelId, draftKey, generation](
                const QString& completedAccountId, const QString& completedChannelId,
                bool opened) {
                if (completedAccountId != accountId || completedChannelId != channelId) {
                    return;
                }
                QObject::disconnect(*completion);
                if (!guard || !sourceGuard || !opened || guard->semanticNavigationGeneration != generation) {
                    return;
                }
                QTimer::singleShot(0, guard.data(),
                                   [guard, sourceGuard, channelId, draftKey, generation] {
                    if (!guard || !sourceGuard || guard->semanticNavigationGeneration != generation) {
                        return;
                    }
                    ChatArea* area = guard->ui->channelList->getCurrentPage();
                    if (area && &area->getBackend() == sourceGuard.data()
                        && area->getChannel().id == channelId) {
                        area->restoreDraftAndFocus(draftKey);
                    }
                });
            });

        ui->channelList->openStoredChannelForAccount(channelId, accountId);
        ChatArea* area = ui->channelList->getCurrentPage();
        if (area && &area->getBackend() == &source && area->getChannel().id == channelId) {
            QObject::disconnect(*completion);
            area->restoreDraftAndFocus(draftKey);
        }
        return;
    }

    auto completion = std::make_shared<QMetaObject::Connection>();
    QPointer<MainWindow> guard(this);
    *completion = connect(
        ui->channelList, &ChannelTree::storedChannelOpenFinished, this,
        [guard, completion, sourceGuard, accountId, channelId, rootId, draftKey, generation](
            const QString& completedAccountId, const QString& completedChannelId,
            bool opened) {
            if (completedAccountId != accountId || completedChannelId != channelId) {
                return;
            }
            QObject::disconnect(*completion);
            if (!guard || !sourceGuard || !opened || guard->semanticNavigationGeneration != generation) {
                return;
            }
            QTimer::singleShot(0, guard.data(),
                               [guard, sourceGuard, channelId, rootId, draftKey, generation] {
                if (!guard || !sourceGuard || guard->semanticNavigationGeneration != generation) {
                    return;
                }
                if (ChatArea* thread = NavigationUiController::instance(*guard)
                                           .findThreadForBackend(*sourceGuard, channelId, rootId)) {
                    thread->restoreDraftAndFocus(draftKey);
                }
            });
        });

    openChannelPostForBackend(source, channelId, {}, rootId, {}, false, false, false);
    QTimer::singleShot(
        0, this, [this, completion, sourceGuard, channelId, rootId, draftKey, generation] {
        if (!sourceGuard || generation != semanticNavigationGeneration) return;
        if (ChatArea* thread = NavigationUiController::instance(*this)
                                   .findThreadForBackend(*sourceGuard, channelId, rootId)) {
            QObject::disconnect(*completion);
            thread->restoreDraftAndFocus(draftKey);
        }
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

void MainWindow::openChannelPostForBackend(Backend& source, const QString& channelId,
                                           const QString& postId, const QString& rootId,
                                           const QStringList& contextPostIds,
                                           bool reachedOldest, bool reachedNewest,
                                           bool preserveIfOpen)
{
    if (!admitsNavigationBackend(source)) return;
    const QString accountId = ui->channelList->accountIdForBackend(&source);
    const QPointer<Backend> sourceGuard(&source);
    const quint64 navigationGeneration = semanticNavigationGeneration;
    if (channelId.isEmpty()) {
        return;
    }

    BackendChannel* channel = source.getStorage().getChannelById(channelId);
    if (!channel) {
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
    if (!navigationUi.canPresentBackend(source)) return;

    // openStoredChannel() may have to join a public channel asynchronously.
    // Preserve the complete semantic navigation request so the eventual channel
    // admission resumes the original permalink/thread jump rather than merely
    // leaving the newly joined channel open at its default position.
    const auto armStoredChannelRetry = [this, sourceGuard, accountId, channelId, postId, rootId,
                                        contextPostIds, reachedOldest,
                                        reachedNewest, preserveIfOpen,
                                        navigationGeneration] {
        auto connection = std::make_shared<QMetaObject::Connection>();
        QPointer<MainWindow> guard(this);
        *connection = connect(ui->channelList, &ChannelTree::storedChannelOpenFinished,
                              this,
                              [guard, connection, sourceGuard, accountId, channelId, postId, rootId,
                               contextPostIds, reachedOldest, reachedNewest,
                               preserveIfOpen, navigationGeneration](const QString& completedAccountId,
                                              const QString& completedChannelId,
                                              bool opened) {
            if (completedAccountId != accountId || completedChannelId != channelId) {
                return;
            }
            QObject::disconnect(*connection);
            if (!guard || !sourceGuard || !opened
                || navigationGeneration != guard->semanticNavigationGeneration) {
                return;
            }

            QTimer::singleShot(0, guard.data(),
                [guard, sourceGuard, channelId, postId, rootId, contextPostIds,
                 reachedOldest, reachedNewest, preserveIfOpen, navigationGeneration] {
                    if (guard && sourceGuard && navigationGeneration == guard->semanticNavigationGeneration) {
                        guard->openChannelPostForBackend(*sourceGuard, channelId, postId, rootId,
                                               contextPostIds, reachedOldest,
                                               reachedNewest, preserveIfOpen);
                    }
                });
        });
        return connection;
    };

    // Contextual navigation first chooses the thread's parent channel tab,
    // irrespective of whether the active tab is pinned. Explicit thread-only
    // tabs (middle click / move to tab) and detached windows stay independent.
    if (!rootId.isEmpty()) {
        navigationUi.selectContextualThreadTab(source, channelId, rootId);
        const bool independentThread =
            navigationUi.hasIndependentThreadPresentation(source, channelId, rootId);
        ChatArea* centralArea = ui->channelList->getCurrentPage();
        if (!independentThread
            && (!centralArea
                || navigationUi.shouldOpenParentChannelForThread(source, channelId))) {
            const auto retryConnection = armStoredChannelRetry();
            ui->channelList->openStoredChannelForAccount(channelId, accountId);
            centralArea = ui->channelList->getCurrentPage();
            if (!centralArea || &centralArea->getChannel() != channel) {
                return;
            }
            QObject::disconnect(*retryConnection);

            // ChannelTree records the newly activated main-channel location on
            // the next event-loop turn. Let that settle before presenting the
            // thread, otherwise its delayed history update can arrive after the
            // thread record and make the parent channel look like the active
            // semantic destination.
            QPointer<MainWindow> guard(this);
            QTimer::singleShot(0, this,
                [guard, sourceGuard, channelId, postId, rootId, contextPostIds,
                 reachedOldest, reachedNewest, preserveIfOpen, navigationGeneration] {
                    if (guard && sourceGuard && navigationGeneration == guard->semanticNavigationGeneration) {
                        guard->openChannelPostForBackend(*sourceGuard, channelId, postId, rootId,
                                               contextPostIds, reachedOldest,
                                               reachedNewest, preserveIfOpen);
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

            auto* account = navigationAccount(accountId);
            if (!account || account->backend() != &source)
                return;
            threadArea = new ChatArea(account, *channel, rootId, parentArea,
                                      ui->channelList->teamContextFor(*channel));
            if (parentArea) {
                parentArea->threadsAreas.insert(threadArea);
            }
        }

        if (postId.isEmpty()) {
            navigationUi.presentThread(threadArea);
            if (created || !preserveIfOpen) {
                threadArea->goToNewest();
            }
            threadArea->refreshReadState();
            return;
        }

        // A permalink/notification/queue activation is an explicit semantic
        // target and may reposition an existing thread. Callers that truly want
        // presentation-only behaviour can still opt into preserveIfOpen above.
        threadArea->preparePostNavigation();
        navigationUi.presentThread(threadArea);

        QPointer<ChatArea> threadGuard(threadArea);
        QPointer<MainWindow> windowGuard(this);
        QTimer::singleShot(0, threadArea,
            [threadGuard, windowGuard, postId, navigationGeneration] {
                if (!threadGuard || !windowGuard
                    || navigationGeneration != windowGuard->semanticNavigationGeneration
                    || !threadGuard->lockNavigationToPost(postId, 0)) {
                    return;
                }
                threadGuard->highlightPostWhenReady(postId);
            });
        return;
    }

    const auto retryConnection = armStoredChannelRetry();
    ui->channelList->openStoredChannelForAccount(channelId, accountId);
    ChatArea* area = ui->channelList->getCurrentPage();
    if (!area || &area->getChannel() != channel) {
        return;
    }
    QObject::disconnect(*retryConnection);
    navigationUi.presentChannel(area);

    if (postId.isEmpty()) {
        // Re-evaluate the already visible viewport for repeated Following/
        // Attention activation. This does not mark the channel by navigation;
        // ChatLogWidget still requires a concrete post lower edge in view.
        area->refreshReadState();
        return;
    }

    // openStoredChannel() may synchronously activate/init the ChatArea and queue
    // its weak default "show newest" position. Invalidate that intent now,
    // before this function queues the actual semantic navigation work.
    area->preparePostNavigation();

    // A freshly opened lazy ChatArea installs its ChannelPostSource on the next
    // event-loop turn. Publish the already-fetched permalink context before
    // asking ChatLogWidget to establish the one semantic viewport lock.
    QPointer<ChatArea> areaGuard(area);
    QPointer<MainWindow> windowGuard(this);
    QTimer::singleShot(0, area,
        [areaGuard, windowGuard, postId, contextPostIds, reachedOldest, reachedNewest,
         navigationGeneration] {
            if (!areaGuard || !windowGuard
                || navigationGeneration != windowGuard->semanticNavigationGeneration) {
                return;
            }

            if (!contextPostIds.isEmpty()
                && !areaGuard->ensurePinnedPostVisible(postId, contextPostIds,
                                                       reachedOldest, reachedNewest)) {
                qCDebug(lcNavigationJump).nospace()
                    << "JUMP_APPLY post=" << postId << " contextReady=false";
                return;
            }

            const bool navigationReady = areaGuard->lockNavigationToPost(postId, 0);
            qCDebug(lcNavigationJump).nospace()
                << "JUMP_APPLY post=" << postId
                << " contextReady=" << navigationReady;
            if (!navigationReady) {
                return;
            }
            areaGuard->highlightPostWhenReady(postId);
        });
}

} // namespace Mattermost
