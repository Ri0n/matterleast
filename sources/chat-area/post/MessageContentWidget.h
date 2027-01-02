#pragma once

#include <functional>

#include <QByteArray>
#include <QImage>
#include <QSet>
#include <QPointer>
#include <QString>
#include <QtGlobal>
#include <QWidget>

class QEvent;
class QPoint;
class QTextBrowser;
class QTextDocumentFragment;
class QUrl;
class QVBoxLayout;

namespace Mattermost {

class EmojiRegistry;
class AttachmentService;
class WidgetPreviewRequests;

class MessageContentWidget : public QWidget
{
    Q_OBJECT

public:
    using InlineImageDataCallback = std::function<void(const QByteArray&)>;
    using InlineImageLoader = std::function<void(
        const QString& fileId,
        bool thumbnail,
        InlineImageDataCallback callback)>;

    struct InlineImage {
        QString fileId;
        QImage rendered;
        bool isNull() const { return fileId.isEmpty() && rendered.isNull(); }
    };

    explicit MessageContentWidget(QWidget* parent = nullptr);
    static bool openPlainTextFile(const QString& path, const QString& mime, QWidget* parent);

    void setEmojiRegistry(EmojiRegistry* registry);
    void setExternalImageService(AttachmentService* service);
    void setInlineAttachmentContext(const QSet<QString>& imageFileIds,
                                    InlineImageLoader imageLoader,
                                    bool showPreviews = true);
    QSet<QString> inlineAttachmentFileIds() const;
    InlineImage inlineImageAt(const QPoint& globalPos) const;
    void setMessage(const QString& message);
    void setProseColors(const QColor& ink, const QColor& selection, const QColor& selectedText);
    void clear();
    QString selectedText() const;
    static int bubbleTextWidth(const QFont& font, const QPaintDevice* device, int columns);
    int bubbleWidthHint(int limit) const;
    bool intersectsContent(const QRect& area) const;
    void clearSelection(const QWidget* receiver = nullptr);

signals:
    void linkHovered(const QString& link);
    void linkDragRequested(const QString& link);
    void dimensionsChanged();
    void paletteRefreshCompleted();
    // Fired after each message-body rebuild, including font/emoji/image refreshes.
    // Consumers must reconnect links to the newly created QTextBrowser children.
    void contentRebuilt();

protected:
    void changeEvent(QEvent* event) override;

private:
    void clearContent();
    void applyChatFont(const QString& serializedFont);
    void addRichText(const QString& html);
    void addQuote(const QString& markdown);
    void resolveInlineImages(QTextBrowser* browser);
    void requestInlineImage(QTextBrowser* browser,
                            const QUrl& resourceUrl,
                            const QString& fileId,
                            bool thumbnailFallback = false);
    void requestExternalImage(QTextBrowser* browser, const QUrl& source);
    void publishInlineImage(QTextBrowser* browser, const QUrl& source, QImage image);
    void scheduleDimensionsChanged();

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void addRichTextFragment(const QTextDocumentFragment& fragment);
    void addMarkdownContent(const QString& message);
    void addCodeBlock(const QString& code, const QString& language);
#endif

    QVBoxLayout* contentLayout;
    WidgetPreviewRequests* previewRequests;
    bool dimensionsChangePending = false;
    bool paletteRefreshPending = false;
    QString _sourceMessage;
    bool _jumboEmojiMessage = false;
    InlineImageLoader _inlineImageLoader;
    QSet<QString> _inlineImageCandidates;
    bool _showInlineImagePreviews = true;
    QSet<QString> _inlineAttachmentFileIds;
    QPointer<AttachmentService> _externalImageService;
    bool _hasExternalImages = false;
    EmojiRegistry* _emojiRegistry = nullptr;
    QMetaObject::Connection _emojiAddedConnection;
};

} // namespace Mattermost
