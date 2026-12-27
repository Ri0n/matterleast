#include "PostWidget.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/UserProfileService.h"

#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"

namespace Mattermost {

void PostWidget::on_authorAvatar_clicked()
{
    if (!presentationActive() || authorDialogPending_)
        return;
    if (post.author) {
        UserProfileDialog::showTransient(*_account, *post.author, this);
        return;
    }
    ensureAuthor(true);
}

void PostWidget::ensureAuthor(bool openProfile)
{
    if (!session() || post.user_id.isEmpty()
        || (post.author && !post.author->cachedSidebarProfile && boundAuthor_ == post.author))
        return;

    if (openProfile)
        authorDialogPending_ = true;
    UserProfileService::instance(*session()).ensureUser(post.user_id,
        [this, openProfile, binding = QPointer<QObject>(sessionConnections_), id = post.user_id](const BackendUser* user) {
            if (!binding)
                return;
            if (openProfile)
                authorDialogPending_ = false;
            if (!user || post.user_id != id || !presentationActive())
                return;
            if (post.author != user || boundAuthor_ != user)
                setAuthor(user);
            if (openProfile && isVisible())
                UserProfileDialog::showTransient(*_account, *user, this);
        }, openProfile);
}

} // namespace Mattermost
