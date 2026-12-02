#include "mainwindow.h"

#include "ui_mainwindow.h"
#include "backend/Account.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/SidebarItem.h"
#include "chat-area/ChatArea.h"
#include "navigation/NavigationUiController.h"
#include "post-collection/PostCollectionView.h"

namespace Mattermost {

void MainWindow::openAccountDestination(Account& account, int destination, const QString& teamId)
{
    auto& navigation = NavigationUiController::instance(*this);
    if (!navigation.canPresentAccount(account) || !account.storage()->loginUser)
        return;
    Q_UNUSED(teamId)

    PostCollectionView::Mode mode;
    switch (destination) {
    case SidebarItem::SavedDestination:
        mode = PostCollectionView::Mode::Saved;
        break;
    case SidebarItem::DraftsDestination:
        mode = PostCollectionView::Mode::Drafts;
        break;
    case SidebarItem::RecentMentionsDestination:
        mode = PostCollectionView::Mode::RecentMentions;
        break;
    default:
        return;
    }

    PostCollectionView* page = nullptr;
    for (auto* candidate : ui->chatAreaStackedWidget->findChildren<PostCollectionView*>(
            QString(), Qt::FindDirectChildrenOnly)) {
        if (candidate->account() == &account && candidate->viewMode() == mode) {
            page = candidate;
            break;
        }
    }
    if (!page) {
        page = new PostCollectionView(account, mode, ui->chatAreaStackedWidget);
        if (mode == PostCollectionView::Mode::Drafts) {
            connect(page, &PostCollectionView::draftActivated, this,
                    [this, page](const QString& channelId, const QString& rootId,
                                 const QString& draftKey) {
                auto* owner = page->account();
                if (!owner) return;
                if (auto* transport = owner->backend()) {
                    openDraftForBackend(*transport, channelId, rootId, draftKey);
                    return;
                }
                auto& controller = NavigationUiController::instance(*this);
                if (!controller.canPresentAccount(*owner)) return;
                beginSemanticNavigation();
                controller.openCachedConversation(*owner, channelId, rootId, {});
                auto* area = rootId.isEmpty() ? ui->channelList->getCurrentPage()
                    : controller.findThreadForAccount(*owner, channelId, rootId);
                if (area && area->account() == owner && area->getChannel().id == channelId)
                    area->restoreDraftAndFocus(draftKey);
            });
        }
    }
    showCollectionPage(page);
    switch (mode) {
    case PostCollectionView::Mode::Saved:
        page->activateSaved();
        break;
    case PostCollectionView::Mode::Drafts:
        page->activateDrafts();
        break;
    case PostCollectionView::Mode::RecentMentions:
        page->activateRecentMentions();
        break;
    default:
        break;
    }
}

} // namespace Mattermost
