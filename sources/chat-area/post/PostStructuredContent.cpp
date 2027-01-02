#include <algorithm>

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QFrame>
#include <QPainter>
#include "ui/FocusColor.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QVBoxLayout>

#include "MessageContentWidget.h"
#include "PostWidget.h"
#include "PostStructuredProjection.h"

namespace Mattermost {
namespace {

constexpr auto structuredObjectName = "mattermostStructuredPostContent";
constexpr auto structuredSignatureProperty = "mattermostStructuredContentSignature";

qreal lightnessDistance(const QColor& first, const QColor& second)
{
    const qreal delta = first.lightnessF() - second.lightnessF();
    return delta < 0.0 ? -delta : delta;
}

QColor visibleAccent(QColor accent, const QPalette& palette)
{
    if (!accent.isValid()) {
        accent = palette.color(QPalette::Highlight);
    }

    const QColor background = palette.color(QPalette::Window);
    constexpr qreal minimumLightnessDistance = 0.28;
    if (lightnessDistance(accent, background) >= minimumLightnessDistance) {
        return accent;
    }

    // Keep a bot-provided accent whenever possible, but do not allow white on
    // a light card (or black on a dark one) to become effectively invisible.
    // Blend toward the current text colour only as far as necessary, which is
    // naturally theme-aware and preserves most of the original hue.
    const QColor textColor = palette.color(QPalette::Text);
    for (int step = 1; step <= 4; ++step) {
        const qreal amount = static_cast<qreal>(step) / 4.0;
        const qreal keep = 1.0 - amount;
        const QColor candidate = QColor::fromRgbF(
            accent.redF() * keep + textColor.redF() * amount,
            accent.greenF() * keep + textColor.greenF() * amount,
            accent.blueF() * keep + textColor.blueF() * amount,
            accent.alphaF());
        if (lightnessDistance(candidate, background) >= minimumLightnessDistance) {
            return candidate;
        }
    }

    return textColor;
}

class AttachmentCard final : public QWidget {
public:
    AttachmentCard(QWidget* parent, const QColor& accent) : QWidget(parent), accent_(accent)
    {
        setObjectName(QStringLiteral("attachmentCard"));
    }

private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const auto divider = selectionColors().chatDivider.isValid()
            ? selectionColors().chatDivider : palette().color(QPalette::Mid);
        painter.fillRect(0, 0, width(), 1, divider);
        painter.fillRect(0, height() - 1, width(), 1, divider);
        painter.fillRect(width() - 1, 0, 1, height(), divider);
        painter.fillRect(0, 0, 3, height(), visibleAccent(accent_, palette()));
    }

    QColor accent_;
};

QWidget* createAttachmentWidget(PostWidget& postWidget, const QJsonObject& attachment)
{
    auto* container = new QWidget(&postWidget);
    container->setObjectName(QString::fromLatin1(structuredObjectName));
    container->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    auto* outerLayout = new QVBoxLayout(container);
    outerLayout->setContentsMargins(0, 2, 0, 2);
    outerLayout->setSpacing(3);

    const QString pretext = attachment.value(QStringLiteral("pretext")).toString().trimmed();
    if (!pretext.isEmpty()) {
        auto* pretextWidget = new MessageContentWidget(container);
        postWidget.bindMessageContent(pretextWidget);
        pretextWidget->setMessage(pretext);
        outerLayout->addWidget(pretextWidget);
    }

    const QString cardMarkdown = attachmentCardMarkdown(attachment);
    if (cardMarkdown.isEmpty()) {
        return container;
    }

    auto* card = new AttachmentCard(container, QColor(attachment.value(QStringLiteral("color")).toString()));
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(10, 5, 7, 5);

    auto* content = new MessageContentWidget(card);
    postWidget.bindMessageContent(content);
    content->setMessage(cardMarkdown);
    cardLayout->addWidget(content, 1);

    outerLayout->addWidget(card);
    return container;
}

QWidget* createBlocksFallback(PostWidget& postWidget, const QJsonValue& blocks)
{
    auto* frame = new QFrame(&postWidget);
    frame->setObjectName(QString::fromLatin1(structuredObjectName));
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(6, 4, 6, 4);
    layout->setSpacing(2);

    auto* content = new MessageContentWidget(frame);
    postWidget.bindMessageContent(content);
    content->setMessage(structuredBlocksMarkdown(blocks));
    layout->addWidget(content);
    return frame;
}

void clearStructuredWidgets(QVBoxLayout& layout)
{
    for (int i = layout.count() - 1; i >= 0; --i) {
        auto* widget = layout.itemAt(i)->widget();
        if (widget && widget->objectName() == QLatin1String(structuredObjectName)) {
            delete layout.takeAt(i);
            delete widget;
        }
    }
}

void refreshStructuredContent(PostWidget& postWidget)
{
    const QJsonObject props = postWidget.post.props.toObject();
    const QJsonArray attachments = props.value(QStringLiteral("attachments")).toArray();
    const QJsonValue blocks = props.value(QStringLiteral("mm_blocks"));
    const bool hasBlocks = (blocks.isArray() && !blocks.toArray().isEmpty())
        || (blocks.isObject() && !blocks.toObject().isEmpty());

    QJsonObject signatureObject;
    signatureObject.insert(QStringLiteral("attachments"), attachments);
    signatureObject.insert(QStringLiteral("mm_blocks"), blocks);
    const QByteArray signature = QJsonDocument(signatureObject).toJson(QJsonDocument::Compact);
    if (postWidget.property(structuredSignatureProperty).toByteArray() == signature) {
        return;
    }
    postWidget.setProperty(structuredSignatureProperty, signature);

    auto* layout = postWidget.findChild<QVBoxLayout*>(QStringLiteral("verticalLayout"));
    if (!layout) {
        return;
    }
    clearStructuredWidgets(*layout);

    // Matterpoll also stores its definition in props.attachments. A real poll
    // has a poll_id; those attachments belong to PostPoll, not this renderer.
    if (!props.value(QStringLiteral("poll_id")).toString().isEmpty()) {
        return;
    }
    // Calls already have a dedicated card and a textual wire fallback.
    // Do not additionally render the plugin's duplicate status attachment.
    if (postWidget.post.type == QLatin1String("custom_calls")
        && !postWidget.post.message.isEmpty()) {
        return;
    }
    if (attachments.isEmpty() && !hasBlocks) {
        return;
    }

    int insertIndex = layout->count();
    for (int i = 0; i < layout->count(); ++i) {
        if (qobject_cast<MessageContentWidget*>(layout->itemAt(i)->widget())) {
            insertIndex = i + 1;
            break;
        }
    }

    for (const QJsonValue& attachmentValue : attachments) {
        const QJsonObject attachment = attachmentValue.toObject();
        if (attachment.isEmpty()) {
            continue;
        }
        layout->insertWidget(insertIndex++, createAttachmentWidget(postWidget, attachment));
    }

    if (attachments.isEmpty() && hasBlocks) {
        layout->insertWidget(insertIndex, createBlocksFallback(postWidget, blocks));
    }

    postWidget.updateGeometry();
    QMetaObject::invokeMethod(&postWidget, "dimensionsChanged", Qt::QueuedConnection);
}

class StructuredContentInstaller final : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (!event) {
            return QObject::eventFilter(watched, event);
        }

        if (auto* postWidget = qobject_cast<PostWidget*>(watched)) {
            if (event->type() == QEvent::Show
                || event->type() == QEvent::LayoutRequest) {
                refreshStructuredContent(*postWidget);
            }
        }
        return QObject::eventFilter(watched, event);
    }
};

void installStructuredContentRenderer()
{
    if (!qApp) {
        return;
    }
    auto* installer = new StructuredContentInstaller(qApp);
    qApp->installEventFilter(installer);
}

Q_COREAPP_STARTUP_FUNCTION(installStructuredContentRenderer)

} // namespace
} // namespace Mattermost
