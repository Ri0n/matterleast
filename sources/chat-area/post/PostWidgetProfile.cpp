#include "PostWidget.h"
#include "backend/Account.h"

#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"

namespace Mattermost {

void PostWidget::on_authorAvatar_clicked()
{
    if (!post.author || !session()) {
        return;
    }
    UserProfileDialog::showTransient(*session(), *post.author, this, _account.data());
}

} // namespace Mattermost
