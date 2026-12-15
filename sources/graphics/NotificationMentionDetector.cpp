// SPDX-License-Identifier: MIT
#include "NotificationMentionDetector.h"
#include "chat-area/post/MessageFormatter.h"
#include "chat-area/post/UserMentionLinkifier.h"

#include <QPalette>
#include <QTextDocument>

namespace Mattermost {

bool containsPersonalMention(const QString& message, const QString& username)
{
    if (username.isEmpty() || !message.contains(QLatin1Char('@') + username, Qt::CaseInsensitive))
        return false;
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QTextDocument document;
    MessageFormatter::buildMarkdownDocument(document, message);
    UserMentionLinkifier::linkifyWithPalette(document, QPalette());
    return UserMentionLinkifier::userMentions(document).contains(username.toLower());
#else
    // Without the shared Markdown document parser, do not guess.
    return false;
#endif
}

} // namespace Mattermost
