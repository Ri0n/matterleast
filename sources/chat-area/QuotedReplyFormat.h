#pragma once

#include <QString>

namespace Mattermost::QuotedReplyFormat {

constexpr int PreviewTextLimit = 160;

QString compactText(const QString& message, bool hasAttachments,
                    int limit = PreviewTextLimit);
QString buildFallback(const QString& postId,
                      const QString& author,
                      const QString& message,
                      bool hasAttachments);
QString fallbackPrefix(const QString& wireMessage);
QString stripFallback(const QString& wireMessage);

// Parse only a fallback matching the authoritative reply property. A normal
// user-authored block quote (or mismatched redirect) is not a reply preview.
struct FallbackPreview {
    QString author;
    QString text;
    QString body;
    bool valid = false;
};
FallbackPreview parseFallback(const QString& wireMessage, const QString& expectedPostId);

} // namespace Mattermost::QuotedReplyFormat
