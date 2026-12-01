#include "ChatArea.h"

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"
#include "backend/Storage.h"
#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"

namespace Mattermost {

void ChatArea::on_userAvatar_clicked()
{
    if (isThread) {
        return;
    }

    const BackendUser* user = channel.storage.getUserById(channel.name);
    if (!user) {
        return;
    }

    if (auto* transport = session())
        UserProfileDialog::showTransient(*transport, *user, this, account());
}

} // namespace Mattermost
