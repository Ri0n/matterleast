#include "MessageContentWidget.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <QAbstractButton>
#include <QAbstractTextDocumentLayout>
#include <QLinearGradient>
#include <QApplication>
#include <QAction>
#include <QClipboard>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMenu>
#include <QTextLayout>
#include <QTextFrame>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QCoreApplication>
#include <QEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QToolButton>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QHash>
#include <QMetaObject>
#include <QMouseEvent>
#include <QRegion>
#include <map>
#include "qite.h"
#include "qiteanimation.h"
#include <QPainter>
#include <QPolygonF>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#include <QResizeEvent>
#include <QRunnable>
#include <QScrollBar>
#include <QSet>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTextOption>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QVector>

#include "MessageFormatter.h"
#include "backend/AttachmentService.h"
#include "backend/ExternalImagePolicy.h"
#include "graphics/ExternalImageDecode.h"
#include "chat-area/QuotedPostPreview.h"
#include "chat-area/QuotedReplyFormat.h"
#include <QCursor>
#include "backend/PlainTextAttachment.h"
#include "Settings.h"
#include "backend/emoji/EmojiMessagePolicy.h"
#include "backend/emoji/EmojiRegistry.h"
#include "options/MLOptions.h"
#include "ui/IconUtils.h"
#include "ui/WidgetPreviewRequests.h"
#include "ui/EmojiPresentation.h"

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
#include "qsourcehighliter.h"
#endif

namespace Mattermost {
namespace {

bool isDraggableMessageLink(const QString& link)
{
    if (link.isEmpty()) {
        return false;
    }

    const QUrl url(link);
    const QString scheme = url.scheme().toLower();
    return url.isValid() && !scheme.isEmpty()
        && scheme != QStringLiteral("mattermost-user")
        && scheme != QStringLiteral("mattermost-group")
        && scheme != QStringLiteral("mattermost-channel");
}


class InlineImageDecodeTask final : public QRunnable
{
public:
    using Callback = std::function<void(QImage)>;

    InlineImageDecodeTask(QByteArray data, Callback callback, bool external)
        : data(std::move(data))
        , callback(std::move(callback))
        , external(external)
    {
        setAutoDelete(true);
    }

    void run() override
    {
        QImage image = external ? ExternalImageDecode::raster(data, 4096) : QImage::fromData(data);
        QObject* dispatcher = QCoreApplication::instance();
        if (!dispatcher) {
            return;
        }

        QMetaObject::invokeMethod(
            dispatcher,
            [callback = std::move(callback), image = std::move(image)]() mutable {
                if (callback) {
                    callback(std::move(image));
                }
            },
            Qt::QueuedConnection);
    }

private:
    QByteArray data;
    Callback callback;
    bool external;
};

void decodeInlineImageAsync(const QByteArray& data,
                            InlineImageDecodeTask::Callback callback, bool external = false)
{
    QThreadPool::globalInstance()->start(
        new InlineImageDecodeTask(data, std::move(callback), external));
}

QImage fittedInlineImage(QImage image, const QTextBrowser& browser)
{
    if (image.isNull()) {
        return image;
    }

    int maxWidth = std::max(
        1,
        MLOptions::instance()
            ->optionObject<int>(
                DOWNLOAD_IMAGE_MAX_WIDTH, DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT)
            ->value().toInt());
    const int maxHeight = std::max(
        1,
        MLOptions::instance()
            ->optionObject<int>(
                DOWNLOAD_IMAGE_MAX_HEIGHT, DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT)
            ->value().toInt());

    const int viewportWidth = browser.viewport()->width();
    if (viewportWidth > 0) {
        maxWidth = std::min(maxWidth, viewportWidth);
    }

    if (image.width() > maxWidth || image.height() > maxHeight) {
        image = image.scaled(
            QSize(maxWidth, maxHeight),
            Qt::KeepAspectRatio,
            Qt::SmoothTransformation);
    }
    return image;
}

class AnimatedEmojiFrame final : public QWidget
{
public:
    explicit AnimatedEmojiFrame(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("animatedEmojiFrame"));
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void setFrame(const QPixmap& frame)
    {
        frame_ = frame;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.drawPixmap(rect(), frame_, frame_.rect());
    }

private:
    QPixmap frame_;
};

// QITE supplies the fixed-size inline object and its paint rectangle.
class AnimatedEmojiController final : public InteractiveTextElementController
{
public:
    explicit AnimatedEmojiController(InteractiveText* interactive)
        : InteractiveTextElementController(interactive, interactive)
    {
        auto* editor = itc->textEdit();
        editor->installEventFilter(this);
        editor->viewport()->installEventFilter(this);
        editor->viewport()->setMouseTracking(true);
        connect(MLOptions::instance()->optionObject<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT),
                &MLOptionObject::changed, this, [this, editor] {
            releaseSubscriptions();
            editor->viewport()->update();
        });
        // Let the next document paint resolve the exact inline position after
        // reflow. In particular, elementRect() computes baseline alignment.
        connect(itc, &InteractiveText::viewportChanged, this, &AnimatedEmojiController::removeFrameWidgets);
        connect(editor->document()->documentLayout(), &QAbstractTextDocumentLayout::update,
                this, &AnimatedEmojiController::removeFrameWidgets);
        connect(editor, &QTextEdit::selectionChanged, this, [this, editor] {
            if (editor->textCursor().hasSelection())
                removeFrameWidgets();
        });
    }

    ~AnimatedEmojiController() override { clear(); }

    void clear()
    {
        releaseSubscriptions();
        entries_.clear();
    }

    void registerMeasurement(QTextDocument& measurement)
    {
        measurement.documentLayout()->registerHandler(objectType, this);
    }

    void replaceImages(QTextDocument& document, const EmojiRegistry* registry)
    {
        clear();
        if (!registry)
            return;

        struct Replacement {
            int position;
            int length;
            QTextImageFormat image;
            QByteArray format;
        };
        QVector<Replacement> replacements;
        for (auto block = document.begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto fragment = it.fragment();
                if (!fragment.isValid() || !fragment.charFormat().isImageFormat())
                    continue;
                const auto image = fragment.charFormat().toImageFormat();
                if (!image.hasProperty(MessageFormatter::RegistryEmojiSourceProperty)
                    || !registry->isCustomEmojiPath(image.name()))
                    continue;
                const auto format = EmojiRaster::animationFormat(image.name());
                if (!format.isEmpty())
                    replacements.push_back({fragment.position(), fragment.length(), image, format});
            }
        }

        QHash<QString, QImage> fallbacks;
        for (const auto& replacement : replacements) {
            const QString source = EmojiRaster::sourcePath(replacement.image.name());
            const QSize size(qRound(replacement.image.width()), qRound(replacement.image.height()));
            if (size.isEmpty())
                continue;
            const QString key = source + QLatin1Char('\n') + QString::number(size.width())
                + QLatin1Char('x') + QString::number(size.height());
            auto first = fallbacks.value(key);
            if (first.isNull()) {
                QImageReader reader(source, replacement.format);
                const QImage decoded = reader.read();
                if (decoded.isNull())
                    continue;
                first = decoded.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                fallbacks.insert(key, first);
            }
            // A fragment can hold several adjacent equal image objects.
            // Share the fallback pixels within this document too.
            for (int i = 0; i < replacement.length; ++i) {
                const auto id = itc->nextId();
                Entry entry;
                entry.source = source;
                entry.format = replacement.format;
                entry.size = size;
                entry.first = first;
                entries_.emplace(id, std::move(entry));

                QTextCharFormat format(replacement.image);
                format.setObjectType(objectType);
                format.setProperty(InteractiveTextFormat::Id, id);
                QTextCursor cursor(&document);
                cursor.setPosition(replacement.position + i);
                cursor.setPosition(replacement.position + i + 1, QTextCursor::KeepAnchor);
                cursor.setCharFormat(format);
            }
        }
    }

    bool empty() const { return entries_.empty(); }

    QSizeF intrinsicSize(QTextDocument*, int, const QTextFormat& format) override
    {
        return QSizeF(format.doubleProperty(QTextFormat::ImageWidth),
                      format.doubleProperty(QTextFormat::ImageHeight));
    }

    void drawITE(QPainter* painter, const QRectF& rect, int, const QTextFormat& format) override
    {
        const auto id = InteractiveTextFormat::id(format);
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return;
        auto& entry = found->second;
        const QPixmap frame = scheduler_ && entry.subscription
            ? scheduler_->pixmap(entry.subscription) : QPixmap();
        if (frame.isNull())
            painter->drawImage(rect, entry.first);
        else
            painter->drawPixmap(rect, frame, QRectF(frame.rect()));

        auto* editor = itc ? itc->textEdit() : nullptr;
        if (!editor || painter->device() != editor->viewport())
            return;
        entry.documentRect = rect;
        if (frame.isNull())
            entry.subscription = 0;
        if (entry.syncQueued || entry.unavailable)
            return;
        if (entry.subscription
            && (entry.frameWidget || entry.hasTransparentFrames || editor->textCursor().hasSelection()))
            return;
        if (!visible(entry))
            return;
        entry.syncQueued = true;
        QTimer::singleShot(0, this, [this, id] { syncFrame(id); });
    }

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Hide)
            releaseSubscriptions();
        if ((event->type() == QEvent::MouseMove || event->type() == QEvent::Leave)
            && MLOptions::instance()->value<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT) == 0) {
            for (auto& item : entries_) {
                if (!visible(item.second))
                    release(item.second);
            }
            itc->textEdit()->viewport()->update();
        }
        return InteractiveTextElementController::eventFilter(object, event);
    }

    void hideEvent(QTextCursor& selected) override
    {
        const auto found = entries_.find(InteractiveTextFormat::id(selected.charFormat()));
        if (found != entries_.end())
            release(found->second);
    }

private:
    struct Entry {
        QString source;
        QByteArray format;
        QSize size;
        QImage first;
        QRectF documentRect;
        QPointer<AnimatedEmojiFrame> frameWidget;
        ITEAnimationScheduler::Subscription subscription = 0;
        bool syncQueued = false;
        bool unavailable = false;
        bool hasTransparentFrames = false;
    };

    void removeFrameWidgets()
    {
        for (auto& item : entries_)
            delete item.second.frameWidget.data();
    }

    void release(Entry& entry)
    {
        delete entry.frameWidget.data();
        if (scheduler_ && entry.subscription)
            scheduler_->unsubscribe(entry.subscription);
        entry.subscription = 0;
    }

    void releaseSubscriptions()
    {
        for (auto& item : entries_)
            release(item.second);
    }

    QRectF frameRect(const Entry& entry) const
    {
        const auto* editor = itc ? itc->textEdit() : nullptr;
        if (!editor)
            return {};
        return entry.documentRect.translated(-editor->horizontalScrollBar()->value(),
                                             -editor->verticalScrollBar()->value());
    }

    bool visible(const Entry& entry) const
    {
        const auto* editor = itc ? itc->textEdit() : nullptr;
        if (!editor)
            return false;
        if (MLOptions::instance()->value<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT) == 0
            && !frameRect(entry).contains(editor->viewport()->mapFromGlobal(QCursor::pos())))
            return false;
        // The viewport's visible region excludes its opaque children.
        if (entry.frameWidget)
            return !entry.frameWidget->visibleRegion().isEmpty();
        return editor->viewport()->isVisible()
            && editor->viewport()->visibleRegion().intersects(frameRect(entry).toAlignedRect());
    }

    void frameChanged(Entry& entry)
    {
        if (entry.frameWidget) {
            const QPixmap frame = scheduler_->pixmap(entry.subscription);
            if (!frame.hasAlphaChannel()) {
                entry.frameWidget->setFrame(frame);
                return;
            }
            // An opaque widget cannot restore the pixels behind a transparent
            // frame. Keep mixed-opacity sources in the document after this.
            entry.hasTransparentFrames = true;
            delete entry.frameWidget.data();
        }
        itc->textEdit()->viewport()->update(frameRect(entry).toAlignedRect());
    }

    void subscribe(InteractiveTextFormat::ElementId id, Entry& entry)
    {
        scheduler_ = &ITEAnimationScheduler::instance();
        entry.subscription = scheduler_->subscribe(entry.source, entry.format, entry.size,
            this,
            [this, id] {
                const auto found = entries_.find(id);
                if (found != entries_.end() && itc)
                    frameChanged(found->second);
            },
            [this, id] {
                const auto found = entries_.find(id);
                if (found == entries_.end())
                    return false;
                if (visible(found->second))
                    return true;
                delete found->second.frameWidget.data();
                found->second.subscription = 0;
                return false;
            });
        entry.unavailable = !entry.subscription;
    }

    void syncFrame(InteractiveTextFormat::ElementId id)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return;
        auto& entry = found->second;
        entry.syncQueued = false;
        if (!visible(entry))
            return;
        if (!entry.subscription)
            subscribe(id, entry);
        if (!entry.subscription)
            return;

        auto* editor = itc->textEdit();
        const QPixmap frame = scheduler_->pixmap(entry.subscription);
        entry.hasTransparentFrames |= frame.hasAlphaChannel();
        if (!entry.hasTransparentFrames && !editor->textCursor().hasSelection()) {
            // Like the video player, an opaque child can dirty its own pixels
            // without repainting the text browser or its ancestors.
            if (!entry.frameWidget)
                entry.frameWidget = new AnimatedEmojiFrame(editor->viewport());
            entry.frameWidget->setGeometry(frameRect(entry).toRect());
            entry.frameWidget->setFrame(frame);
            entry.frameWidget->show();
        } else {
            editor->viewport()->update(frameRect(entry).toAlignedRect());
        }
    }

    QPointer<ITEAnimationScheduler> scheduler_;
    std::map<InteractiveTextFormat::ElementId, Entry> entries_;
};

class WrappedRichText final : public QTextBrowser
{
public:
    explicit WrappedRichText(std::function<void()> heightChanged,
                             EmojiRegistry* emojiRegistry,
                             QWidget* parent = nullptr)
        : QTextBrowser(parent)
        , heightChanged(std::move(heightChanged))
        , _emojiRegistry(emojiRegistry)
    {
        setObjectName(QStringLiteral("messageRichText"));
        setReadOnly(true);
        setOpenExternalLinks(true);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMinimumWidth(0);
        setContentsMargins(0, 0, 0, 0);
        setLineWrapMode(QTextEdit::WidgetWidth);
        setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::TextSelectableByMouse);
        // Keep the viewport transparent without wrapping the QTextBrowser in
        // QStyleSheetStyle. A per-widget style sheet resolves palette roles at
        // construction time and prevents live application palette propagation.
        viewport()->setAutoFillBackground(false);
        document()->setDocumentMargin(0);
        applyWrapMode();
        // A hidden scrollbar still scrolls when Qt ensures cursor visibility
        // or relayouts a document. The timeline owns vertical scrolling.
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
            if (value != 0)
                verticalScrollBar()->setValue(0);
        });
        connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
                this, [this](const QSizeF&) { scheduleHeightUpdate(); });
        connect(document(), &QTextDocument::contentsChanged, this, [this] {
            naturalWidth_ = -1;
            scheduleHeightUpdate();
        });
    }

    void setLinkDragHandler(std::function<void(const QString&)> handler)
    {
        linkDragHandler = std::move(handler);
    }

    void setContentHtml(const QString& html, bool jumboEmoji = false)
    {
        document()->setDefaultFont(font());
        setHtml(html);
        finishContent(jumboEmoji);
    }

    void setImageResource(const QUrl& resourceUrl, const QImage& image)
    {
        if (image.isNull()) {
            return;
        }

        QTextDocument* target = document();
        naturalWidth_ = -1;
        target->addResource(QTextDocument::ImageResource, resourceUrl, image);
        target->markContentsDirty(0, target->characterCount());
        viewport()->update();
        scheduleHeightUpdate();
    }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void setContentFragment(const QTextDocumentFragment& fragment,
                            bool jumboEmoji = false)
    {
        QTextDocument* target = document();
        target->clear();
        target->setDefaultFont(font());
        target->setDocumentMargin(0);

        QTextCursor cursor(target);
        cursor.movePosition(QTextCursor::Start);
        cursor.insertFragment(fragment);
        finishContent(jumboEmoji);
    }

    void setContentMarkdown(const QString& markdown, bool jumboEmoji = false)
    {
        QTextDocument* target = document();
        target->setDefaultFont(font());
        MessageFormatter::buildMarkdownDocument(
            *target, markdown, _emojiRegistry, palette().color(QPalette::Text));
        finishContent(jumboEmoji);
    }
#endif

    int bubbleWidthHint(int limit)
    {
        // Measure on a short-lived copy only when content or the reading
        // width/device changes. The displayed document and selection never
        // experience an artificial resize or scroll during measurement.
        const int dpiX = viewport()->logicalDpiX();
        const int dpiY = viewport()->logicalDpiY();
        if (naturalWidth_ < 0 || measuredLimit_ != limit
            || measuredDpiX_ != dpiX || measuredDpiY_ != dpiY) {
            std::unique_ptr<QTextDocument> measurement(document()->clone());
            measurement->documentLayout()->setPaintDevice(viewport());
            if (animatedEmoji_)
                animatedEmoji_->registerMeasurement(*measurement);
            measurement->setTextWidth(limit);
            // Force the complete layout before querying the ideal width.
            measurement->documentLayout()->documentSize();
            naturalWidth_ = std::min(limit, static_cast<int>(std::ceil(measurement->idealWidth())));
            measuredLimit_ = limit;
            measuredDpiX_ = dpiX;
            measuredDpiY_ = dpiY;
        }
        return naturalWidth_;
    }

    QSize sizeHint() const override
    {
        return QSize(0, height());
    }

    QSize minimumSizeHint() const override
    {
        return QSize(0, std::max(1, fontMetrics().height()));
    }

protected:
    void wheelEvent(QWheelEvent* event) override
    {
        verticalScrollBar()->setValue(0);
        event->ignore();
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        dragLink.clear();
        dragConsumed = false;
        if (event && event->button() == Qt::LeftButton) {
            const QString candidate = anchorAt(event->pos());
            if (isDraggableMessageLink(candidate)) {
                dragLink = candidate;
                dragStartPosition = event->pos();
            }
        }
        QTextBrowser::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!dragLink.isEmpty() && event
            && (event->buttons() & Qt::LeftButton)
            && (event->pos() - dragStartPosition).manhattanLength()
                >= QApplication::startDragDistance()) {
            const QString link = std::exchange(dragLink, QString());
            dragConsumed = true;
            if (linkDragHandler) {
                linkDragHandler(link);
            }
            event->accept();
            return;
        }
        QTextBrowser::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        dragLink.clear();
        if (dragConsumed && event && event->button() == Qt::LeftButton) {
            dragConsumed = false;
            event->accept();
            return;
        }
        dragConsumed = false;
        const bool plainClick = event && event->button() == Qt::LeftButton
            && anchorAt(event->pos()).isEmpty();
        QTextBrowser::mouseReleaseEvent(event);
        // QTextBrowser accepts even a plain click to place its text cursor.
        // Let only an unselected, non-link release reach the parent post.
        if (plainClick && !textCursor().hasSelection()) {
            event->ignore();
        }
    }

    void resizeEvent(QResizeEvent* event) override
    {
        QTextBrowser::resizeEvent(event);
        // Width changes are the authoritative input for wrapped document
        // height. Resolve them synchronously so the parent PostWidget cannot be
        // measured once with QTextBrowser's transient default height and again
        // on the next event-loop turn.
        updateDocumentHeight();
    }

private:
    void finishContent(bool jumboEmoji)
    {
        naturalWidth_ = -1;
        document()->setDefaultFont(font());
        document()->setDocumentMargin(0);
        const auto mode = jumboEmoji ? EmojiPresentation::Mode::Jumbo : EmojiPresentation::Mode::Inline;
        EmojiPresentation::applyUnicode(*document(), mode);
        EmojiPresentation::apply(*document(), mode, _emojiRegistry);
        if (_emojiRegistry) {
            // Only allocate QITE for a document that actually has an
            // animated registry image.
            bool hasAnimation = false;
            for (auto block = document()->begin(); block.isValid() && !hasAnimation; block = block.next()) {
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto fragment = it.fragment();
                    if (fragment.isValid() && fragment.charFormat().isImageFormat()
                        && fragment.charFormat().hasProperty(MessageFormatter::RegistryEmojiSourceProperty)
                        && _emojiRegistry->isCustomEmojiPath(fragment.charFormat().toImageFormat().name())
                        && !EmojiRaster::animationFormat(fragment.charFormat().toImageFormat().name()).isEmpty()) {
                        hasAnimation = true;
                        break;
                    }
                }
            }
            if (hasAnimation && !animatedEmoji_)
                animatedEmoji_ = new AnimatedEmojiController(new InteractiveText(this));
            if (animatedEmoji_)
                animatedEmoji_->replaceImages(*document(), _emojiRegistry);
        }
        applyWrapMode();
        scheduleHeightUpdate();
    }

    void applyWrapMode()
    {
        QTextOption option = document()->defaultTextOption();
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document()->setDefaultTextOption(option);
    }

    void scheduleHeightUpdate()
    {
        if (heightUpdatePending_)
            return;
        heightUpdatePending_ = true;
        QTimer::singleShot(0, this, [this] {
            heightUpdatePending_ = false;
            updateDocumentHeight();
        });
    }

    void updateDocumentHeight()
    {
        if (updatingHeight || viewport()->width() <= 0) {
            return;
        }

        updatingHeight = true;
        if (document()->textWidth() != viewport()->width())
            document()->setTextWidth(viewport()->width());
        const int documentHeight =
            static_cast<int>(std::ceil(document()->size().height()));
        int wantedHeight = std::max(
            fontMetrics().height(), documentHeight + 2 * frameWidth());
        if (height() != wantedHeight) {
            setFixedHeight(wantedHeight);
            if (heightChanged) {
                heightChanged();
            }
        }
        verticalScrollBar()->setValue(0);
        updatingHeight = false;
    }

    std::function<void()> heightChanged;
    std::function<void(const QString&)> linkDragHandler;
    QString dragLink;
    QPoint dragStartPosition;
    bool dragConsumed = false;
    bool updatingHeight = false;
    bool heightUpdatePending_ = false;
    int naturalWidth_ = -1;
    int measuredLimit_ = -1;
    int measuredDpiX_ = -1;
    int measuredDpiY_ = -1;
    EmojiRegistry* _emojiRegistry = nullptr;
    AnimatedEmojiController* animatedEmoji_ = nullptr;
};

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)

using SourceLanguage = QSourceHighlite::QSourceHighliter::Language;

std::optional<SourceLanguage> sourceLanguageForName(QString language)
{
    language = language.trimmed().toLower();
    const int whitespace = [&language] {
        const int space = language.indexOf(QLatin1Char(' '));
        const int tab = language.indexOf(QLatin1Char('\t'));
        if (space < 0) {
            return tab;
        }
        if (tab < 0) {
            return space;
        }
        return std::min(space, tab);
    }();
    if (whitespace >= 0) {
        language.truncate(whitespace);
    }

    if (language == QLatin1String("cpp") || language == QLatin1String("c++")
        || language == QLatin1String("cxx") || language == QLatin1String("cc")) {
        return SourceLanguage::CodeCpp;
    }
    if (language == QLatin1String("c")) {
        return SourceLanguage::CodeC;
    }
    if (language == QLatin1String("js") || language == QLatin1String("javascript")) {
        return SourceLanguage::CodeJs;
    }
    if (language == QLatin1String("bash") || language == QLatin1String("sh")
        || language == QLatin1String("shell")) {
        return SourceLanguage::CodeBash;
    }
    if (language == QLatin1String("php")) {
        return SourceLanguage::CodePHP;
    }
    if (language == QLatin1String("qml")) {
        return SourceLanguage::CodeQML;
    }
    if (language == QLatin1String("py") || language == QLatin1String("python")) {
        return SourceLanguage::CodePython;
    }
    if (language == QLatin1String("rs") || language == QLatin1String("rust")) {
        return SourceLanguage::CodeRust;
    }
    if (language == QLatin1String("java")) {
        return SourceLanguage::CodeJava;
    }
    if (language == QLatin1String("cs") || language == QLatin1String("c#")
        || language == QLatin1String("csharp")) {
        return SourceLanguage::CodeCSharp;
    }
    if (language == QLatin1String("go")) {
        return SourceLanguage::CodeGo;
    }
    if (language == QLatin1String("v")) {
        return SourceLanguage::CodeV;
    }
    if (language == QLatin1String("sql")) {
        return SourceLanguage::CodeSQL;
    }
    if (language == QLatin1String("json")) {
        return SourceLanguage::CodeJSON;
    }
    if (language == QLatin1String("xml") || language == QLatin1String("html")) {
        return SourceLanguage::CodeXML;
    }
    if (language == QLatin1String("css")) {
        return SourceLanguage::CodeCSS;
    }
    if (language == QLatin1String("ts") || language == QLatin1String("typescript")) {
        return SourceLanguage::CodeTypeScript;
    }
    if (language == QLatin1String("yaml") || language == QLatin1String("yml")) {
        return SourceLanguage::CodeYAML;
    }
    if (language == QLatin1String("ini")) {
        return SourceLanguage::CodeINI;
    }
    if (language == QLatin1String("vex")) {
        return SourceLanguage::CodeVex;
    }
    if (language == QLatin1String("cmake")) {
        return SourceLanguage::CodeCMake;
    }
    if (language == QLatin1String("make") || language == QLatin1String("makefile")) {
        return SourceLanguage::CodeMake;
    }
    if (language == QLatin1String("asm") || language == QLatin1String("assembly")) {
        return SourceLanguage::CodeAsm;
    }
    if (language == QLatin1String("lua")) {
        return SourceLanguage::CodeLua;
    }
    if (language == QLatin1String("rhai")) {
        return SourceLanguage::CodeRhai;
    }

    return std::nullopt;
}

// Painted above the last visible lines, without changing the document,
// viewport margins or layout. The actual horizontal scrollbar stays outside.
class CodeContinuationButton final : public QAbstractButton
{
public:
    explicit CodeContinuationButton(QWidget* parent) : QAbstractButton(parent)
    {
        setObjectName(QStringLiteral("codeBlockContinuation"));
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

    void setHiddenLines(int count, bool wrapped)
    {
        const QString description = wrapped
            ? (count == 1 ? MessageContentWidget::tr("1 more source line")
                          : MessageContentWidget::tr("%n more source lines", nullptr, count))
            : (count == 1 ? MessageContentWidget::tr("1 more line")
                          : MessageContentWidget::tr("%n more lines", nullptr, count));
        if (text() != description) {
            setText(description);
            setToolTip(description);
            setAccessibleName(description);
            update();
        }
    }

protected:
    bool event(QEvent* event) override
    {
        const bool result = QAbstractButton::event(event);
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
            update();
        return result;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor surface = palette().color(QPalette::Base);
        QColor transparent = surface;
        transparent.setAlpha(0);
        QLinearGradient fade(0, 0, 0, height());
        fade.setColorAt(0, transparent);
        fade.setColorAt(1, surface);
        painter.fillRect(rect(), fade);

        const QColor ink = palette().color(QPalette::Text);
        const int buttonHeight = std::min(height(), std::max(20, fontMetrics().height() + 6));
        const QRect band(0, height() - buttonHeight, width(), buttonHeight);
        QPointF arrow = band.center();
        if (underMouse() || isDown()) {
            const int maxTextWidth = std::max(0, width() - 40);
            const QString label = fontMetrics().elidedText(text(), Qt::ElideRight, maxTextWidth);
            if (!label.isEmpty() && maxTextWidth > fontMetrics().horizontalAdvance(QStringLiteral("…"))) {
                const int textWidth = fontMetrics().horizontalAdvance(label);
                QRect pill(0, band.top(), textWidth + 30, band.height());
                pill.moveCenter(band.center());
                painter.setPen(Qt::NoPen);
                painter.setBrush(isDown() ? surface.lighter(180) : surface.lighter(145));
                painter.drawRoundedRect(pill, 5, 5);
                painter.setPen(ink);
                painter.drawText(pill.adjusted(7, 0, -20, 0),
                                 Qt::AlignVCenter | Qt::AlignLeft, label);
                arrow.setX(pill.right() - 10);
            }
        }
        painter.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF() << arrow + QPointF(-4, -2)
            << arrow + QPointF(0, 2) << arrow + QPointF(4, -2));
    }
};

class CodeBlockEdit final : public QPlainTextEdit
{
public:
    CodeBlockEdit(const QString& code,
                  const QString& language,
                  const QFont& chatFont,
                  std::function<void()> heightChanged,
                  QWidget* parent = nullptr, bool standalone = false)
        : QPlainTextEdit(parent)
        , heightChanged(std::move(heightChanged))
        , standalone_(standalone)
        , originalCode_(code)
        , language_(language)
    {
        setObjectName(QStringLiteral("messageCodeBlock"));
        setProperty("codeLanguage", language);
        setReadOnly(true);
        setUndoRedoEnabled(false);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        setLineWrapMode(QPlainTextEdit::NoWrap);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(standalone_ ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        setSizePolicy(QSizePolicy::Ignored, standalone_ ? QSizePolicy::Expanding : QSizePolicy::Fixed);
        if (!standalone_) {
            connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this, &CodeBlockEdit::scheduleHeightUpdate);
            connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
                if (value != 0)
                    verticalScrollBar()->setValue(0);
            });
        }
        setMinimumWidth(0);
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        QFont codeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        const QString selectedFamily = MLOptions::instance()
            ->optionObject<QString>(CODE_FONT_FAMILY, QString())
            ->value().toString();
        if (!selectedFamily.isEmpty()) {
            codeFont.setFamily(selectedFamily);
        }
        codeFont.setStyleHint(QFont::TypeWriter);
        codeFont.setFixedPitch(true);
        // An editor can have a platform/class-specific application font.
        // Take the size directly from the chat, not the editor's inherited
        // font. Preserve pixel-sized fonts without a DPI-dependent conversion.
        if (chatFont.pixelSize() > 0)
            codeFont.setPixelSize(chatFont.pixelSize());
        else if (chatFont.pointSizeF() > 0.0)
            codeFont.setPointSizeF(chatFont.pointSizeF());
        setFont(codeFont);
        document()->setDefaultFont(codeFont);
        document()->setDocumentMargin(6);

        QPalette codePalette = palette();
        codePalette.setColor(QPalette::Base, QColor(39, 40, 34));
        codePalette.setColor(QPalette::Text, QColor(227, 226, 214));
        setPalette(codePalette);

        setPlainText(code);

        applyHighlighting();
        createTools();
        scheduleHeightUpdate();
    }

    static constexpr int previewLines = 12;

    void setExpanded(bool expanded)
    {
        expanded_ = expanded;
        updateExpandIcon();
        updateDocumentHeight();
    }

    QSize sizeHint() const override
    {
        return standalone_ ? QPlainTextEdit::sizeHint() : QSize(0, height());
    }

    QSize minimumSizeHint() const override
    {
        return standalone_ ? QPlainTextEdit::minimumSizeHint()
                           : QSize(0, std::max(1, fontMetrics().height()));
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == tools_) {
            if (event->type() == QEvent::Enter) {
                setToolsHovered(true);
            } else if (event->type() == QEvent::Leave) {
                if (!menuOpen_)
                    setToolsHovered(false);
            }
        } else if (watched == viewport() && event->type() == QEvent::Resize) {
            positionTools();
        }
        return QPlainTextEdit::eventFilter(watched, event);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        if (standalone_ || event->angleDelta().x() || event->pixelDelta().x()
            || (event->modifiers() & Qt::ShiftModifier)) {
            QPlainTextEdit::wheelEvent(event);
            return;
        }
        event->ignore();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        QPlainTextEdit::mouseReleaseEvent(event);
        if (event && event->button() == Qt::LeftButton && !textCursor().hasSelection()) {
            event->ignore();
        }
    }

    void resizeEvent(QResizeEvent* event) override
    {
        QPlainTextEdit::resizeEvent(event);
        positionTools();
        scheduleHeightUpdate();
    }

private:
    static QColor toolInk(bool dim = false)
    {
        QColor ink(237, 239, 230);
        if (dim)
            ink.setAlpha(135);
        return ink;
    }

    static QIcon expandIcon(bool expanded)
    {
        QIcon icon;
        for (int size : {16, 24, 32}) {
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.scale(size / 16.0, size / 16.0);
            painter.setPen(QPen(toolInk(), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const qreal first = expanded ? 7.0 : 4.0;
            const qreal second = expanded ? 9.0 : 12.0;
            const qreal direction = expanded ? -1.0 : 1.0;
            painter.drawPolyline(QPolygonF() << QPointF(4, first + direction * 3)
                << QPointF(8, first - direction) << QPointF(12, first + direction * 3));
            painter.drawPolyline(QPolygonF() << QPointF(4, second - direction * 3)
                << QPointF(8, second + direction) << QPointF(12, second - direction * 3));
            painter.end();
            icon.addPixmap(pixmap);
        }
        return icon;
    }

    QToolButton* addTool(const QString& name, const QString& tooltip, const QString& resource = {})
    {
        auto* button = new QToolButton(tools_);
        button->setObjectName(name);
        button->setToolTip(tooltip);
        button->setAccessibleName(tooltip);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoRaise(true);
        button->setFixedSize(24, 24);
        button->setIconSize(QSize(16, 16));
        if (!resource.isEmpty())
            button->setIcon(IconUtils::tintedSymbolicIcon(resource, toolInk()));
        toolsLayout_->addWidget(button);
        return button;
    }

    void createTools()
    {
        // The overlay is a child of the editor, never a layout item or a
        // viewport margin. It cannot change a post's measured dimensions.
        tools_ = new QWidget(this);
        tools_->setObjectName(QStringLiteral("codeBlockActions"));
        tools_->setAttribute(Qt::WA_StyledBackground);
        tools_->setStyleSheet(QStringLiteral(
            "QWidget#codeBlockActions { background: rgba(39,40,34,220); border-radius: 5px; }"
            "QToolButton { border: none; border-radius: 4px; background: transparent; padding: 0px; }"
            "QToolButton:hover { background: #575b50; }"
            "QToolButton:pressed, QToolButton:checked { background: #6b7062; }"
            "QToolButton::menu-indicator { image: none; }"));
        toolsLayout_ = new QHBoxLayout(tools_);
        toolsLayout_->setContentsMargins(2, 2, 2, 2);
        toolsLayout_->setSpacing(1);
        if (!standalone_) {
            expandButton_ = addTool(QStringLiteral("codeBlockExpand"), MessageContentWidget::tr("Show more"));
            expandButton_->setCheckable(true);
            connect(expandButton_, &QToolButton::toggled, this, &CodeBlockEdit::setExpanded);
            continuation_ = new CodeContinuationButton(this);
            continuation_->setPalette(palette());
            QFont labelFont = QApplication::font();
            if (font().pointSizeF() > 0)
                labelFont.setPointSizeF(font().pointSizeF());
            else if (font().pixelSize() > 0)
                labelFont.setPixelSize(font().pixelSize());
            continuation_->setFont(labelFont);
            connect(continuation_, &QAbstractButton::clicked, this, [this] {
                expandButton_->setChecked(true);
            });
            updateExpandIcon();
            openButton_ = addTool(QStringLiteral("codeBlockOpen"), MessageContentWidget::tr("Open in window"),
                                  QStringLiteral(":/icons/open-in-new-tab"));
            connect(openButton_, &QToolButton::clicked, this, &CodeBlockEdit::openInWindow);
        }
        optionsButton_ = addTool(QStringLiteral("codeBlockOptions"), MessageContentWidget::tr("Code options"),
                                 QStringLiteral(":/icons/more-horizontal"));
        auto* menu = new QMenu(optionsButton_);
        // Keep the menu nonempty before its first lazy population.
        menu->addAction(MessageContentWidget::tr("Code options"))->setEnabled(false);
        optionsButton_->setMenu(menu);
        optionsButton_->setPopupMode(QToolButton::InstantPopup);
        connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            menuOpen_ = true;
            populateOptions(*menu);
        });
        connect(menu, &QMenu::aboutToHide, this, [this] {
            menuOpen_ = false;
            QTimer::singleShot(0, this, [this] { setToolsHovered(tools_->underMouse()); });
        });
        copyButton_ = addTool(QStringLiteral("codeBlockCopy"), MessageContentWidget::tr("Copy code"));
        connect(copyButton_, &QToolButton::clicked, this, [this] {
            QApplication::clipboard()->setText(toPlainText());
        });
        tools_->installEventFilter(this);
        viewport()->installEventFilter(this);
        setToolsHovered(false);
        tools_->show();
        positionTools();
    }

    void updateExpandIcon()
    {
        if (!expandButton_)
            return;
        expandButton_->setIcon(expandIcon(expanded_));
        const QString tooltip = expanded_ ? MessageContentWidget::tr("Show less") : MessageContentWidget::tr("Show more");
        expandButton_->setToolTip(tooltip);
        expandButton_->setAccessibleName(tooltip);
    }

    void setToolsHovered(bool hovered)
    {
        if (!tools_)
            return;
        toolsHovered_ = hovered;
        static const QIcon normalCopy = IconUtils::tintedSymbolicIcon(
            QStringLiteral(":/icons/copy"), toolInk());
        static const QIcon dimCopy = IconUtils::tintedSymbolicIcon(
            QStringLiteral(":/icons/copy"), toolInk(true));
        copyButton_->setIcon(hovered ? normalCopy : dimCopy);
        positionTools();
    }

    void positionTools()
    {
        if (!tools_ || !copyButton_)
            return;
        const QRect area = viewport()->geometry();
        if (continuation_) {
            const bool clipped = canExpand_ && !expanded_;
            if (clipped) {
                const int fadeHeight = std::min(area.height(), 2 * fontMetrics().lineSpacing());
                continuation_->setGeometry(area.left(), area.bottom() + 1 - fadeHeight,
                                           area.width(), fadeHeight);
                continuation_->setHiddenLines(hiddenLines_, lineWrapMode() != QPlainTextEdit::NoWrap);
            }
            continuation_->setVisible(clipped);
            if (clipped)
                continuation_->raise();
        }
        const bool wideEnough = area.width() >= 108;
        if (expandButton_)
            expandButton_->setVisible(toolsHovered_ && wideEnough && canExpand_);
        if (openButton_)
            openButton_->setVisible(toolsHovered_ && wideEnough);
        optionsButton_->setVisible(toolsHovered_);
        toolsLayout_->activate();
        tools_->resize(toolsLayout_->sizeHint());
        tools_->move(std::max(area.left(), area.right() - tools_->width() - 2), area.top() + 2);
        tools_->raise();
    }

    void applyHighlighting()
    {
        delete highlighter_;
        highlighter_ = nullptr;
        setProperty("codeLanguage", language_);
        setProperty("sourceHighliteLanguage", QVariant());
        if (const auto sourceLanguage = sourceLanguageForName(language_)) {
            highlighter_ = new QSourceHighlite::QSourceHighliter(
                document(), QSourceHighlite::QSourceHighliter::Themes::Monokai);
            highlighter_->setCurrentLanguage(*sourceLanguage);
            highlighter_->rehighlight();
            setProperty("sourceHighliteLanguage", static_cast<int>(*sourceLanguage));
        }
    }

    QString formattedCode() const
    {
        if (originalCode_.size() > 2 * 1024 * 1024)
            return {};
        const auto syntax = sourceLanguageForName(language_);
        if (syntax == SourceLanguage::CodeJSON) {
            QJsonParseError error;
            const auto json = QJsonDocument::fromJson(originalCode_.toUtf8(), &error);
            if (error.error == QJsonParseError::NoError && !json.isNull())
                return QString::fromUtf8(json.toJson(QJsonDocument::Indented)).trimmed();
        } else if (syntax == SourceLanguage::CodeXML) {
            QXmlStreamReader reader(originalCode_);
            QString output;
            QXmlStreamWriter writer(&output);
            writer.setAutoFormatting(true);
            writer.setAutoFormattingIndent(2);
            while (!reader.atEnd()) {
                const auto token = reader.readNext();
                if (reader.hasError() || token == QXmlStreamReader::DTD)
                    return {};
                writer.writeCurrentToken(reader);
            }
            if (!reader.hasError())
                return output.trimmed();
        }
        return {};
    }

    void setFormatted(bool enabled)
    {
        const QString next = enabled ? formattedCode() : originalCode_;
        if (enabled && next.isEmpty())
            return;
        formatted_ = enabled;
        setPlainText(next);
        applyHighlighting();
        scheduleHeightUpdate();
    }

    void populateOptions(QMenu& menu)
    {
        menu.clear();
        // Narrow blocks retain all actions via the menu rather than clipping
        // buttons or imposing a minimum bubble width.
        if (!standalone_) {
            if (canExpand_)
                connect(menu.addAction(expanded_ ? MessageContentWidget::tr("Show less") : MessageContentWidget::tr("Show more")),
                        &QAction::triggered, this, [this] { expandButton_->setChecked(!expanded_); });
            connect(menu.addAction(MessageContentWidget::tr("Open in window")), &QAction::triggered, this, &CodeBlockEdit::openInWindow);
            menu.addSeparator();
        }
        auto* wrap = menu.addAction(MessageContentWidget::tr("Wrap long lines"));
        wrap->setCheckable(true);
        wrap->setChecked(lineWrapMode() != QPlainTextEdit::NoWrap);
        connect(wrap, &QAction::toggled, this, [this](bool enabled) {
            setLineWrapMode(enabled ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
            scheduleHeightUpdate();
        });
        auto* languages = menu.addMenu(MessageContentWidget::tr("Syntax highlighting"));
        const QStringList choices{QString(), QStringLiteral("cpp"), QStringLiteral("c"),
            QStringLiteral("python"), QStringLiteral("javascript"), QStringLiteral("typescript"),
            QStringLiteral("bash"), QStringLiteral("json"), QStringLiteral("xml"),
            QStringLiteral("yaml"), QStringLiteral("ini"), QStringLiteral("sql"),
            QStringLiteral("css"), QStringLiteral("qml"), QStringLiteral("rust"),
            QStringLiteral("go"), QStringLiteral("java"), QStringLiteral("csharp"),
            QStringLiteral("php"), QStringLiteral("cmake"), QStringLiteral("make"),
            QStringLiteral("lua"), QStringLiteral("asm"), QStringLiteral("rhai"),
            QStringLiteral("v"), QStringLiteral("vex")};
        for (const auto& choice : choices) {
            auto* action = languages->addAction(choice.isEmpty() ? MessageContentWidget::tr("Plain text") : choice);
            action->setCheckable(true);
            action->setChecked(sourceLanguageForName(choice) == sourceLanguageForName(language_));
            connect(action, &QAction::triggered, this, [this, choice] {
                if (formatted_)
                    setFormatted(false);
                language_ = choice;
                applyHighlighting();
                scheduleHeightUpdate();
            });
        }
        const auto syntax = sourceLanguageForName(language_);
        if (syntax == SourceLanguage::CodeJSON || syntax == SourceLanguage::CodeXML) {
            auto* format = menu.addAction(formatted_ ? MessageContentWidget::tr("Show original") : MessageContentWidget::tr("Format for reading"));
            format->setEnabled(formatted_ || !formattedCode().isEmpty());
            connect(format, &QAction::triggered, this, [this] { setFormatted(!formatted_); });
        }
    }

    void openInWindow()
    {
        auto* dialog = new QDialog(window());
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle(language_.isEmpty() ? MessageContentWidget::tr("Code") : MessageContentWidget::tr("Code — %1").arg(language_));
        auto* layout = new QVBoxLayout(dialog);
        auto* view = new CodeBlockEdit(originalCode_, language_, font(), {}, dialog, true);
        view->setLineWrapMode(lineWrapMode());
        if (formatted_)
            view->setFormatted(true);
        layout->addWidget(view, 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog->resize(800, 500);
        dialog->show();
    }

    void scheduleHeightUpdate()
    {
        if (standalone_ || heightUpdatePending_)
            return;
        heightUpdatePending_ = true;
        QTimer::singleShot(0, this, [this] {
            heightUpdatePending_ = false;
            updateDocumentHeight();
        });
    }

    void updateDocumentHeight()
    {
        if (standalone_)
            return;
        // QPlainTextDocumentLayout includes the bottom document margin in
        // its last block. Accumulate real block heights before rounding.
        qreal expandedHeight = document()->documentMargin();
        int fullLineCount = std::max(1, document()->blockCount());
        hiddenLines_ = std::max(0, fullLineCount - previewLines);
        if (expanded_ || lineWrapMode() != QPlainTextEdit::NoWrap) {
            fullLineCount = 0;
            hiddenLines_ = 0;
            for (auto block = document()->begin(); block.isValid(); block = block.next()) {
                expandedHeight += blockBoundingRect(block).height();
                const auto* textLayout = block.layout();
                fullLineCount += textLayout ? std::max(1, textLayout->lineCount()) : 1;
                if (fullLineCount > previewLines) {
                    // Count source lines that are at least partly hidden.
                    // Do not lay out the entire collapsed document just for
                    // the indicator, even with wrapping enabled.
                    if (!hiddenLines_)
                        hiddenLines_ = document()->blockCount() - block.blockNumber();
                    if (!expanded_)
                        break;
                }
            }
        }
        canExpand_ = fullLineCount > previewLines;
        positionTools();
        const int documentHeight = expanded_ ? static_cast<int>(std::ceil(expandedHeight))
            : std::min(fullLineCount, previewLines) * fontMetrics().lineSpacing()
                + static_cast<int>(std::ceil(document()->documentMargin() * 2.0));
        const int scrollBarHeight = horizontalScrollBar()->maximum() > horizontalScrollBar()->minimum()
            ? horizontalScrollBar()->sizeHint().height()
            : 0;
        const QMargins widgetMargins = contentsMargins();
        const int wantedHeight = documentHeight
            + widgetMargins.top() + widgetMargins.bottom()
            + 2 * frameWidth() + scrollBarHeight;
        if (height() != wantedHeight) {
            setFixedHeight(wantedHeight);
            if (heightChanged) {
                heightChanged();
            }
        }
    }

    std::function<void()> heightChanged;
    bool standalone_ = false;
    bool heightUpdatePending_ = false;
    bool expanded_ = false;
    bool canExpand_ = false;
    int hiddenLines_ = 0;
    bool toolsHovered_ = false;
    bool menuOpen_ = false;
    bool formatted_ = false;
    QString originalCode_;
    QString language_;
    QSourceHighlite::QSourceHighliter* highlighter_ = nullptr;
    QWidget* tools_ = nullptr;
    QHBoxLayout* toolsLayout_ = nullptr;
    QToolButton* copyButton_ = nullptr;
    QToolButton* expandButton_ = nullptr;
    CodeContinuationButton* continuation_ = nullptr;
    QToolButton* openButton_ = nullptr;
    QToolButton* optionsButton_ = nullptr;
};

bool isCodeBlock(const QTextBlock& block)
{
    const QTextBlockFormat format = block.blockFormat();
    return format.nonBreakableLines()
        || format.hasProperty(QTextFormat::BlockCodeFence)
        || format.hasProperty(QTextFormat::BlockCodeLanguage);
}

QString codeLanguage(const QTextBlock& block)
{
    return block.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage);
}

QTextDocumentFragment fragmentForRange(QTextDocument& document, int start, int end)
{
    if (end <= start) {
        return {};
    }

    QTextCursor cursor(&document);
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    return QTextDocumentFragment(cursor);
}

#endif

} // namespace

bool MessageContentWidget::openPlainTextFile(const QString& path, const QString& mime, QWidget* parent)
{
    const auto text = plainTextAttachment(path, mime);
    if (!text)
        return false;
    auto* dialog = new QDialog(parent ? parent->window() : nullptr);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("plainTextAttachmentViewer"));
    dialog->setWindowTitle(QFileInfo(path).fileName());
    auto* layout = new QVBoxLayout(dialog);
    auto* view = new CodeBlockEdit(*text, QString(), dialog->font(), {}, dialog, true);
    layout->addWidget(view, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->resize(800, 500);
    dialog->show();
    return true;
}

MessageContentWidget::MessageContentWidget(QWidget* parent)
    : QWidget(parent)
    , contentLayout(new QVBoxLayout(this))
    , previewRequests(new WidgetPreviewRequests(*this))
{
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(2);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    setMinimumWidth(0);

    auto* chatFontOption = MLOptions::instance()->optionObject<QString>(
        CHAT_FONT, font().toString());
    applyChatFont(chatFontOption->value().toString());
    connect(chatFontOption, &MLOptionObject::changed, this,
            [this](const QVariant& value) {
        applyChatFont(value.toString());
    });
    auto* previews = MLOptions::instance()->optionObject<bool>(DOWNLOAD_IMAGE_PREVIEWS,
                                                            DOWNLOAD_IMAGE_PREVIEWS_DEFAULT);
    connect(previews, &MLOptionObject::changed, this, [this] {
        if (_hasExternalImages) setMessage(_sourceMessage);
    });
    auto* codeFontOption = MLOptions::instance()->optionObject<QString>(
        CODE_FONT_FAMILY, QString());
    connect(codeFontOption, &MLOptionObject::changed, this, [this] {
        // Existing fenced blocks own QPlainTextEdit documents, so simply
        // changing the parent font leaves their explicit font stale.
        if (!_sourceMessage.isEmpty()) {
            setMessage(_sourceMessage);
        }
    });
}

void MessageContentWidget::setEmojiRegistry(EmojiRegistry* registry)
{
    if (_emojiRegistry == registry) {
        return;
    }

    if (_emojiAddedConnection) {
        disconnect(_emojiAddedConnection);
        _emojiAddedConnection = {};
    }
    _emojiRegistry = registry;
    if (!_emojiRegistry) {
        return;
    }

    _emojiAddedConnection = connect(
        _emojiRegistry, &EmojiRegistry::customEmojiAdded,
        this, [this](const QString& name) {
            if (_sourceMessage.isEmpty()) {
                return;
            }
            const QString token =
                QLatin1Char(':') + name + QLatin1Char(':');
            if (_sourceMessage.contains(token)) {
                setMessage(_sourceMessage);
            }
        });
}

void MessageContentWidget::setExternalImageService(AttachmentService* service)
{
    if (_externalImageService == service) return;
    if (_externalImageService) disconnect(_externalImageService.data(), nullptr, this, nullptr);
    _externalImageService = service;
    if (service) {
        connect(service, &AttachmentService::externalImagePolicyChanged, this, [this] {
            if (_hasExternalImages) setMessage(_sourceMessage);
        });
    }
    if (_hasExternalImages) setMessage(_sourceMessage);
}

void MessageContentWidget::setInlineAttachmentContext(
    const QSet<QString>& imageFileIds,
    InlineImageLoader imageLoader, bool showPreviews)
{
    _inlineImageCandidates = imageFileIds;
    _showInlineImagePreviews = showPreviews;
    _inlineImageLoader = std::move(imageLoader);
    if (!_sourceMessage.isEmpty()) {
        setMessage(_sourceMessage);
    }
}

QSet<QString> MessageContentWidget::inlineAttachmentFileIds() const
{
    return _inlineAttachmentFileIds;
}

MessageContentWidget::InlineImage
MessageContentWidget::inlineImageAt(const QPoint& globalPos) const
{
    for (QTextBrowser* browser : findChildren<QTextBrowser*>()) {
        QWidget* viewport = browser->viewport();
        if (!browser->isVisible()) {
            continue;
        }
        const QPoint local = viewport->mapFromGlobal(globalPos);
        if (!viewport->rect().contains(local)) {
            continue;
        }

        const QPointF documentPos(
            local.x() + browser->horizontalScrollBar()->value(),
            local.y() + browser->verticalScrollBar()->value());
        QTextDocument* document = browser->document();
        const QString source = document->documentLayout()->imageAt(documentPos);
        if (source.isEmpty()) {
            return {};
        }

        InlineImage image;
        const QVariant resource =
            document->resource(QTextDocument::ImageResource, QUrl(source));
        if (resource.canConvert<QImage>()) {
            image.rendered = resource.value<QImage>();
        }
        const QString fileId = MessageFormatter::attachmentFileIdForImageSource(source);
        if (_inlineAttachmentFileIds.contains(fileId)) {
            image.fileId = fileId;
        }
        return image;
    }
    return {};
}

void MessageContentWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!event || (event->type() != QEvent::PaletteChange
                   && event->type() != QEvent::ApplicationPaletteChange)
        || paletteRefreshPending || _sourceMessage.isEmpty()) {
        return;
    }

    // Rebuilding the QTextBrowser/QPlainTextEdit children synchronously from a
    // PaletteChange handler invalidates QWidgetPrivate's palette-propagation
    // traversal. Defer and coalesce the rebuild until that traversal has
    // completed; the context object also cancels the callback on destruction.
    paletteRefreshPending = true;
    QTimer::singleShot(0, this, [this] {
        paletteRefreshPending = false;
        if (_sourceMessage.isEmpty()) {
            return;
        }

        const QString sourceMessage = _sourceMessage;
        setMessage(sourceMessage);
        emit paletteRefreshCompleted();
    });
}

void MessageContentWidget::setMessage(const QString& message)
{
    _sourceMessage = message;
    _jumboEmojiMessage = isEmojiOnlyMessage(message, _emojiRegistry);
    _inlineAttachmentFileIds.clear();
    _hasExternalImages = false;
    clearContent();

    if (message.isEmpty()) {
        setVisible(false);
        scheduleDimensionsChanged();
        emit contentRebuilt();
        return;
    }

    setVisible(true);
    const auto segments = QuotedReplyFormat::splitMessageSegments(message);
    for (const auto& segment : segments) {
        if (segment.quote) {
            addQuote(segment.text);
            continue;
        }
        if (segment.text.isEmpty()) {
            continue;
        }
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        addMarkdownContent(segment.text);
#else
        addRichText(MessageFormatter::formatMessageText(segment.text, _emojiRegistry));
#endif
    }
    scheduleDimensionsChanged();
    emit contentRebuilt();
}

void MessageContentWidget::clear()
{
    _sourceMessage.clear();
    _jumboEmojiMessage = false;
    _inlineAttachmentFileIds.clear();
    clearContent();
    setVisible(false);
    scheduleDimensionsChanged();
}

void MessageContentWidget::clearSelection(const QWidget* receiver)
{
    const auto clear = [receiver](auto* edit) {
        if (edit == receiver || edit->viewport() == receiver)
            return;
        QTextCursor cursor = edit->textCursor();
        if (!cursor.hasSelection())
            return;
        cursor.clearSelection();
        edit->setTextCursor(cursor);
    };
    for (auto* edit : findChildren<QTextEdit*>())
        clear(edit);
    for (auto* edit : findChildren<QPlainTextEdit*>())
        clear(edit);
}

QString MessageContentWidget::selectedText() const
{
    QStringList selections;
    for (int i = 0; i < contentLayout->count(); ++i) {
        QWidget* widget = contentLayout->itemAt(i)->widget();
        if (!widget) {
            continue;
        }
        if (const auto* browser = qobject_cast<QTextBrowser*>(widget)) {
            if (browser->textCursor().hasSelection()) {
                selections.push_back(browser->textCursor().selectedText());
            }
        } else if (const auto* editor = qobject_cast<QPlainTextEdit*>(widget)) {
            if (editor->textCursor().hasSelection()) {
                selections.push_back(editor->textCursor().selectedText());
            }
        }
        for (const auto* browser : widget->findChildren<QTextBrowser*>()) {
            if (browser->textCursor().hasSelection()) {
                selections.push_back(browser->textCursor().selectedText());
            }
        }
        for (const auto* editor : widget->findChildren<QPlainTextEdit*>()) {
            if (editor->textCursor().hasSelection()) {
                selections.push_back(editor->textCursor().selectedText());
            }
        }
    }
    return selections.join(QLatin1Char('\n'));
}

int MessageContentWidget::bubbleTextWidth(const QFont& font, const QPaintDevice* device,
                                         int columns)
{
    // Mixed-case Latin and Cyrillic prose, including spaces. Do not depend
    // on the font's OS/2 average-width metric (which can be unrepresentative).
    static const QString sample = QStringLiteral(
        "The quick brown fox jumps over the lazy dog. Съешь ещё этих мягких французских булок.");
    const QFontMetricsF metrics(font, device);
    const qreal advance = metrics.horizontalAdvance(sample);
    return std::max(1, static_cast<int>(std::ceil(advance * columns / sample.size())));
}

int MessageContentWidget::bubbleWidthHint(int limit) const
{
    int width = 0;
    for (int i = 0; i < contentLayout->count(); ++i) {
        auto* widget = contentLayout->itemAt(i)->widget();
        if (auto* prose = dynamic_cast<WrappedRichText*>(widget))
            width = std::max(width, prose->bubbleWidthHint(limit));
        else if (widget)
            width = std::max(width, limit); // Quotes and code use the full text width.
    }
    return width;
}

bool MessageContentWidget::intersectsContent(const QRect& area) const
{
    // Only inspect rows intersecting the corner. Code, quotes, tables and
    // other structured content conservatively occupy their full rectangles.
    for (int i = contentLayout->count() - 1; i >= 0; --i) {
        auto* widget = contentLayout->itemAt(i)->widget();
        if (!widget || widget->isHidden() || !widget->geometry().intersects(area))
            continue;
        auto* prose = dynamic_cast<WrappedRichText*>(widget);
        if (!prose)
            return true;
        auto* doc = prose->document();
        if (!doc->rootFrame()->childFrames().isEmpty())
            return true;
        const QRectF local = area.translated(-prose->viewport()->mapTo(this, QPoint()));
        // Use the live document's existing layout; never reflow it for this
        // query. Natural line rectangles include inline objects and wrapping.
        for (auto block = doc->lastBlock(); block.isValid(); block = block.previous()) {
            const auto bounds = doc->documentLayout()->blockBoundingRect(block);
            if (bounds.bottom() < local.top())
                break;
            if (!bounds.intersects(local))
                continue;
            auto* layout = block.layout();
            if (!layout || block.textList())
                return true;
            for (int j = layout->lineCount() - 1; j >= 0; --j) {
                const auto line = layout->lineAt(j).naturalTextRect().translated(layout->position());
                if (line.bottom() < local.top())
                    break;
                if (line.intersects(local))
                    return true;
            }
        }
    }
    return false;
}

void MessageContentWidget::clearContent()
{
    previewRequests->clear();
    while (QLayoutItem* item = contentLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

void MessageContentWidget::applyChatFont(const QString& serializedFont)
{
    QFont nextFont;
    if (serializedFont.isEmpty() || !nextFont.fromString(serializedFont)) {
        nextFont = QApplication::font();
    }
    if (font() != nextFont) {
        setFont(nextFont);
    }
    // The same target font may already have reached us through QWidget font
    // inheritance before the option notification. The rich-text documents keep
    // their own default font/height state, so the option change must still
    // rebuild materialized content.
    if (!_sourceMessage.isEmpty()) {
        const QString sourceMessage = _sourceMessage;
        setMessage(sourceMessage);
    }
}

void MessageContentWidget::scheduleDimensionsChanged()
{
    updateGeometry();
    if (dimensionsChangePending) {
        return;
    }

    dimensionsChangePending = true;
    QTimer::singleShot(0, this, [this] {
        dimensionsChangePending = false;
        updateGeometry();
        if (parentWidget()) {
            parentWidget()->updateGeometry();
        }
        emit dimensionsChanged();
    });
}

void MessageContentWidget::addQuote(const QString& markdown)
{
    if (markdown.isEmpty()) {
        return;
    }

    // Share the same measured, non-scrolling excerpt and Show more/less
    // implementation as quoted replies. Ordinary Markdown has no target
    // post, so clicking its body must not navigate away.
    auto* quote = new QuotedPostPreview(this, 4);
    quote->setMarkdownQuote(markdown, _emojiRegistry);
    quote->setLinkDragHandler([this](const QString& link) {
        emit linkDragRequested(link);
    });
    connect(quote, &QuotedPostPreview::dimensionsChanged,
            this, &MessageContentWidget::scheduleDimensionsChanged);
    QTextBrowser* browser = quote->textBrowser();
    resolveInlineImages(browser);
    connect(browser, QOverload<const QUrl&>::of(&QTextBrowser::highlighted),
            this, [this](const QUrl& url) {
                emit linkHovered(url.toString());
            });
    contentLayout->addWidget(quote);
}

void MessageContentWidget::addRichText(const QString& html)
{
    if (html.isEmpty()) {
        return;
    }

    auto* richText = new WrappedRichText(
        [this] { scheduleDimensionsChanged(); }, _emojiRegistry, this);
    richText->setLinkDragHandler([this](const QString& link) {
        emit linkDragRequested(link);
    });
    richText->setContentHtml(html, _jumboEmojiMessage);
    resolveInlineImages(richText);
    connect(richText,
            QOverload<const QUrl&>::of(&QTextBrowser::highlighted),
            this,
            [this](const QUrl& url) {
                emit linkHovered(url.toString());
            });
    contentLayout->addWidget(richText);
}

namespace {
void replaceExternalImageWithLink(QTextBrowser* browser, const QUrl& source)
{
    QTextDocument* document = browser->document();
    struct Image { int position, length; QString label; };
    QVector<Image> images;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const auto format = fragment.charFormat().toImageFormat();
            if (format.hasProperty(MessageFormatter::RegistryEmojiSourceProperty)
                || QUrl(format.name()) != source) continue;
            QString label;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            label = format.stringProperty(QTextFormat::ImageAltText);
#endif
            images.append({fragment.position(), fragment.length(),
                label.isEmpty() ? QObject::tr("[Image]") : label});
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        QTextCursor cursor(document);
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setAnchor(true);
        format.setAnchorHref(source.toString(QUrl::FullyEncoded));
        format.setForeground(browser->palette().color(QPalette::Link));
        format.setFontUnderline(true);
        cursor.insertText(it->label, format);
    }
    if (auto* quote = qobject_cast<QuotedPostPreview*>(browser->parentWidget()))
        quote->invalidateTextLayout();
}
} // namespace

void MessageContentWidget::resolveInlineImages(QTextBrowser* browser)
{
    if (!browser) {
        return;
    }

    QSet<QString> requestedResources;
    QSet<QUrl> externalImages;
    QVector<QPair<int, int>> hiddenImages;
    const bool previews = MLOptions::instance()->optionObject<bool>(DOWNLOAD_IMAGE_PREVIEWS,
        DOWNLOAD_IMAGE_PREVIEWS_DEFAULT)->value().toBool();
    QTextDocument* document = browser->document();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) {
                continue;
            }

            const auto imageFormat = fragment.charFormat().toImageFormat();
            if (imageFormat.hasProperty(MessageFormatter::RegistryEmojiSourceProperty)) continue;
            const QString source = imageFormat.name();
            const QString fileId = MessageFormatter::attachmentFileIdForImageSource(source);
            if (fileId.isEmpty() || !_inlineImageCandidates.contains(fileId)) {
                const auto external = ExternalImagePolicy::url(source);
                if (!external.isEmpty()) {
                    _hasExternalImages = true;
                    externalImages.insert(QUrl(source));
                }
                continue;
            }

            if (!_showInlineImagePreviews) {
                hiddenImages.append({fragment.position(), fragment.length()});
                continue;
            }
            _inlineAttachmentFileIds.insert(fileId);
            if (!_inlineImageLoader || requestedResources.contains(source)) {
                continue;
            }
            requestedResources.insert(source);
            requestInlineImage(browser, QUrl(source), fileId);
        }
    }
    for (auto it = hiddenImages.crbegin(); it != hiddenImages.crend(); ++it) {
        QTextCursor cursor(document);
        cursor.setPosition(it->first);
        cursor.setPosition(it->first + it->second, QTextCursor::KeepAnchor);
        cursor.insertText(tr("[Image]"), QTextCharFormat());
    }
    for (const auto& source : externalImages) {
        if (_externalImageService && previews)
            requestExternalImage(browser, source);
        else
            replaceExternalImageWithLink(browser, source);
    }
}

void MessageContentWidget::requestInlineImage(QTextBrowser* browser,
                                              const QUrl& resourceUrl,
                                              const QString& fileId,
                                              bool thumbnailFallback)
{
    if (!_inlineImageLoader || !browser || fileId.isEmpty()) {
        return;
    }

    QPointer<MessageContentWidget> self(this);
    QPointer<QTextBrowser> target(browser);
    const auto received =
        [self, target, resourceUrl, fileId, thumbnailFallback](const QByteArray& payload) {
        if (!self || !target) {
            return;
        }
        if (payload.isEmpty()) {
            if (!thumbnailFallback) {
                self->requestInlineImage(target, resourceUrl, fileId, true);
            }
            return;
        }

        decodeInlineImageAsync(
            payload,
            [self, target, resourceUrl, fileId, thumbnailFallback](QImage image) mutable {
                if (!self || !target) {
                    return;
                }
                if (image.isNull()) {
                    if (!thumbnailFallback) {
                        self->requestInlineImage(target, resourceUrl, fileId, true);
                    }
                    return;
                }

                self->publishInlineImage(target, resourceUrl, std::move(image));
            });
    };

    previewRequests->enqueue([self, target, fileId, thumbnailFallback, received] {
        if (self && target && self->_inlineImageLoader)
            self->_inlineImageLoader(fileId, thumbnailFallback, received);
    });
}

void MessageContentWidget::publishInlineImage(QTextBrowser* browser, const QUrl& source, QImage image)
{
    image = fittedInlineImage(std::move(image), *browser);
    if (auto* quote = qobject_cast<QuotedPostPreview*>(browser->parentWidget())) {
        QTextDocument* document = browser->document();
        document->addResource(QTextDocument::ImageResource, source, image);
        document->markContentsDirty(0, document->characterCount());
        browser->viewport()->update();
        quote->invalidateTextLayout();
    } else {
        static_cast<WrappedRichText*>(browser)->setImageResource(source, image);
    }
    scheduleDimensionsChanged();
}

void MessageContentWidget::requestExternalImage(QTextBrowser* browser, const QUrl& source)
{
    const QPointer<MessageContentWidget> self(this);
    const QPointer<QTextBrowser> target(browser);
    previewRequests->enqueue([self, target, source] {
        if (!self || !target || !self->_externalImageService) return;
        self->_externalImageService->retrieveExternalImage(source, [self, target, source](const QByteArray& bytes) {
            if (!self || !target) return;
            decodeInlineImageAsync(bytes, [self, target, source](QImage image) {
                if (!self || !target) return;
                if (image.isNull()) {
                    replaceExternalImageWithLink(target, source);
                    self->scheduleDimensionsChanged();
                    return;
                }
                self->publishInlineImage(target, source, std::move(image));
            }, true);
        });
    });
}

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
void MessageContentWidget::addRichTextFragment(const QTextDocumentFragment& fragment)
{
    if (fragment.isEmpty()) {
        return;
    }

    auto* richText = new WrappedRichText(
        [this] { scheduleDimensionsChanged(); }, _emojiRegistry, this);
    richText->setLinkDragHandler([this](const QString& link) {
        emit linkDragRequested(link);
    });
    richText->setContentFragment(fragment, _jumboEmojiMessage);
    resolveInlineImages(richText);
    connect(richText,
            QOverload<const QUrl&>::of(&QTextBrowser::highlighted),
            this,
            [this](const QUrl& url) {
                emit linkHovered(url.toString());
            });
    contentLayout->addWidget(richText);
}

void MessageContentWidget::addMarkdownContent(const QString& message)
{
    QTextDocument document;
    document.setDefaultFont(font());
    MessageFormatter::buildMarkdownDocument(
        document, message, _emojiRegistry, palette().color(QPalette::Text));

    int richStart = 0;
    QTextBlock block = document.begin();
    while (block.isValid()) {
        if (!isCodeBlock(block)) {
            block = block.next();
            continue;
        }

        const int codeStart = block.position();
        addRichTextFragment(fragmentForRange(document, richStart, codeStart));

        QString language = codeLanguage(block);
        QStringList codeLines;
        do {
            if (language.isEmpty()) {
                language = codeLanguage(block);
            }
            codeLines.push_back(block.text());
            block = block.next();
        } while (block.isValid() && isCodeBlock(block));

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        // Qt 5's Markdown parser marks one synthetic empty QTextBlock as part
        // of every fenced code block. Remove only that parser-added tail so
        // intentional blank lines inside the fence remain intact.
        if (!codeLines.isEmpty() && codeLines.constLast().isEmpty()) {
            codeLines.removeLast();
        }
#endif

        addCodeBlock(codeLines.join(QLatin1Char('\n')), language);
        richStart = block.isValid() ? block.position() : document.characterCount() - 1;
    }

    addRichTextFragment(fragmentForRange(
        document, richStart, document.characterCount() - 1));
}

void MessageContentWidget::addCodeBlock(const QString& code, const QString& language)
{
    contentLayout->addWidget(new CodeBlockEdit(
        code, language, font(), [this] { scheduleDimensionsChanged(); }, this));
}
#endif

} // namespace Mattermost
