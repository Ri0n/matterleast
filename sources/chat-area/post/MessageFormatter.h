#pragma once

#include <QColor>
#include <QString>
#include <QtGlobal>
#include <QTextFormat>

class QTextDocument;

namespace Mattermost {

class EmojiRegistry;
namespace MessageFormatter {

// Only shortcode replacement sets this property; Markdown image URLs cannot
// acquire it. Quick uses it to distinguish trusted emoji from attachments.
constexpr int RegistryEmojiSourceProperty = QTextFormat::UserProperty + 1;

QString formatMessageText(const QString& text, EmojiRegistry* registry = nullptr);
// Restore URL tooltips after Qt's QTextDocument -> HTML serialization.
QString htmlWithLinkToolTips(const QString& html);
// Resolve a Mattermost file path, not a fetchable URL. Callers must also
// authorize the returned ID against the current post's image metadata.
QString attachmentFileIdForImageSource(const QString& source);

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
void buildMarkdownDocument(QTextDocument& document, const QString& text,
                           EmojiRegistry* registry = nullptr,
                           const QColor& inlineCodeTextColor = QColor());
#endif

} // namespace MessageFormatter
} // namespace Mattermost
