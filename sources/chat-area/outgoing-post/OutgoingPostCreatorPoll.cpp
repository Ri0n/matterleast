#include "OutgoingPostCreator.h"

#include <QMessageBox>

#include "backend/PostProps.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/ChatArea.h"

namespace Mattermost {


QString OutgoingPostCreator::pollCommandTeamId() const
{
    if (channel && channel->team) {
        return channel->team->id;
    }

    // DM/GM channels do not belong to a team, but Mattermost slash commands
    // still execute in a team context. A thread inherits its parent chat context.
    for (QWidget* widget = parentWidget(); widget; widget = widget->parentWidget()) {
        auto* area = qobject_cast<ChatArea*>(widget);
        if (!area) {
            continue;
        }
        return area->teamContextId();
    }

    return QString();
}

void OutgoingPostCreator::createPoll()
{
    if (outgoingPostData) {
        return;
    }

    if (isEditingPost()) {
        QMessageBox::information(this, tr("Cannot create poll"),
                                 tr("Finish or cancel the current edit before creating a poll."));
        return;
    }

    if (!property(PostProps::ReplyToPostId).toString().isEmpty()) {
        QMessageBox::information(this, tr("Cannot create poll"),
                                 tr("Cancel the quoted reply before creating a poll."));
        return;
    }

    if (!toPlainText().trimmed().isEmpty() || attachmentList) {
        QMessageBox::information(this, tr("Cannot create poll"),
                                 tr("Send or clear the current draft before creating a poll."));
        return;
    }

    // Keep poll creation on the same composer state machine as the existing
    // /poll path. This preserves send/retry/status handling and leaves the
    // command itself as a backwards-compatible keyboard entry point.
    setPlainText(QStringLiteral("/poll"));
    sendPostButtonAction();

    // sendPostButtonAction() only opens the modeless QDialog and returns. The
    // synthetic command is no longer needed; accepted poll data is captured
    // independently by the dialog's accepted signal.
    if (toPlainText() == QStringLiteral("/poll")) {
        clear();
    }
}

} // namespace Mattermost
