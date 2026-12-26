#include "ui/ThemeIconWidgets.h"
#include "QuotedReplyController.h"

#include <QByteArray>
#include <QEvent>
#include <QHash>
#include <QHBoxLayout>
#include <QPointer>
#include <QSizePolicy>
#include <QToolButton>
#include <QVariant>

#include "ChatArea.h"
#include "backend/Account.h"
#include "QuotedPostPreview.h"
#include "QuotedReplyFormat.h"
#include <QTextCursor>
#include "backend/PostProps.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "chat-area/outgoing-post/OutgoingPostCreator.h"
#include "ui_ChatArea.h"

namespace Mattermost {
namespace {

constexpr char EditingPostProperty[] = "_mmqt_editing_post";

} // namespace

QuotedReplyController& QuotedReplyController::instance(ChatArea& area)
{
    static QHash<ChatArea*, QPointer<QuotedReplyController>> instances;
    QPointer<QuotedReplyController>& controller = instances[&area];
    if (!controller) {
        controller = new QuotedReplyController(area);
    }
    return *controller;
}

QuotedReplyController::QuotedReplyController(ChatArea& sourceArea)
    : QObject(&sourceArea)
    , area(sourceArea)
{
    connect(&quoteModel, &ComposerQuoteModel::changed, this, &QuotedReplyController::presentReply);
    ensureUi();
}

QToolButton* QuotedReplyController::addCloseButton(QHBoxLayout& layout)
{
    auto* button = new ThemeToolButton(layout.parentWidget());
    button->setText(QString::fromUtf8("×"));
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    layout.addWidget(button, 0, Qt::AlignTop);
    return button;
}

void QuotedReplyController::ensureUi()
{
    if (preview || !area.ui || !area.ui->outgoingPostCreator
        || !area.ui->composerInputContainer || !area.ui->composerInputLayout) {
        return;
    }

    editor = area.ui->outgoingPostCreator;
    wrapper = area.ui->composerInputContainer;

    previewRow = new QWidget(wrapper);
    previewRow->setObjectName(QStringLiteral("composerContextPreviewRow"));
    previewRow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    auto* rowLayout = new QHBoxLayout(previewRow);
    rowLayout->setContentsMargins(2, 2, 2, 1);
    rowLayout->setSpacing(4);

    preview = new QuotedPostPreview(previewRow, 2);
    rowLayout->addWidget(preview, 1);

    cancelButton = addCloseButton(*rowLayout);

    area.ui->composerInputLayout->insertWidget(0, previewRow);

    previewRow->hide();
    connect(cancelButton, &QToolButton::clicked, this, &QuotedReplyController::cancel);
    editor->installEventFilter(this);
    syncVisibility();
}

void QuotedReplyController::begin(const BackendPost& post)
{
    ensureUi();
    if (!editor || !preview || post.isDeleted || post.id.isEmpty()
        || post.channel_id != area.channel.id || editor->isReadOnly()
        || (area.inlineThreads() && !editor->canReplyInline())
        || editor->property(EditingPostProperty).toBool()) {
        return;
    }

    if (area.inlineThreads())
        area.replyInline(post.root_id.isEmpty() ? post.id : post.root_id);

    // A changed property triggers restoreReply synchronously. An unchanged
    // property still needs to refresh the selected body.
    if (editor->property(PostProps::ReplyToPostId).toString() == post.id)
        restoreReply(post.id);
    else
        editor->setProperty(PostProps::ReplyToPostId, post.id);
    editor->setFocus(Qt::ShortcutFocusReason);
}

void QuotedReplyController::insertSelection(const BackendPost& post, const QString& selection)
{
    ensureUi();
    if (!editor || editor->isReadOnly()
        || editor->property(EditingPostProperty).toBool() || post.isDeleted)
        return;
    const auto quote = QuotedReplyFormat::buildSelection(post.id, post.getDisplayAuthorName(), selection);
    QTextCursor cursor = editor->textCursor();
    const auto edit = QuotedReplyFormat::insertSelection(editor->toPlainText(), cursor.selectionEnd(), quote);
    if (edit.cursor < 0)
        return;
    cursor.setPosition(cursor.selectionEnd());
    cursor.insertText(edit.text, QTextCharFormat());
    cursor.setPosition(edit.cursor);
    editor->setTextCursor(cursor);
    editor->setFocus(Qt::ShortcutFocusReason);
}

void QuotedReplyController::cancel()
{
    if (!editor) {
        return;
    }

    if (mode == Mode::Editing) {
        editor->cancelPostEdit();
        return;
    }

    editor->setProperty(PostProps::ReplyToPostId, QString());
    editor->setFocus(Qt::ShortcutFocusReason);
    quoteModel.clear();
    if (mode == Mode::Reply) {
        mode = Mode::None;
    }
    syncVisibility();
}

bool QuotedReplyController::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != editor || !event || event->type() != QEvent::DynamicPropertyChange) {
        return QObject::eventFilter(watched, event);
    }

    auto* propertyEvent = static_cast<QDynamicPropertyChangeEvent*>(event);
    const QByteArray name = propertyEvent->propertyName();

    if (name == QByteArray(PostProps::ReplyToPostId)) {
        const QString replyPostId =
            editor->property(PostProps::ReplyToPostId).toString();
        const bool hasReply = !replyPostId.isEmpty();
        if (!hasReply) {
            quoteModel.clear();
            if (mode == Mode::Reply)
                mode = Mode::None;
        } else if (!editor->property(EditingPostProperty).toBool()) {
            restoreReply(replyPostId);
        }
        syncVisibility();
    } else if (name == QByteArray(EditingPostProperty)) {
        const bool editing = editor->property(EditingPostProperty).toBool();
        if (editing) {
            mode = Mode::Editing;
            quoteModel.clear();
            preview->setActivatedCallback({});

            QString title = tr("Editing message");
            if (const BackendPost* editedPost = editor->editingPost()) {
                const QString replyPostId = editedPost->props.toObject()
                    .value(QString::fromLatin1(PostProps::ReplyToPostId)).toString();
                if (!replyPostId.isEmpty()) {
                    title = tr("Editing reply");
                    BackendPost* quotedPost = area.channel.postIdToPost.value(
                        replyPostId, nullptr);
                    if (quotedPost && !quotedPost->isDeleted) {
                        const QString author = quotedPost->getDisplayAuthorName();
                        if (!author.isEmpty()) {
                            title = tr("Editing reply to %1").arg(author);
                        }
                    }
                }
            }

            preview->setPreview(title, editor->toPlainText());
        } else if (mode == Mode::Editing) {
            mode = Mode::None;
        }
        syncVisibility();
    }

    return QObject::eventFilter(watched, event);
}

void QuotedReplyController::restoreReply(const QString& postId)
{
    if (postId.isEmpty() || !editor || !preview
        || editor->property(EditingPostProperty).toBool())
        return;
    quoteModel.setTarget(*area.account(), area.channel, postId);
    presentReply();
}

void QuotedReplyController::presentReply()
{
    if (!editor || !preview || editor->property(EditingPostProperty).toBool())
        return;
    const auto* post = quoteModel.post();
    if (post && editor->property(PostProps::ReplyToPostId).toString() == post->id) {
        mode = Mode::Reply;
        preview->setActivatedCallback({});
        preview->setPost(*post);
    } else {
        mode = Mode::None;
    }
    syncVisibility();
}

void QuotedReplyController::syncVisibility()
{
    if (!editor || !previewRow) {
        return;
    }

    const bool hasReply = !editor->property(PostProps::ReplyToPostId).toString().isEmpty();
    const bool editing = editor->property(EditingPostProperty).toBool();
    const bool visible = (mode == Mode::Reply && hasReply)
        || (mode == Mode::Editing && editing);

    if (cancelButton) {
        if (mode == Mode::Editing) {
            cancelButton->setToolTip(tr("Cancel editing"));
            cancelButton->setAccessibleName(tr("Cancel editing"));
            cancelButton->setEnabled(!editor->isReadOnly());
        } else {
            cancelButton->setToolTip(tr("Cancel reply"));
            cancelButton->setAccessibleName(tr("Cancel reply"));
            cancelButton->setEnabled(true);
        }
    }

    previewRow->setVisible(visible);
    auto* layout = area.ui->composerLayout;
    auto* attach = area.ui->attachButton;
    const bool right = hasReply || !editor->inlineReplyRoot().isEmpty();
    if ((layout->indexOf(attach) > layout->indexOf(wrapper)) != right) {
        layout->removeWidget(attach);
        layout->insertWidget(layout->indexOf(wrapper) + (right ? 1 : 0), attach, 0, Qt::AlignBottom);
    }
    if (wrapper) {
        wrapper->updateGeometry();
    }
}

} // namespace Mattermost
