#include "PostWidget.h"
#include "backend/Account.h"

#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"

namespace Mattermost {

void PostWidget::on_authorAvatar_clicked()
{
    if (!post.author || !_account) {
        return;
    }
    UserProfileDialog::showTransient(*_account, *post.author, this);
}

} // namespace Mattermost
