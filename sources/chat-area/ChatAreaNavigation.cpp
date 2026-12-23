#include "ChatArea.h"

#include <memory>
#include <utility>

#include <QPointer>

#include "ChannelPostSource.h"
#include "ChatLogWidget.h"
#include "ThreadPostSource.h"
#include "ui_ChatArea.h"

namespace Mattermost {

bool ChatArea::hasChannelPostPosition(const QString& postId) const
{
    if (isThread || !postSource || !postSource->isPostPositionAuthoritative(postId))
        return false;
    const int row = postSource->indexOfPost(postId);
    return row >= 0 && postSource->isAvailable(row);
}

bool ChatArea::positionChannelPost(const ChannelPostTarget& target)
{
    preparePostNavigation();
    if (!target.contextPostIds.isEmpty()
        && !(target.contextPostIds.size() == 1 && hasChannelPostPosition(target.postId))
        && !ensurePinnedPostVisible(target.postId, target.contextPostIds,
                                    target.reachedOldest, target.reachedNewest)) {
        return false;
    }
    if (lockNavigationToPost(target.postId, 0, target.unreadTarget)) {
        highlightPostWhenReady(target.postId, {}, target.focusPost);
        return true;
    }
    // Anchor beside a filtered event without flashing an unrelated post.
    const auto neighbour = postSource
        ? postSource->visibleNeighbourOfHiddenPost(target.postId) : QString();
    if (neighbour.isEmpty())
        return false;
    const auto* history = postSource->authoritativeSource();
    const bool nextUnread = target.unreadTarget
        && history->indexOfPost(neighbour) > history->indexOfPost(target.postId);
    if (!lockNavigationToPost(neighbour, 0, nextUnread))
        return false;
    if (nextUnread)
        highlightPostWhenReady(neighbour, {}, target.focusPost);
    return true;
}

bool ChatArea::ensurePostVisible(const QString& postId)
{
    if (postId.isEmpty() || !ui || !ui->listWidget) {
        return false;
    }
    return ui->listWidget->ensurePostVisible(postId);
}

bool ChatArea::ensurePinnedPostVisible(const QString& postId,
                                       const QStringList& contextPostIds,
                                       bool reachedOldest,
                                       bool reachedNewest)
{
    if (postId.isEmpty() || !ui || !ui->listWidget) {
        return false;
    }

    AbstractPostSource* listSource = ui->listWidget->source();
    auto* source = listSource
        ? qobject_cast<ChannelPostSource*>(listSource->authoritativeSource())
        : nullptr;
    if (!source) {
        return ensurePostVisible(postId);
    }

    // ChannelPostSource owns logical identity placement. Publish the complete
    // request-local context atomically before LongListWidget is asked to center
    // or lock the target, so no single guessed row can flash on screen first.
    return source->adoptNavigationContext(postId, contextPostIds,
                                          reachedOldest, reachedNewest);
}

bool ChatArea::lockNavigationToPost(const QString& postId, int quietPeriodMs, bool unreadTarget)
{
    if (postId.isEmpty() || !ui || !ui->listWidget) {
        return false;
    }

    // ChatLogWidget owns only semantic post identity. LongListWidget owns the
    // actual viewport lock: fitting targets stay centred as their own geometry
    // settles, oversized targets are top-aligned, and unrelated reflow preserves
    // the target's current screen Y. Authoritative source remaps only change the
    // locked logical identity without creating a visible jump.
    return ui->listWidget->lockNavigationToPost(postId,
                                                LongListWidget::Alignment::Center,
                                                quietPeriodMs, std::nullopt, unreadTarget);
}

void ChatArea::highlightPostWhenReady(const QString& postId,
                                              std::function<void()> onPresented, bool focusPost)
{
    if (postId.isEmpty() || !ui || !ui->listWidget) {
        return;
    }

    AbstractPostSource* listSource = ui->listWidget->source();
    auto* source = listSource
        ? qobject_cast<ThreadPostSource*>(listSource->authoritativeSource())
        : nullptr;
    if (!source || source->isPostReadyForNavigation(postId)) {
        ui->listWidget->highlightPost(postId, focusPost);
        if (onPresented) {
            onPresented();
        }
        return;
    }

    // A cold permalink may have a renderable semantic island before its ordinal
    // is known. The disk cache can likewise hydrate a verified thread suffix
    // *before* the in-flight server request finishes; listen for availability,
    // not only request completion, so cached navigation can present promptly.
    const std::uint64_t generation = viewportNavigationGeneration;
    QPointer<ChatArea> guard(this);
    auto finishConnection = std::make_shared<QMetaObject::Connection>();
    auto availableConnection = std::make_shared<QMetaObject::Connection>();
    const auto tryPresent =
        [guard, source, postId, generation, finishConnection, availableConnection, focusPost,
         onPresented = std::move(onPresented)](int, int) mutable {
        if (!guard || generation != guard->viewportNavigationGeneration) {
            QObject::disconnect(*finishConnection);
            QObject::disconnect(*availableConnection);
            return;
        }
        if (!source->isPostReadyForNavigation(postId)) {
            return;
        }

        QObject::disconnect(*finishConnection);
        QObject::disconnect(*availableConnection);
        if (guard->ui && guard->ui->listWidget) {
            guard->ui->listWidget->highlightPost(postId, focusPost);
            if (onPresented) {
                onPresented();
            }
        }
    };
    *finishConnection = connect(source, &AbstractPostSource::rangeRequestFinished,
                                this, tryPresent);
    *availableConnection = connect(source, &AbstractPostSource::rangeAvailable,
                                   this, tryPresent);
}

} // namespace Mattermost
