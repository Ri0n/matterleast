#pragma once

#include <QString>
#include <QVector>

namespace Mattermost::QuotedReplyFormat {

constexpr int PreviewTextLimit = 160;

// A partial quote is ordinary editable Markdown, not a structured reply.
QString buildSelection(const QString& postId, const QString& author, const QString& selection);
struct SelectionInsertion {
    QString text;
    int cursor = -1; // Absolute UTF-16 position after insertion.
};
SelectionInsertion insertSelection(const QString& draft, int position, const QString& quote);

// Shared block boundaries for Widgets rendering and permalink projection.
struct MessageSegment {
    bool quote = false;
    QString text;
    bool fenced = false;
};
QVector<MessageSegment> splitMessageSegments(const QString& message, bool separateFences = false);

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
