/**
 * @file OutgoingPostCreator.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Feb 20, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * MatterLeast is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with MatterLeast. if not, see https://www.gnu.org/licenses/.
 */

#include "OutgoingPostCreator.h"

#include <QAbstractAnimation>
#include <QColor>
#include <QDebug>
#include <QDragMoveEvent>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QEasingCurve>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMenu>
#include <QDateTime>
#include <utility>
#include "widgets/PostTimeMenu.h"
#include <QMouseEvent>
#include <algorithm>
#include <QMimeData>
#include <QFileInfo>
#include <QUrl>
#include <QPalette>
#include "ui/ApplicationAppearance.h"
#include "ui/CompactPushButton.h"
#include <QListView>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QPointer>
#include <QPixmap>
#include <QPushButton>
#include <QSizePolicy>
#include <QTextCursor>
#include <QTimer>
#include <QToolTip>
#include <QVariantAnimation>
#include <QVBoxLayout>

#include "NewPollDialog.h"
#include "LocalAttachmentMarkdown.h"
#include "OutgoingAttachmentList.h"
#ifdef MATTERLEAST_VOICE_RECORDING
#include "VoiceMessageRecorder.h"
#include "VoiceRecordingPolicy.h"
#endif
#include "backend/Account.h"
#include "backend/ConversationsManager.h"
#include "backend/PostLengthPolicy.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/AttachmentUploadService.h"
#include "backend/DraftService.h"
#include "backend/PostCreateService.h"
#include "backend/PendingPostService.h"
#include "backend/PostProps.h"
#include "backend/PostRepository.h"
#include "backend/UploadTrace.h"
#include "backend/types/BackendPost.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/QuotedReplyFormat.h"
#include "choose-emoji-dialog/EmojiPickerWidget.h"
#include "reactions/ReactionUsageTracker.h"
#include "ui/FlowLayout.h"
#include "ui/RankedEmojiPresentation.h"
#include "ui/ThemeIconWidgets.h"

namespace Mattermost {
namespace {

constexpr char EditingPostProperty[] = "_mmqt_editing_post";
constexpr int RankedEmojiCapacity = 16;
constexpr int RankedEmojiPreferredColumns = 8;
constexpr int RankedEmojiButtonExtent = 30;
constexpr int RankedEmojiButtonSpacing = 2;
constexpr int RankedEmojiPopupGap = 5;
constexpr int RankedEmojiPopupMargin = 4;
constexpr int EmbeddedPickerTargetWidth = 483;
constexpr int EmbeddedPickerTargetHeight = 320;
constexpr int EmbeddedPickerDestroyDelayMs = 15000;
constexpr int EmbeddedPickerAnimationMs = 240;
constexpr qreal RankedEmojiPopupRadius = 7.0;

class ComposerCompletionDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto& colors = selectionColors();
        if (!colors.menuBackground.isValid()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        auto item = option;
        const bool selected = item.state & QStyle::State_Selected;
        const bool hover = item.state & QStyle::State_MouseOver;
        const auto fill = colors.menuFill(selected, hover, colors.menuBackground);
        const auto ink = colors.menuInk(selected, hover);
        painter->fillRect(item.rect, fill);
        item.palette.setColor(QPalette::Text, ink);
        item.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver | QStyle::State_HasFocus);
        QStyledItemDelegate::paint(painter, item, index);
        // The composer keeps keyboard focus while this row is the Enter target.
        if (selected) paintMenuFocus(*painter, item.rect, fill, ink);
    }
};

class RankedEmojiPopupFrame final : public QFrame
{
public:
    explicit RankedEmojiPopupFrame(QWidget* parent)
        : QFrame(parent)
    {
        setFrameShape(QFrame::NoFrame);
        setAutoFillBackground(false);
    }

    void setContentWidget(QWidget* content)
    {
        contentWidget_ = content;
        if (contentWidget_) {
            contentWidget_->setGeometry(rect());
        }
    }

    void beginSlideAnimation(const QPixmap& contentSnapshot,
                             const QSize& compactPopupSize,
                             const QSize& expandedPopupSize,
                             bool expandsUpward,
                             qreal progress)
    {
        animationSnapshot_ = contentSnapshot;
        compactPopupSize_ = compactPopupSize;
        expandedPopupSize_ = expandedPopupSize;
        expandsUpward_ = expandsUpward;
        animationProgress_ = qBound<qreal>(0.0, progress, 1.0);
        update();
    }

    void setSlideProgress(qreal progress)
    {
        animationProgress_ = qBound<qreal>(0.0, progress, 1.0);
        update();
    }

    qreal slideProgress() const
    {
        return animationProgress_;
    }

    bool isSlideAnimating() const
    {
        return animationProgress_ >= 0.0 && !animationSnapshot_.isNull();
    }

    void endSlideAnimation()
    {
        animationSnapshot_ = QPixmap();
        compactPopupSize_ = QSize();
        expandedPopupSize_ = QSize();
        animationProgress_ = -1.0;
        update();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QFrame::resizeEvent(event);
        if (contentWidget_) {
            contentWidget_->setGeometry(rect());
        }
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        if (!isSlideAnimating()) {
            painter.setPen(QPen(palette().color(QPalette::Mid), 1.0));
            painter.setBrush(palette().brush(QPalette::Base));

            const QRectF frameRect =
                QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
            painter.drawRoundedRect(
                frameRect, RankedEmojiPopupRadius, RankedEmojiPopupRadius);
            return;
        }

        const qreal progress = animationProgress_;
        const qreal visibleWidth =
            compactPopupSize_.width()
            + (expandedPopupSize_.width() - compactPopupSize_.width())
                * progress;
        const qreal visibleHeight =
            compactPopupSize_.height()
            + (expandedPopupSize_.height() - compactPopupSize_.height())
                * progress;

        const QRectF visibleRect(
            (width() - visibleWidth) / 2.0,
            expandsUpward_ ? height() - visibleHeight : 0.0,
            visibleWidth,
            visibleHeight);

        painter.setPen(QPen(palette().color(QPalette::Mid), 1.0));
        painter.setBrush(palette().brush(QPalette::Base));
        painter.drawRoundedRect(
            visibleRect.adjusted(0.5, 0.5, -0.5, -0.5),
            RankedEmojiPopupRadius,
            RankedEmojiPopupRadius);

        painter.save();
        painter.setClipRect(visibleRect.adjusted(1.0, 1.0, -1.0, -1.0));

        const qreal verticalShift = expandsUpward_
            ? (expandedPopupSize_.height() - compactPopupSize_.height())
                * (1.0 - progress)
            : 0.0;
        painter.drawPixmap(
            QPointF(0.0, verticalShift),
            animationSnapshot_);
        painter.restore();
    }

private:
    QPointer<QWidget> contentWidget_;
    QPixmap animationSnapshot_;
    QSize compactPopupSize_;
    QSize expandedPopupSize_;
    qreal animationProgress_ = -1.0;
    bool expandsUpward_ = true;
};

class RankedEmojiFlowHost final : public QWidget
{
public:
    explicit RankedEmojiFlowHost(QWidget* parent = nullptr)
        : QWidget(parent)
        , flowLayout_(new FlowLayout(this, 0, RankedEmojiButtonSpacing))
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    FlowLayout* flowLayout() const
    {
        return flowLayout_;
    }

    void setFlowWidth(int width)
    {
        width = std::max(RankedEmojiButtonExtent, width);
        setFixedWidth(width);
        setFixedHeight(flowLayout_->heightForWidth(width));
    }

private:
    FlowLayout* flowLayout_ = nullptr;
};

}

struct OutgoingPostData {
	const BackendPost* postToEdit = nullptr;
	std::unique_ptr<BackendNewPollData> pollData;
    DraftEntry draft;
	QString pendingPostId;
    QString inlineRoot;
    QJsonObject metadata;
    qint64 scheduledAt = 0;
    QList<PendingAttachment> attachments;
    PostCreateService::EditRequest edit;
};

OutgoingPostCreator::OutgoingPostCreator(QWidget* parent)
    : MessageTextEditWidget(parent)
    , postToEdit(nullptr)
    , attachmentList(nullptr)
{
    auto* suggestions = completionList();
    followMenuAppearance(suggestions);
    suggestions->setMouseTracking(true);
    suggestions->setItemDelegate(new ComposerCompletionDelegate(suggestions));
    followApplicationAppearance(this, [this] {
        setPalette(composerPalette(selectionColors()));
    });
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumWidth(100);
    setContextMenuPolicy(Qt::NoContextMenu);
    setAcceptRichText(false);
    setPlaceholderText(tr("Write a message"));

    draftSaveTimer = new QTimer(this);
    draftSaveTimer->setSingleShot(true);
    draftSaveTimer->setInterval(600);
    connect(draftSaveTimer, &QTimer::timeout,
            this, &OutgoingPostCreator::savePersistentDraftNow);

    rankedEmojiHideTimer = new QTimer(this);
    rankedEmojiHideTimer->setSingleShot(true);
    rankedEmojiHideTimer->setInterval(180);
    connect(rankedEmojiHideTimer, &QTimer::timeout,
            this, [this] {
        if ((addEmojiButton && addEmojiButton->underMouse())
            || (rankedEmojiPopup && rankedEmojiPopup->underMouse())) {
            return;
        }
        hideRankedEmojiPopup();
    });

    rankedEmojiPickerDestroyTimer = new QTimer(this);
    rankedEmojiPickerDestroyTimer->setSingleShot(true);
    rankedEmojiPickerDestroyTimer->setInterval(
        EmbeddedPickerDestroyDelayMs);
    connect(rankedEmojiPickerDestroyTimer, &QTimer::timeout,
            this, &OutgoingPostCreator::destroyEmbeddedEmojiPicker);

    rankedEmojiRevealAnimation = new QVariantAnimation(this);
    rankedEmojiRevealAnimation->setDuration(EmbeddedPickerAnimationMs);
    rankedEmojiRevealAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(rankedEmojiRevealAnimation, &QVariantAnimation::valueChanged,
            this, [this](const QVariant& value) {
        auto* popup =
            static_cast<RankedEmojiPopupFrame*>(rankedEmojiPopup.data());
        if (!popup || !popup->isSlideAnimating()) {
            return;
        }
        popup->setSlideProgress(value.toReal());
    });
    connect(rankedEmojiRevealAnimation, &QVariantAnimation::finished,
            this, [this] {
        auto* popup =
            static_cast<RankedEmojiPopupFrame*>(rankedEmojiPopup.data());
        if (!popup) {
            return;
        }

        popup->endSlideAnimation();
        if (rankedEmojiContentRoot) {
            rankedEmojiContentRoot->show();
        }

        if (rankedEmojiPickerExpanded) {
            if (rankedEmojiPickerReveal) {
                rankedEmojiPickerReveal->show();
            }
            if (embeddedEmojiPicker) {
                embeddedEmojiPicker->show();
                embeddedEmojiPicker->move(0, 0);
                embeddedEmojiPicker->focusSearch();
            }
            return;
        }

        if (rankedEmojiPickerReveal) {
            rankedEmojiPickerReveal->setFixedHeight(0);
            rankedEmojiPickerReveal->hide();
        }

        const int compactWidth =
            popup->property("rankedCompactWidth").toInt();
        const int compactHeight =
            popup->property("rankedCompactHeight").toInt();
        popup->setFixedSize(
            std::max(1, compactWidth),
            std::max(1, compactHeight));
        positionRankedEmojiPopup();

        if (rankedEmojiPickerDestroyTimer && embeddedEmojiPicker) {
            rankedEmojiPickerDestroyTimer->start();
        }
    });

}

void OutgoingPostCreator::init(Account& account,
                               BackendChannel& channelInstance,
                               ChatLogWidget& chatLogWidgetInstance,
                               QBoxLayout* attachmentParentLayout,
                               QLabel& statusLabelInstance,
                               QPushButton& attachButtonInstance,
                               QPushButton& addEmojiButtonInstance,
                               QPushButton& sendButtonInstance)
{
    draftSession.bind(account.drafts(), channelInstance.id, root_id);
    conversations_ = &account.conversations();
    repository_ = &account.posts();
    outbox_ = &account.outbox();
    channel = &channelInstance;
    _emojiRegistry = &account.emojiRegistry();
    if (_emojiAddedConnection) {
        disconnect(_emojiAddedConnection);
    }
    _emojiAddedConnection = connect(
        _emojiRegistry.data(),
        &EmojiRegistry::customEmojiAdded,
        this,
        [this](const QString& name) {
            if (!rankedEmojiPopup || !rankedEmojiPopup->isVisible()
                || !_emojiRegistry || !channel
                || !ReactionUsageTracker::instance(channel->storage.serverEndpoint())
                        .topNames(RankedEmojiCapacity)
                        .contains(name)) {
                return;
            }

            QTimer::singleShot(0, this, [this] {
                if (!rankedEmojiPopup || !rankedEmojiPopup->isVisible()) {
                    return;
                }
                rebuildRankedEmojiButtons();
                positionRankedEmojiPopup();
            });
        });
	chatLogWidget = &chatLogWidgetInstance;

	attachmentParent = attachmentParentLayout;
	statusLabel = &statusLabelInstance;
	attachButton = &attachButtonInstance;
    if (addEmojiButton) {
        addEmojiButton->removeEventFilter(this);
    }
	addEmojiButton = &addEmojiButtonInstance;
    addEmojiButton->installEventFilter(this);
	sendButton = &sendButtonInstance;
    sendButton->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(sendButton, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        if (!inlineRoot.isEmpty() || !backend || !backend->postCreator().scheduledPostsAvailable() || outgoingPostData
            || scheduledEditBusy_ || (isEditingPost() && !isScheduledEditing())
            || (toPlainText().trimmed().isEmpty() && !attachmentList
                && scheduledEdit_.value(QStringLiteral("file_ids")).toArray().isEmpty())
            || toPlainText().trimmed().startsWith(QLatin1Char('/')))
            return;
        QMenu menu;
        const QPointer<OutgoingPostCreator> guard(this);
        const QPointer<Backend> origin(backend);
        const auto generation = sessionGeneration_;
        if (isScheduledEditing()) {
            auto* now = menu.addAction(tr("Send now"));
            connect(now, &QAction::triggered, this, [guard, origin, generation] {
                if (!guard || !origin || guard->backend != origin || guard->sessionGeneration_ != generation)
                    return;
                if (QMessageBox::question(guard, guard->tr("Send now"),
                        guard->tr("Send this message immediately? The scheduled copy will then be deleted."))
                    == QMessageBox::Yes && guard)
                    guard->submitScheduledEdit(0, true);
            });
            menu.addSeparator();
        }
        PostTimeMenu::populate(menu, true, this, [guard, origin, generation](QDateTime when) {
            if (guard && origin && guard->backend == origin && guard->sessionGeneration_ == generation)
                guard->submitComposer(when.toMSecsSinceEpoch());
        });
        menu.exec(sendButton->mapToGlobal(position));
    });
#ifdef MATTERLEAST_VOICE_RECORDING
    sendButton->installEventFilter(this);
    if (!voiceRecorder_) {
        voiceRecorder_ = new VoiceMessageRecorder(this);
        connect(voiceRecorder_, &VoiceMessageRecorder::elapsedChanged,
                this, [this](qint64 elapsedMs) {
            if (voiceRecorder_->active()) {
                const QString hint = voiceReleaseOutside_
                    ? tr("🔴 %1 · Release to discard")
                    : tr("🔴 %1 · Release to send · Drag away to cancel");
                setPlaceholderText(hint.arg(
                    VoiceRecordingPolicy::elapsedLabel(elapsedMs)));
            }
        });
        connect(voiceRecorder_, &VoiceMessageRecorder::completed,
                this, [this](const QString& path, const QString& error) {
            voicePointerHeld_ = false;
            voiceReleaseOutside_ = false;
            setPlaceholderText(voiceOriginalPlaceholder_);
            setReadOnly(false);
            updateSendButtonState();
            if (!error.isEmpty()) {
                showVoiceRecordingError(error);
                return;
            }
            if (path.isEmpty()) {
                return; // Cancelled recording.
            }
            QStringList files {path};
            createAttachmentList(files);
            sendPostButtonAction();
        });
    }
#endif

	connect(this, &MessageTextEditWidget::escapePressed, this, [this] {
#ifdef MATTERLEAST_VOICE_RECORDING
        if (voiceRecorder_ && voiceRecorder_->active()) {
            finishVoiceRecording(false);
            return;
        }
#endif
		if (outgoingPostData) {
			return;
		}
        if (isScheduledEditing()) {
            cancelScheduledEdit();
            return;
        }
        if (isEditingPost()) {
            cancelPostEdit();
            return;
        }
		if (!property(PostProps::ReplyToPostId).toString().isEmpty()) {
			setProperty(PostProps::ReplyToPostId, QString());
			return;
		}
        // In idle composition Escape switches to reading mode. Text,
        // attachments and draft state remain untouched.
        if (chatLogWidget) chatLogWidget->setFocus(Qt::OtherFocusReason);
	});

	connect(this, &MessageTextEditWidget::upArrowPressed,
	        &chatLogWidgetInstance, &ChatLogWidget::editLastOwnPost);

	connect(this, &QTextEdit::textChanged,
	        this, &OutgoingPostCreator::updateSendButtonState);
    connect(this, &QTextEdit::textChanged,
            this, &OutgoingPostCreator::schedulePersistentDraftSave);

	connect(sendButton, &QPushButton::clicked,
	        this, &OutgoingPostCreator::sendPostButtonAction);
	connect(this, &MessageTextEditWidget::enterPressed,
	        this, &OutgoingPostCreator::sendPostButtonAction);
	// ChatArea may turn the paperclip into a menu button. Keep the legacy
	// direct-file behavior only for callers that provide a plain button.
	if (!attachButton->menu()) {
		connect(attachButton, &QPushButton::clicked,
		        this, &OutgoingPostCreator::onAttachButtonClick);
	}

	connect(addEmojiButton, &QPushButton::clicked,
            this, &OutgoingPostCreator::toggleEmbeddedEmojiPicker);

    setEditingVisual(false);
    connect(&account, &Account::sessionChanged, this, &OutgoingPostCreator::bindSession);
    bindSession(account.backend());
    updateSendButtonState();
}

void OutgoingPostCreator::checkPostingPermission()
{
    if (!backend || !channel || !channel->team || checkingPermission_
        || !backend->getStorage().loginUser || backend->getLoginUser().roles.join(QLatin1Char(' ')).trimmed().isEmpty()
        || QDateTime::currentMSecsSinceEpoch() < nextPermissionCheck_) return;

    checkingPermission_ = true;
    updateSendButtonState();
    QPointer<OutgoingPostCreator> guard(this);
    const auto generation = sessionGeneration_;
    backend->checkPostingPermission(*channel, [guard, generation](Backend::PostingPermission result) {
        if (!guard || guard->sessionGeneration_ != generation) return;
        guard->checkingPermission_ = false;
        guard->postingDenied_ = result == Backend::PostingPermission::Denied;
        // Avoid repeating membership requests on rapid tab switches.
        guard->nextPermissionCheck_ = QDateTime::currentMSecsSinceEpoch() + 60000;
        guard->updateSendButtonState();
    });
}

void OutgoingPostCreator::bindSession(Backend* session)
{
    if (backend == session && (session || !sessionEndingConnection_)) return;
    ++sessionGeneration_;
    nextPermissionCheck_ = 0;
    checkingPermission_ = false;
    postingDenied_ = false;
    disconnect(uploadConnection_);
    disconnect(sessionEndingConnection_);
    disconnect(sessionDestroyedConnection_);
    uploadConnection_ = {};
    sessionEndingConnection_ = {};
    sessionDestroyedConnection_ = {};
    backend = session;
    if (isScheduledEditing()) {
        scheduledEditBusy_ = false;
        setReadOnly(false);
        cancelScheduledEdit();
    }
    if (embeddedEmojiPicker)
        embeddedEmojiPicker->setContext(_emojiRegistry.data(), session);
    if (!session) {
        // The outbox owns ordinary sends. Only edits/polls can be waiting in
        // this editor; preserve their exact retry snapshot on interruption.
        if (outgoingPostData && outgoingPostData->scheduledAt)
            failBeforeAdmission(tr("Scheduling not confirmed. Check Scheduled after reconnect."));
        else if (outgoingPostData)
            failSend(tr("Connection interrupted · retry after reconnect"));
        updateSendButtonState();
        return;
    }
    sessionEndingConnection_ = connect(session, &Backend::sessionEnding, this,
                                      [this] { bindSession(nullptr); });
    sessionDestroyedConnection_ = connect(session, &QObject::destroyed, this,
                                         [this] { bindSession(nullptr); });
    auto& uploads = AttachmentUploadService::instance(*session);
    uploadConnection_ = connect(&uploads, &AttachmentUploadService::changed, this,
        [this](const QString& uploadId) {
            if (!attachmentList) return;
            for (const auto& item : attachmentList->attachments()) {
                if (item.id == uploadId) {
                    if (backend) {
                        const auto* upload = backend->attachmentUploads().upload(uploadId);
                        if (upload && upload->state == AttachmentUploadState::Failed)
                            setStatusLabelText(upload->error);
                    }
                    updateSendButtonState();
                    return;
                }
            }
        });
    if (isVisible()) checkPostingPermission();
    // Local files in the unsent draft retain their IDs. Re-stage only files
    // not handed to an in-flight edit/poll operation.
    if (attachmentList && !outgoingPostData) {
        for (const auto& item : attachmentList->attachments())
            startAttachmentUpload(item.id, item.path);
    }
    updateSendButtonState();
}

OutgoingPostCreator::~OutgoingPostCreator()
{
#ifdef MATTERLEAST_VOICE_RECORDING
    if (voiceRecorder_ && voiceRecorder_->active()) {
        voiceRecorder_->finish(false);
    }
#endif
    destroyRankedEmojiPopup();
    releaseComposerAttachmentUploads();
    flushPersistentDraft();
}

void OutgoingPostCreator::setStatusLabelText(const QString& string)
{
	// Transient send/upload state belongs in the fixed attach-action slot. This
	// keeps the editor geometry stable instead of inserting variable-width text
	// to its left. Editing mode remains a persistent textual state and therefore
	// continues to use composerStatusLabel.
	if (attachButton && string.isEmpty()) {
		attachButton->setProperty(ComposerBusyTextProperty, QString());
		attachButton->setToolTip(tr("Add"));
	}

	if (attachButton && outgoingPostData && !string.isEmpty()) {
		attachButton->setProperty(ComposerBusyTextProperty, string);
		attachButton->setToolTip(string);
		return;
	}

	if (statusLabel) {
		statusLabel->setText(string);
	}
}

void OutgoingPostCreator::onAttachButtonClick()
{
	QStringList files = QFileDialog::getOpenFileNames(this, "Select File(s) to attach");
	if (files.empty()) {
		return;
	}
    attachFiles(files);
}

bool OutgoingPostCreator::beginScheduledEdit(const QJsonObject& post)
{
    if (!inlineRoot.isEmpty() || !backend || !channel || outgoingPostData || isEditingPost()
        || !backend->postCreator().scheduledPostsAvailable()
        || post.value(QStringLiteral("id")).toString().isEmpty()
        || post.value(QStringLiteral("channel_id")).toString() != channel->id
        || post.value(QStringLiteral("root_id")).toString() != root_id
        || !channel->storage.loginUser
        || post.value(QStringLiteral("user_id")).toString() != channel->storage.loginUser->id)
        return false;
#ifdef MATTERLEAST_VOICE_RECORDING
    if (voiceRecorder_ && (voiceRecorder_->active() || voiceRecorder_->finishing()))
        return false;
#endif
    flushPersistentDraft();
    scheduledPreviousDraftKey_ = draftSession.key();
    scheduledEdit_ = post;
    suppressDraftPersistence = true;
    releaseComposerAttachmentUploads();
    if (attachmentList) {
        attachmentParent->removeWidget(attachmentList);
        delete attachmentList;
        attachmentList = nullptr;
    }
    setProperty(PostProps::ReplyToPostId, QString());
    setMessageText(post.value(QStringLiteral("message")).toString());
    suppressDraftPersistence = false;
    setEditingVisual(true);
    emit scheduledEditChanged();
    setFocus();
    moveCursor(QTextCursor::End);
    return true;
}

QDateTime OutgoingPostCreator::scheduledEditTime() const
{
    return isScheduledEditing() ? QDateTime::fromMSecsSinceEpoch(
        qint64(scheduledEdit_.value(QStringLiteral("scheduled_at")).toDouble())) : QDateTime{};
}

void OutgoingPostCreator::cancelScheduledEdit()
{
    if (!isScheduledEditing() || scheduledEditBusy_) return;
    suppressDraftPersistence = true;
    clear();
    scheduledEdit_ = {};
    const auto previous = std::exchange(scheduledPreviousDraftKey_, QString());
    setEditingVisual(false);
    suppressDraftPersistence = false;
    emit scheduledEditChanged();
    restorePersistentDraft(previous);
}

void OutgoingPostCreator::submitScheduledEdit(qint64 time, bool sendNow)
{
    if (!isScheduledEditing() || scheduledEditBusy_ || !backend) return;
    const auto post = scheduledEdit_;
    const auto message = messageText();
    if (!time) time = scheduledEditTime().toMSecsSinceEpoch();
    const auto generation = sessionGeneration_;
    const QPointer<OutgoingPostCreator> guard(this);
    scheduledEditBusy_ = true;
    setReadOnly(true);
    updateSendButtonState();
    const auto done = [guard, generation](bool success, const QString& error) {
        if (!guard || guard->sessionGeneration_ != generation) return;
        guard->scheduledEditBusy_ = false;
        guard->setReadOnly(false);
        if (success) guard->cancelScheduledEdit();
        if (guard && !error.isEmpty())
            QMessageBox::warning(guard, guard->tr("Scheduled message"), error);
        if (guard) guard->updateSendButtonState();
    };
    if (sendNow)
        backend->postCreator().sendScheduledPostNow(post, message, done);
    else
        backend->postCreator().updateScheduledPost(post, message, time, done);
}

void OutgoingPostCreator::postEditInitiated(BackendPost& post)
{
	if (!inlineRoot.isEmpty() || !repository_ || isCreatingPost() || isScheduledEditing()) {
		qDebug() << "Post edit unavailable or already creating post";
		emit postEditFinished();
		return;
	}

    flushPersistentDraft();

	// Editing and quoted reply are mutually exclusive composer modes. Keep the
	// interoperability blockquote out of the editor; it is restored on send.
    suppressDraftPersistence = true;
	setProperty(PostProps::ReplyToPostId, QString());
	postToEdit = &post;
	editResidencyLease = repository_->leasePost(post);
	setMessageText(QuotedReplyFormat::stripFallback(post.message));
    suppressDraftPersistence = false;
	focusForTyping();
	moveCursor(QTextCursor::End);
	setEditingVisual(true);
	updateSendButtonState();
}

void OutgoingPostCreator::cancelPostEdit()
{
    // Once an edit has been submitted, keep the immutable request data until
    // the HTTP transaction succeeds or the user explicitly retries it.
    if (!postToEdit || outgoingPostData) {
        return;
    }

    suppressDraftPersistence = true;
    clear();
    postToEdit = nullptr;
    editResidencyLease.reset();
    setEditingVisual(false);
    suppressDraftPersistence = false;
    emit postEditFinished();
    restorePersistentDraft();
}

void OutgoingPostCreator::setEditingVisual(bool editing)
{
	setProperty(EditingPostProperty, editing);
	if (!statusLabel) {
		return;
	}

	if (editing) {
		setPlaceholderText(tr("Editing message"));
		statusLabel->setText(tr("Editing message · Esc to cancel"));
		statusLabel->setStyleSheet(QStringLiteral("font-weight: 600;"));
	} else {
		setPlaceholderText(tr("Write a message"));
		statusLabel->setStyleSheet(QString());
		if (!outgoingPostData) {
			statusLabel->clear();
		}
	}

	updateSendButtonState();
}

bool OutgoingPostCreator::isRecordingVoiceMessage() const
{
#ifdef MATTERLEAST_VOICE_RECORDING
    return voiceRecorder_ && voiceRecorder_->active();
#else
    return false;
#endif
}

bool OutgoingPostCreator::isEditingPost() const
{
	return isScheduledEditing() || postToEdit
		|| (outgoingPostData && outgoingPostData->postToEdit);
}

void OutgoingPostCreator::sendPostButtonAction()
{
    submitComposer();
}

void OutgoingPostCreator::submitComposer(qint64 scheduledAt)
{
    if (!inlineRoot.isEmpty() && (scheduledAt || postToEdit || isScheduledEditing())) {
        QMessageBox::warning(this, tr("Reply in thread"), tr("Cancel the thread reply before editing or scheduling."));
        return;
    }
    if (isScheduledEditing()) {
        submitScheduledEdit(scheduledAt);
        return;
    }
    if (!isEditingPost() && (postingDenied_ || checkingPermission_)) return;
    // Sending still requires a session. Leave the draft and any retry
    // snapshot intact when the transport is absent.
    if (!backend || !channel) {
        setStatusLabelText(tr("Account is disconnected"));
        return;
    }
#ifdef MATTERLEAST_VOICE_RECORDING
    if (voiceRecorder_ && (voiceRecorder_->active() || voiceRecorder_->finishing())) {
        return;
    }
#endif
    if (scheduledAt && (outgoingPostData || postToEdit
        || !backend->postCreator().scheduledPostsAvailable() || scheduledAt <= QDateTime::currentMSecsSinceEpoch()
        || toPlainText().trimmed().startsWith(QLatin1Char('/')))) {
        return;
    }
	if (outgoingPostData) {
		if (!sendFailed) {
			qCInfo(lcUploadTrace)
                << "COMPOSER_SEND_IGNORED reason=already-sending";
			return;
		}

		// Keep exactly the same request body and pending_post_id across a retry.
		// Mattermost deduplicates create requests by pending_post_id, so this is
		// safe even when the previous HTTP result was ambiguous.
		sendFailed = false;
		setReadOnly(true);
		setSendActivityText();
		updateSendButtonState();
		prepareAndSendPost();
		return;
	}

	const QString message = messageText();
    const auto lengthError = PostLengthPolicy::deliveryError(message, maxPostSize());
    if (!lengthError.isEmpty() && LocalAttachmentMarkdown::imageReferences(message).isEmpty()) {
        setStatusLabelText(lengthError);
        return;
    }
	if ((postToEdit ? message.isEmpty() : message.trimmed().isEmpty()) && !attachmentList) {
		return;
	}

    if (isEditingPost() && hasAttachmentUploadsInProgress()) {
        qCInfo(lcUploadTrace)
            << "COMPOSER_SEND_IGNORED reason=edit-attachment-upload-in-progress";
        updateSendButtonState();
        return;
    }

	const QString replyToPostId = property(PostProps::ReplyToPostId).toString();
	if (message.startsWith("/poll")) {
        if (attachmentList) {
            setStatusLabelText(tr("Remove attachments before creating a poll"));
            return;
        }
		if (!replyToPostId.isEmpty()) {
			QMessageBox::warning(this, tr("Cannot quote poll"),
			                     tr("Polls cannot be sent as quoted replies. Cancel the reply first."),
			                     QMessageBox::Ok);
			return;
		}
		if (postToEdit) {
			QMessageBox::warning(this, "Error",
			                     "Cannot replace a non-poll message with a poll. Either delete the post or add the poll as a new post",
			                     QMessageBox::Ok);
			return;
		}

		const auto initialPollData = PostCreateService::parsePollCommand(
            message, inlineRoot.isEmpty() ? root_id : inlineRoot, pollCommandTeamId());

		auto* pollDialog = new NewPollDialog(this, initialPollData);
		QPointer<NewPollDialog> pollDialogGuard(pollDialog);
		connect(pollDialog, &QDialog::accepted, this, [this, pollDialogGuard, message, target = inlineRoot] {
            if (target != inlineRoot) return;
			if (!pollDialogGuard || !backend || outgoingPostData || postToEdit
                || attachmentList || !property(PostProps::ReplyToPostId).toString().isEmpty()
                || (!messageText().isEmpty() && messageText() != message)) {
				return;
			}
			outgoingPostData = std::make_unique<OutgoingPostData>();
			outgoingPostData->pollData =
				std::make_unique<BackendNewPollData>(pollDialogGuard->getData());
			startSendPostSequence();
		});
		pollDialog->show();
		return;
	}

    if (!postToEdit && !channel->storage.loginUser) {
        setStatusLabelText(tr("Account is disconnected"));
        return;
    }

	outgoingPostData = std::make_unique<OutgoingPostData>();
    outgoingPostData->inlineRoot = inlineRoot;
    outgoingPostData->scheduledAt = scheduledAt;
    if (scheduledAt) {
        const QPointer<OutgoingPostCreator> guard(this);
        const auto generation = sessionGeneration_;
        if (draftSaveTimer) draftSaveTimer->stop();
        savePersistentDraftNow();
        if (!guard || !backend || !channel || !outgoingPostData || sessionGeneration_ != generation)
            return;
    }
    outgoingPostData->draft = draftSession.snapshot();
    outgoingPostData->draft.message = message;
	outgoingPostData->postToEdit = postToEdit;
    if (outgoingPostData->postToEdit) {
        outgoingPostData->edit = PostCreateService::captureEdit(*postToEdit, message);
    } else {
        outgoingPostData->draft.replyToPostId = replyToPostId;
        if (root_id.isEmpty())
            outgoingPostData->metadata = currentPostMetadata();
        outgoingPostData->pendingPostId = outbox_ ? outbox_->newPendingPostId() : QString();
    }
    postToEdit = nullptr;

    if (attachmentList) {
        const auto& uploads = AttachmentUploadService::instance(*backend);
        for (const auto& item : attachmentList->attachments()) {
            const auto* upload = uploads.upload(item.id);
            const QString fileId = upload && upload->channelId == channel->id
                && upload->path == item.path && upload->state == AttachmentUploadState::Ready
                ? upload->fileId : QString();
            outgoingPostData->attachments.push_back({item.id, item.path, fileId});
        }
        attachmentList->setDisableInput(true);
    }

	startSendPostSequence();
}

void OutgoingPostCreator::startSendPostSequence()
{
	sendFailed = false;

    // Ordinary messages become outbox operations immediately. PendingPostService
    // owns any still-running attachment uploads and the eventual post create,
    // so the editor can be cleared without waiting for upload completion.
    if (outgoingPostData && !outgoingPostData->postToEdit
        && !outgoingPostData->pollData && !outgoingPostData->scheduledAt) {
        sendPost();
        return;
    }

	setReadOnly(true);
	updateSendButtonState();
	setSendActivityText();
	prepareAndSendPost();
}

void OutgoingPostCreator::setSendActivityText()
{
	if (!outgoingPostData) {
		return;
	}

	QString activityText;
    qsizetype remainingUploads = 0;
    for (const auto& attachment : outgoingPostData->attachments) {
        if (attachment.fileId.isEmpty()) {
            ++remainingUploads;
        }
    }

	if (remainingUploads > 0) {
		activityText = remainingUploads == 1
			? tr("Uploading attachment…") : tr("Uploading attachments…");
	} else if (outgoingPostData->postToEdit) {
		activityText = tr("Saving edited message…");
	} else if (outgoingPostData->pollData) {
		activityText = tr("Sending poll…");
    } else if (outgoingPostData->scheduledAt) {
        activityText = tr("Scheduling message…");
	} else {
		activityText = tr("Sending message…");
	}
	setStatusLabelText(activityText);
}

void OutgoingPostCreator::prepareAndSendPost()
{
    if (!outgoingPostData)
        return;
    if (!backend || !channel) {
        failSend();
        return;
    }
    if (!outgoingPostData->postToEdit || outgoingPostData->attachments.isEmpty()) {
        sendPost();
        return;
    }
    QPointer<OutgoingPostCreator> guard(this);
    const auto generation = sessionGeneration_;
    backend->attachmentUploads().resolveBatch(*channel, outgoingPostData->attachments, *this,
        [guard, generation](QList<PendingAttachment> attachments, const QString& error) {
            if (!guard || guard->sessionGeneration_ != generation || !guard->outgoingPostData)
                return;
            guard->outgoingPostData->attachments = std::move(attachments);
            if (!error.isEmpty()) {
                guard->failBeforeAdmission(guard->tr("Attachment upload failed: %1 · click Send to retry").arg(error));
                return;
            }
            guard->setSendActivityText();
            guard->sendPost();
        });
}

void OutgoingPostCreator::sendPost()
{
    if (!outgoingPostData)
        return;
    if (!backend || !channel) {
        failSend();
        return;
    }
    QPointer<OutgoingPostCreator> guard(this);
    const auto generation = sessionGeneration_;
    if (outgoingPostData->scheduledAt) {
        const auto* sending = outgoingPostData.get();
        const bool admitted = draftSession.schedule(backend->postCreator(), *channel, sending->draft,
            sending->attachments, sending->scheduledAt, sending->metadata,
            [guard, generation](bool success, const QString& error) {
                if (!guard || guard->sessionGeneration_ != generation || !guard->outgoingPostData)
                    return;
                if (!success) {
                    guard->failBeforeAdmission(error);
                    return;
                }
                guard->resetMessagePriority();
                guard->finishSend();
                // The server-backed scheduled count is the visible confirmation.
            });
        if (!admitted && guard && outgoingPostData.get() == sending)
            failBeforeAdmission(tr("Scheduling is unavailable. Draft retained."));
        return;
    }
    if (outgoingPostData->postToEdit) {
        auto request = outgoingPostData->edit;
        QList<QString> added;
        for (const auto& attachment : outgoingPostData->attachments)
            added.push_back(attachment.fileId);
        QString error;
        if (!request.appendFiles(added, error)) {
            failBeforeAdmission(error);
            return;
        }
        error = PostLengthPolicy::deliveryError(request.wireMessage, maxPostSize());
        if (!error.isEmpty()) {
            failBeforeAdmission(error);
            return;
        }
        backend->postCreator().editPost(request, [guard, generation](BackendPost* post) {
                if (!guard || guard->sessionGeneration_ != generation)
                    return;
                if (post)
                    guard->finishSend(post->id);
                else
                    guard->failSend();
            });
    } else if (outgoingPostData->pollData) {
        backend->postCreator().submitPoll(*channel, *outgoingPostData->pollData,
            [guard, generation](bool success) {
                if (!guard || guard->sessionGeneration_ != generation)
                    return;
                if (success) {
                    const auto target = guard->outgoingPostData->pollData->rootId;
                    guard->finishSend();
                    if (guard && !target.isEmpty()) emit guard->inlineReplySent(target);
                } else {
                    guard->failSend();
                }
            });
    } else {
        if (!outbox_) {
            failBeforeAdmission(tr("Message could not be queued. Draft retained."));
            return;
        }
        const auto* sending = outgoingPostData.get();
        const auto submitted = draftSession.submit(*outbox_, *channel, sending->draft,
            sending->attachments, sending->pendingPostId, sending->metadata, sending->inlineRoot);
        if (!guard || outgoingPostData.get() != sending)
            return;
        if (!submitted.accepted()) {
            failBeforeAdmission(submitted.error);
            return;
        }
        // The durable outbox owns upload/retry/correlation after admission.
        if (outgoingPostData->draft.rootId.isEmpty())
            resetMessagePriority();
        const QString target = sending->inlineRoot;
        finishSend(submitted.pendingId);
        if (guard && !target.isEmpty()) emit inlineReplySent(target);
    }
}

bool OutgoingPostCreator::hasLocalFileUrls(const QMimeData* source)
{
    if (!source || !source->hasUrls())
        return false;
    const auto urls = source->urls();
    return std::any_of(urls.cbegin(), urls.cend(), [](const QUrl& url) {
        return url.isLocalFile();
    });
}

int OutgoingPostCreator::maxPostSize() const
{
    return conversations_ ? conversations_->maxPostSize() : PostLengthPolicy::FallbackMaxPostSize;
}

bool OutgoingPostCreator::canAttachMimeFiles() const
{
    return attachmentParent && !isReadOnly() && !outgoingPostData
        && !isScheduledEditing();
}

bool OutgoingPostCreator::attachDroppedFiles(const QMimeData* source)
{
    if (!canAttachMimeFiles() || !source)
        return false;
    if (!hasLocalFileUrls(source)) {
        if (!source->hasImage()) return false;
        insertFromMimeData(source);
        return true;
    }

    QStringList files;
    const auto urls = source->urls();
    for (const auto& url : urls) {
        if (!url.isLocalFile())
            continue;
        const QFileInfo file(url.toLocalFile());
        if (file.isFile() && file.isReadable())
            files.append(file.absoluteFilePath());
    }
    if (files.isEmpty())
        return false;

    attachFiles(files);
    return true;
}

void OutgoingPostCreator::onDragEnterEvent(QDragEnterEvent* event)
{
    if ((hasLocalFileUrls(event->mimeData()) || event->mimeData()->hasImage()) && canAttachMimeFiles()
        && (event->possibleActions() & Qt::CopyAction)) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void OutgoingPostCreator::onDragMoveEvent(QDragMoveEvent* event)
{
    if ((hasLocalFileUrls(event->mimeData()) || event->mimeData()->hasImage()) && canAttachMimeFiles()
        && (event->possibleActions() & Qt::CopyAction)) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void OutgoingPostCreator::onDropEvent(QDropEvent* event)
{
    if ((event->possibleActions() & Qt::CopyAction)
        && attachDroppedFiles(event->mimeData())) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

// QTextEdit owns the viewport drop target. Local file URLs must bypass its
// default text insertion; normal text and remote URLs retain editor behaviour.
void OutgoingPostCreator::dragEnterEvent(QDragEnterEvent* event)
{
    if (hasLocalFileUrls(event->mimeData()) || event->mimeData()->hasImage())
        onDragEnterEvent(event);
    else
        MessageTextEditWidget::dragEnterEvent(event);
}

void OutgoingPostCreator::dragMoveEvent(QDragMoveEvent* event)
{
    if (hasLocalFileUrls(event->mimeData()) || event->mimeData()->hasImage())
        onDragMoveEvent(event);
    else
        MessageTextEditWidget::dragMoveEvent(event);
}

void OutgoingPostCreator::dropEvent(QDropEvent* event)
{
    if (hasLocalFileUrls(event->mimeData()) || event->mimeData()->hasImage())
        onDropEvent(event);
    else
        MessageTextEditWidget::dropEvent(event);
}

void OutgoingPostCreator::finishSend(const QString& confirmedPostId)
{
	if (!outgoingPostData) {
		return;
	}

	const bool wasEdit = outgoingPostData->postToEdit != nullptr;
	const bool wasPoll = outgoingPostData->pollData != nullptr;
    const bool wasScheduled = outgoingPostData->scheduledAt != 0;
    const bool wasRecovered = draftSession.recovered();
	if (wasEdit) {
		emit postEditFinished();
	}

	qCInfo(lcUploadTrace).nospace()
        << "COMPOSER_SEND_FINISH postId=" << confirmedPostId;

    if (wasEdit || wasScheduled) {
        releaseComposerAttachmentUploads();
        // A concurrently updated draft may still reference a scheduled upload.
        // Leave scheduled local files to the existing orphan-file cleanup.
        if (wasEdit)
            for (const auto& attachment : outgoingPostData->attachments)
                AttachmentUploadService::removeManagedLocalFile(attachment.path);
    }
    // Ordinary sends transfer generated files to the durable outbox; it
    // releases them only after confirmation/cancellation is persisted.
	outgoingPostData.reset();
	editResidencyLease.reset();
	sendFailed = false;

    if (wasPoll && draftSession.active() && channel) {
        discardPersistentDraft();
    } else if (!wasEdit) {
        // Ordinary messages consumed their exact draft during outbox admission.
        if (draftSaveTimer)
            draftSaveTimer->stop();
        draftSession.selectOrdinary();
    }

    suppressDraftPersistence = true;
	setProperty(PostProps::ReplyToPostId, QString());

	if (attachmentList) {
		delete attachmentList;
		attachmentList = nullptr;
	}

	clear();
	setReadOnly(false);
	setEditingVisual(false);
    suppressDraftPersistence = false;
	setStatusLabelText(QString());
	updateSendButtonState();

    const auto remaining = draftSession.snapshot();
    if (wasEdit || wasRecovered || !remaining.message.isEmpty()
        || !remaining.attachmentPaths.isEmpty() || !remaining.replyToPostId.isEmpty()) {
        // A synchronous outbox observer can have written a newer draft.
        restorePersistentDraft();
    }

	if (!wasEdit && !wasPoll && !confirmedPostId.isEmpty() && chatLogWidget) {
		chatLogWidget->followOwnPost(confirmedPostId);
	}
}

void OutgoingPostCreator::failBeforeAdmission(const QString& statusText)
{
    if (!outgoingPostData) {
        return;
    }

    // No ambiguous post mutation or durable handoff occurred. Keep the
    // editor usable so stale snapshots and invalid attachments can be corrected.
    const BackendPost* editingPost = outgoingPostData->postToEdit;
    outgoingPostData.reset();
    postToEdit = editingPost;
    sendFailed = false;

    setReadOnly(false);
    if (attachmentList) {
        attachmentList->setDisableInput(false);
    }
    if (attachButton) {
        attachButton->setProperty(ComposerBusyTextProperty, QString());
        attachButton->setToolTip(tr("Add"));
    }

    setStatusLabelText(statusText);
    updateSendButtonState();
    setFocus();
}

void OutgoingPostCreator::failSend(const QString& statusText)
{
	if (!outgoingPostData) {
		return;
	}

	sendFailed = true;
	setReadOnly(true);
    if (!statusText.isEmpty()) {
        setStatusLabelText(statusText);
	} else if (outgoingPostData->postToEdit) {
		setStatusLabelText(tr("Save failed · click Send to retry"));
	} else if (outgoingPostData->pollData) {
		setStatusLabelText(tr("Poll send failed · click Send to retry"));
	} else {
		setStatusLabelText(tr("Send failed · click Send to retry"));
	}
	updateSendButtonState();
}

QList<OutgoingAttachmentItem> OutgoingPostCreator::previewAttachments() const
{
    return attachmentList ? attachmentList->attachments()
                          : QList<OutgoingAttachmentItem>{};
}

void OutgoingPostCreator::createAttachmentList(QStringList& files)
{
    if (isScheduledEditing()) return;
	if (!attachmentList) {
		attachmentList = new OutgoingAttachmentList(this);
		attachmentParent->insertWidget(0, attachmentList);
        followApplicationAppearance(attachmentList, [list = attachmentList] {
            QPalette colors;
            const auto ink = selectionColors().composerText;
            if (ink.isValid()) {
                colors.setColor(QPalette::Text, ink);
                colors.setColor(QPalette::WindowText, ink);
            }
            list->setPalette(colors);
        });

        connect(attachmentList,
                &OutgoingAttachmentList::fileAdded,
                this,
                [this](const QString& itemId, const QString& path) {
                    qCInfo(lcUploadTrace).nospace()
                        << "COMPOSER_ATTACHMENT_ADDED itemId=" << itemId
                        << " file=" << path;
                    startAttachmentUpload(itemId, path);
                    if (!suppressDraftPersistence) {
                        syncInlineImageAttachmentReferences();
                    }
                    schedulePersistentDraftSave();
                    emit previewAttachmentsChanged();
                });
        connect(attachmentList,
                &OutgoingAttachmentList::fileRemoved,
                this,
                [this](const QString& itemId, const QString& path) {
                    qCInfo(lcUploadTrace).nospace()
                        << "COMPOSER_ATTACHMENT_REMOVED itemId=" << itemId
                        << " file=" << path;
                    if (backend) {
                        AttachmentUploadService::instance(*backend).release(itemId);
                    }
                    syncInlineImageAttachmentReferences(itemId);
                    // The persisted draft may still reference this path until
                    // autosave succeeds. Never unlink it before that boundary.
                    schedulePersistentDraftSave();
                    updateSendButtonState();
                    emit previewAttachmentsChanged();
                });
		connect(attachmentList, &OutgoingAttachmentList::deleted, this, [this] {
			attachmentParent->removeWidget(attachmentList);
			delete attachmentList;
			attachmentList = nullptr;
			updateSendButtonState();
            emit previewAttachmentsChanged();
		});
	}

	for (auto& filename : files) {
		attachmentList->addFile(filename);
	}
    updateSendButtonState();
}

void OutgoingPostCreator::startAttachmentUpload(const QString& itemId,
                                                const QString& path)
{
    if (!backend || !channel || itemId.isEmpty() || path.isEmpty()) {
        return;
    }

    qCInfo(lcUploadTrace).nospace()
        << "COMPOSER_UPLOAD_STAGE itemId=" << itemId
        << " channel=" << channel->id
        << " file=" << path;

    AttachmentUploadService::instance(*backend).stage(
        *channel, path, itemId);
    updateSendButtonState();
}

bool OutgoingPostCreator::hasAttachmentUploadsInProgress() const
{
    if (!backend || !attachmentList) {
        return false;
    }

    const auto& uploads = AttachmentUploadService::instance(*backend);
    for (const OutgoingAttachmentItem& item : attachmentList->attachments()) {
        const AttachmentUpload* upload = uploads.upload(item.id);
        if (upload && upload->state == AttachmentUploadState::Uploading) {
            return true;
        }
    }
    return false;
}

bool OutgoingPostCreator::hasAttachmentUploadFailures() const
{
    if (!backend || !attachmentList) {
        return false;
    }

    const auto& uploads = AttachmentUploadService::instance(*backend);
    for (const OutgoingAttachmentItem& item : attachmentList->attachments()) {
        const AttachmentUpload* upload = uploads.upload(item.id);
        if (upload && upload->state == AttachmentUploadState::Failed) {
            return true;
        }
    }
    return false;
}

void OutgoingPostCreator::releaseComposerAttachmentUploads()
{
    if (!backend || !attachmentList) {
        return;
    }

    auto& uploads = AttachmentUploadService::instance(*backend);
    for (const OutgoingAttachmentItem& item : attachmentList->attachments()) {
        uploads.release(item.id);
    }
}

void OutgoingPostCreator::updateSendButtonState()
{
	if (!sendButton || !attachButton) {
		return;
	}

	const bool editing = isEditingPost();
#ifdef MATTERLEAST_VOICE_RECORDING
    const bool recording = voiceRecorder_ && voiceRecorder_->active();
    const bool finishingVoice = voiceRecorder_ && voiceRecorder_->finishing();
    const bool offerVoice = canOfferVoiceRecording();
    sendButton->setText(recording ? QStringLiteral("●")
        : offerVoice ? QStringLiteral("🎙")
                     : editing ? QStringLiteral("✓") : QStringLiteral("➤"));
    sendButton->setAccessibleName(recording ? tr("Recording voice message")
        : offerVoice ? tr("Record voice message")
                     : editing ? tr("Save edited message") : tr("Send"));
    // Reuse the owner-drawn palette-aware icon rendering, not a color emoji
    // or a platform-specific icon theme.
    const QString iconResource = offerVoice
        ? QStringLiteral(":/icons/voice-microphone") : QString();
    if (sendButton->property(ThemeIconResourceProperty).toString() != iconResource) {
        sendButton->setProperty(ThemeIconResourceProperty, iconResource);
    }
#else
	sendButton->setText(editing ? QStringLiteral("✓") : QStringLiteral("➤"));
	sendButton->setAccessibleName(editing ? tr("Save edited message") : tr("Send"));
#endif

	bool sendButtonEnabled = true;
	QString tooltipText;

	if (outgoingPostData) {
		if (sendFailed) {
			if (editing) {
				tooltipText = tr("Retry saving edited message");
			} else if (outgoingPostData->pollData) {
				tooltipText = tr("Retry sending poll");
			} else {
				tooltipText = tr("Retry sending message");
			}
		} else {
			sendButtonEnabled = false;
			tooltipText = editing ? tr("Saving edited message") : tr("Waiting for server response");
		}
    } else if (isEditingPost() && hasAttachmentUploadsInProgress()) {
        sendButtonEnabled = false;
        tooltipText = tr("Uploading attachments…");
	} else if (!isCreatingPost()) {
		sendButtonEnabled = false;
		tooltipText = tr("Cannot send empty message");
    } else if (hasAttachmentUploadsInProgress()) {
        tooltipText = tr("Send · attachment upload will continue in outbox");
    } else if (hasAttachmentUploadFailures()) {
        tooltipText = tr("Send · failed attachment upload can be retried from outbox");
	} else if (editing) {
		tooltipText = tr("Save edited message · Esc to cancel");
	} else {
		tooltipText = tr("Send");
	}

#ifdef MATTERLEAST_VOICE_RECORDING
    if (recording || finishingVoice) {
        // The recorder owns the transport until its encoder closes the file.
        sendButtonEnabled = recording;
        tooltipText = finishingVoice
            ? tr("Finalizing voice message…")
            : tr("Release to send · Drag away or press Esc to cancel");
    } else if (offerVoice) {
        sendButtonEnabled = true;
        tooltipText = tr("Hold to record a voice message");
    }
#endif

    const bool denied = !editing && postingDenied_;
    const bool blocked = denied || (!editing && checkingPermission_);
    const bool lockEditor = denied && !outgoingPostData
#ifdef MATTERLEAST_VOICE_RECORDING
        && !recording && !finishingVoice
#endif
        ;
    if (lockEditor != permissionLocked_) {
        permissionLocked_ = lockEditor;
        setReadOnly(lockEditor);
        emit composerHiddenByPermission(lockEditor);
    }
    if (addEmojiButton) addEmojiButton->setDisabled(denied);
    attachButton->setDisabled(outgoingPostData != nullptr || isScheduledEditing() || denied);
	if (!outgoingPostData) {
		attachButton->setToolTip(tr("Add"));
	} else {
		const QString busyText = attachButton->property(ComposerBusyTextProperty).toString();
		attachButton->setToolTip(busyText.isEmpty() ? tooltipText : busyText);
	}

    if (!backend) {
#ifdef MATTERLEAST_VOICE_RECORDING
        if (!recording && !finishingVoice) {
#endif
            sendButtonEnabled = false;
            tooltipText = tr("Account is offline");
#ifdef MATTERLEAST_VOICE_RECORDING
        }
#endif
    }
    if (isScheduledEditing()) {
        sendButtonEnabled = backend && !scheduledEditBusy_
            && (!toPlainText().trimmed().isEmpty() || !scheduledEdit_.value(QStringLiteral("file_ids")).toArray().isEmpty());
        tooltipText = tr("Save scheduled message · Esc to cancel");
    }
    if (blocked && !outgoingPostData
#ifdef MATTERLEAST_VOICE_RECORDING
        && !recording && !finishingVoice
#endif
    ) {
        sendButtonEnabled = false;
        tooltipText = denied ? tr("This channel is read-only") : tr("Checking posting permissions…");
    }
	sendButton->setDisabled(!sendButtonEnabled);
	sendButton->setToolTip(tooltipText);
}

#ifdef MATTERLEAST_VOICE_RECORDING
bool OutgoingPostCreator::canOfferVoiceRecording() const
{
    return backend && !postingDenied_ && !checkingPermission_
        && VoiceRecordingPolicy::canOfferMicrophone(
        !toPlainText().isEmpty(), attachmentList != nullptr,
        isEditingPost(), outgoingPostData != nullptr)
        && !(voiceRecorder_ && (voiceRecorder_->active()
                                || voiceRecorder_->finishing()));
}

void OutgoingPostCreator::showVoiceRecordingError(const QString& message)
{
    if (sendButton && !message.isEmpty()) {
        QToolTip::showText(
            sendButton->mapToGlobal(sendButton->rect().topRight()),
            message, sendButton);
    }
}

void OutgoingPostCreator::startVoiceRecording()
{
    if (!voiceRecorder_ || !canOfferVoiceRecording()) {
        return;
    }
    voiceOriginalPlaceholder_ = placeholderText();
    voiceReleaseOutside_ = false;
    QString error;
    if (!voiceRecorder_->start(error)) {
        voicePointerHeld_ = false;
        showVoiceRecordingError(error);
        updateSendButtonState();
        return;
    }
    // A backend is allowed to report a synchronous permission or codec
    // failure from record(). Its completed callback may already have run.
    if (voiceRecorder_->active()) {
        setReadOnly(true);
    }
    updateSendButtonState();
}

void OutgoingPostCreator::finishVoiceRecording(bool send)
{
    if (!voiceRecorder_ || !voiceRecorder_->active()) {
        return;
    }
    voiceRecorder_->finish(send);
    updateSendButtonState();
}
#endif // MATTERLEAST_VOICE_RECORDING

bool OutgoingPostCreator::isCreatingPost()
{
	if (isWaitingForPostServerResponse()) {
		return true;
	}

	const QString message = messageText();
	return !message.isEmpty() || attachmentList;
}

bool OutgoingPostCreator::isWaitingForPostServerResponse()
{
	return outgoingPostData != nullptr;
}

bool OutgoingPostCreator::eventFilter(QObject* watched, QEvent* event)
{
    if (!event) {
        return MessageTextEditWidget::eventFilter(watched, event);
    }

    const QEvent::Type type = event->type();
#ifdef MATTERLEAST_VOICE_RECORDING
    if (watched == sendButton) {
        if (type == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton && canOfferVoiceRecording()) {
                voicePointerHeld_ = true;
                startVoiceRecording();
                return true; // Suppress QPushButton's ordinary send click.
            }
        } else if (type == QEvent::MouseMove && voicePointerHeld_
                   && voiceRecorder_ && voiceRecorder_->active()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QPoint position = mouse->position().toPoint();
#else
            const QPoint position = mouse->pos();
#endif
            voiceReleaseOutside_ = !sendButton->rect().contains(position);
            // The meter owns the clock text; mouse movement only changes its
            // presentation mode, never resets the elapsed time.
            return true;
        } else if (type == QEvent::MouseButtonRelease && voicePointerHeld_) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                const QPoint position = mouse->position().toPoint();
#else
                const QPoint position = mouse->pos();
#endif
                const bool send = sendButton->rect().contains(position);
                voicePointerHeld_ = false;
                finishVoiceRecording(send);
                return true;
            }
        } else if (type == QEvent::KeyPress && voiceRecorder_
                   && voiceRecorder_->active()
                   && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            voicePointerHeld_ = false;
            finishVoiceRecording(false);
            return true;
        }
    }
#endif
    if (watched == rankedEmojiPopup.data()) {
        if (type == QEvent::Enter) {
            rankedEmojiHideTimer->stop();
        } else if (type == QEvent::Leave) {
            scheduleRankedEmojiPopupHide();
        } else if (type == QEvent::Destroy) {
            rankedEmojiPopup.clear();
            rankedEmojiContentRoot.clear();
            rankedEmojiFlowHost.clear();
            rankedEmojiPickerReveal.clear();
            embeddedEmojiPicker.clear();
            rankedEmojiPickerExpanded = false;
        }
        return MessageTextEditWidget::eventFilter(watched, event);
    }

    if (watched == addEmojiButton) {
        if (type == QEvent::Enter) {
            rankedEmojiHideTimer->stop();
            showRankedEmojiPopup();
        } else if (type == QEvent::Leave) {
            scheduleRankedEmojiPopupHide();
        } else if (type == QEvent::Move || type == QEvent::Resize
                   || type == QEvent::Show) {
            positionRankedEmojiPopup();
        } else if (type == QEvent::Destroy) {
            destroyRankedEmojiPopup();
            addEmojiButton = nullptr;
        }
    }

    return MessageTextEditWidget::eventFilter(watched, event);
}

void OutgoingPostCreator::showRankedEmojiPopup()
{
    if (!addEmojiButton || !addEmojiButton->isVisible()) {
        hideRankedEmojiPopup();
        return;
    }

    QWidget* host = addEmojiButton->window();
    if (!host) {
        return;
    }

    if (!rankedEmojiPopup) {
        auto* popup = new RankedEmojiPopupFrame(host);
        followMenuAppearance(popup);
        rankedEmojiPopup = popup;
        popup->installEventFilter(this);

        auto* contentRoot = new QWidget(popup);
        rankedEmojiContentRoot = contentRoot;
        contentRoot->setAttribute(Qt::WA_TranslucentBackground, true);
        popup->setContentWidget(contentRoot);

        auto* layout = new QVBoxLayout(contentRoot);
        layout->setContentsMargins(
            RankedEmojiPopupMargin,
            RankedEmojiPopupMargin,
            RankedEmojiPopupMargin,
            RankedEmojiPopupMargin);
        layout->setSpacing(RankedEmojiPopupMargin);

        auto* flowHost = new RankedEmojiFlowHost(contentRoot);
        rankedEmojiFlowHost = flowHost;
        layout->addWidget(flowHost, 0, Qt::AlignHCenter);

        auto* reveal = new QWidget(contentRoot);
        rankedEmojiPickerReveal = reveal;
        reveal->setBackgroundRole(QPalette::Base);
        reveal->setAutoFillBackground(true);
        reveal->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        reveal->setFixedHeight(0);
        reveal->hide();

        layout->addWidget(reveal);
    } else if (rankedEmojiPopup->parentWidget() != host) {
        rankedEmojiPopup->setParent(host);
    }

    rebuildRankedEmojiButtons();
    if (!rankedEmojiFlowHost
        || rankedEmojiFlowHost->property("rankedEmojiCount").toInt() <= 0) {
        hideRankedEmojiPopup();
        return;
    }

    if (!rankedEmojiPickerExpanded
        && (!rankedEmojiRevealAnimation
            || rankedEmojiRevealAnimation->state()
                != QAbstractAnimation::Running)) {
        const int compactWidth =
            rankedEmojiPopup->property("rankedCompactWidth").toInt();
        const int compactHeight =
            rankedEmojiPopup->property("rankedCompactHeight").toInt();
        rankedEmojiPopup->setFixedSize(
            std::max(1, compactWidth),
            std::max(1, compactHeight));
    }

    positionRankedEmojiPopup();
    rankedEmojiPopup->show();
    rankedEmojiPopup->raise();
}

void OutgoingPostCreator::rebuildRankedEmojiButtons()
{
    if (!rankedEmojiFlowHost) {
        return;
    }

    auto* flowHost =
        static_cast<RankedEmojiFlowHost*>(rankedEmojiFlowHost.data());
    FlowLayout* layout = flowHost->flowLayout();

    if (!_emojiRegistry || !channel) {
        return;
    }

    const QStringList rankedNames =
        ReactionUsageTracker::instance(channel->storage.serverEndpoint()).topNames(RankedEmojiCapacity);
    const QStringList names =
        RankedEmojiPresentation::renderableNames(
            *_emojiRegistry, rankedNames)
            .mid(0, RankedEmojiCapacity);

    // Custom emoji can become available asynchronously just after startup.
    // Never destroy a working ranked strip until a complete replacement has
    // actually been prepared: a transient resolver miss must not turn the
    // visible popup into an empty frame.
    const QStringList previousNames =
        rankedEmojiFlowHost->property("rankedEmojiNames").toStringList();
    if (names == previousNames && layout->count() == names.size()) {
        return;
    }
    if (names.isEmpty() && layout->count() > 0) {
        return;
    }

    struct PreparedButton {
        QString name;
        QPushButton* button = nullptr;
    };
    QVector<PreparedButton> prepared;
    prepared.reserve(names.size());

    for (const QString& name : names) {
        auto* emojiButton = new CompactPushButton(flowHost);
        emojiButton->setProperty(MenuFeedbackProperty, true);
        emojiButton->hide();
        emojiButton->setFlat(true);
        emojiButton->setFixedSize(
            RankedEmojiButtonExtent, RankedEmojiButtonExtent);
        emojiButton->setCursor(Qt::PointingHandCursor);

        if (!RankedEmojiPresentation::configureButton(
                *_emojiRegistry, *emojiButton, name)) {
            delete emojiButton;
            continue;
        }

        emojiButton->setAccessibleName(
            tr("Insert :%1:").arg(name));
        prepared.push_back({name, emojiButton});
    }

    if (prepared.isEmpty() && layout->count() > 0) {
        return;
    }

    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            delete widget;
        }
        delete item;
    }

    QStringList renderedNames;
    renderedNames.reserve(prepared.size());

    for (const PreparedButton& entry : prepared) {
        renderedNames.push_back(entry.name);
        layout->addWidget(entry.button);
        entry.button->show();

        connect(entry.button, &QPushButton::clicked,
                this, [this, name = entry.name] {
            insertPlainText(QStringLiteral(" :%1: ").arg(name));
            setFocus();
            hideRankedEmojiPopup();
        });
    }

    const int rendered = renderedNames.size();
    rankedEmojiFlowHost->setProperty("rankedEmojiNames", renderedNames);
    rankedEmojiFlowHost->setProperty("rankedEmojiCount", rendered);
    if (rendered <= 0) {
        return;
    }

    const int columns =
        std::min(RankedEmojiPreferredColumns, rendered);
    const int naturalWidth =
        columns * RankedEmojiButtonExtent
        + std::max(0, columns - 1) * RankedEmojiButtonSpacing;
    const int availableWidth = rankedEmojiPopup
        && rankedEmojiPopup->parentWidget()
        ? std::max(
            RankedEmojiButtonExtent,
            rankedEmojiPopup->parentWidget()->width()
                - 4 * RankedEmojiPopupMargin)
        : naturalWidth;
    flowHost->setFlowWidth(std::min(naturalWidth, availableWidth));

    if (rankedEmojiPopup) {
        rankedEmojiPopup->setProperty(
            "rankedCompactWidth",
            flowHost->width() + 2 * RankedEmojiPopupMargin);
        rankedEmojiPopup->setProperty(
            "rankedCompactHeight",
            flowHost->height() + 2 * RankedEmojiPopupMargin);
    }
}


void OutgoingPostCreator::toggleEmbeddedEmojiPicker()
{
    if (!addEmojiButton || !backend) {
        return;
    }

    rankedEmojiHideTimer->stop();
    showRankedEmojiPopup();
    if (!rankedEmojiPopup) {
        return;
    }

    setEmbeddedEmojiPickerExpanded(!rankedEmojiPickerExpanded, true);
}

void OutgoingPostCreator::ensureEmbeddedEmojiPicker()
{
    if (embeddedEmojiPicker || !_emojiRegistry || !rankedEmojiPickerReveal) {
        return;
    }

    auto* picker = new EmojiPickerWidget(rankedEmojiPickerReveal);
    picker->setContext(_emojiRegistry.data(), backend);
    embeddedEmojiPicker = picker;
    picker->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    connect(picker, &EmojiPickerWidget::emojiChosen,
            this, [this](const Emoji& emoji) {
        insertPlainText(QStringLiteral(" :%1: ").arg(emoji.name));
        setFocus();
        hideRankedEmojiPopup();
    });

    // This is intentionally the first point at which the full picker is built.
    // Hovering the ranked strip stays proportional to the small ranked set.
    picker->prepare();
}

void OutgoingPostCreator::setEmbeddedEmojiPickerExpanded(
    bool expanded,
    bool animate)
{
    if (!rankedEmojiPopup || !rankedEmojiPickerReveal
        || !rankedEmojiContentRoot || !addEmojiButton) {
        return;
    }

    auto* popup =
        static_cast<RankedEmojiPopupFrame*>(rankedEmojiPopup.data());
    if (!popup) {
        return;
    }

    const bool animationRunning =
        rankedEmojiRevealAnimation
        && rankedEmojiRevealAnimation->state() == QAbstractAnimation::Running;
    if (expanded == rankedEmojiPickerExpanded && !animationRunning) {
        return;
    }

    QWidget* host = popup->parentWidget();
    if (!host) {
        return;
    }

    const int compactWidth = std::max(
        1, popup->property("rankedCompactWidth").toInt());
    const int compactHeight = std::max(
        1, popup->property("rankedCompactHeight").toInt());
    const QSize compactSize(compactWidth, compactHeight);

    qreal fromProgress = popup->isSlideAnimating()
        ? popup->slideProgress()
        : (rankedEmojiPickerExpanded ? 1.0 : 0.0);

    if (rankedEmojiRevealAnimation) {
        rankedEmojiRevealAnimation->stop();
    }

    // If an animation is already in flight, its snapshot and final popup
    // geometry are still valid. Retarget the same painted transition rather
    // than rebuilding widgets or deriving a new geometry from the partial state.
    if (!popup->isSlideAnimating()) {
        auto* flowHost =
            static_cast<RankedEmojiFlowHost*>(rankedEmojiFlowHost.data());
        if (!flowHost) {
            return;
        }

        int targetWidth = compactWidth;
        int pickerHeight = 0;

        if (expanded || rankedEmojiPickerExpanded) {
            ensureEmbeddedEmojiPicker();
            if (!embeddedEmojiPicker) {
                return;
            }

            rankedEmojiPickerDestroyTimer->stop();
            if (expanded) {
                embeddedEmojiPicker->resetSearch();
            }

            const QPoint buttonTopLeft =
                addEmojiButton->mapTo(host, QPoint(0, 0));
            const int availableAbove = std::max(
                0,
                buttonTopLeft.y()
                    - RankedEmojiPopupGap
                    - RankedEmojiPopupMargin);
            const int availableBelow = std::max(
                0,
                host->height()
                    - buttonTopLeft.y()
                    - addEmojiButton->height()
                    - RankedEmojiPopupGap
                    - RankedEmojiPopupMargin);

            const int chromeHeight =
                compactHeight + RankedEmojiPopupMargin;
            const int pickerAbove =
                std::max(0, availableAbove - chromeHeight);
            const int pickerBelow =
                std::max(0, availableBelow - chromeHeight);

            if (expanded) {
                rankedEmojiPopupAbove = pickerAbove >= pickerBelow;
            }

            const int availablePickerHeight = rankedEmojiPopupAbove
                ? pickerAbove
                : pickerBelow;
            pickerHeight = std::min(
                EmbeddedPickerTargetHeight, availablePickerHeight);

            const int availableWidth = std::max(
                1, host->width() - 2 * RankedEmojiPopupMargin);
            targetWidth = std::max(
                std::min(compactWidth, availableWidth),
                std::min(EmbeddedPickerTargetWidth, availableWidth));

            const int pickerWidth = std::max(
                1, targetWidth - 2 * RankedEmojiPopupMargin);
            rankedEmojiPickerReveal->setFixedHeight(pickerHeight);
            rankedEmojiPickerReveal->show();
            embeddedEmojiPicker->setFixedSize(pickerWidth, pickerHeight);
            embeddedEmojiPicker->move(0, 0);
            embeddedEmojiPicker->show();
        }

        const int expandedHeight = compactHeight
            + (pickerHeight > 0 ? RankedEmojiPopupMargin : 0)
            + pickerHeight;
        const QSize expandedSize(targetWidth, expandedHeight);

        popup->setFixedSize(expandedSize);
        positionRankedEmojiPopup();

        rankedEmojiContentRoot->show();
        rankedEmojiContentRoot->setGeometry(popup->rect());
        rankedEmojiContentRoot->layout()->activate();

        const QPixmap snapshot = rankedEmojiContentRoot->grab();
        popup->beginSlideAnimation(
            snapshot,
            compactSize,
            expandedSize,
            rankedEmojiPopupAbove,
            fromProgress);
        rankedEmojiContentRoot->hide();
    }

    rankedEmojiPickerExpanded = expanded;

    if (!animate || !rankedEmojiRevealAnimation) {
        popup->setSlideProgress(expanded ? 1.0 : 0.0);
        popup->endSlideAnimation();
        rankedEmojiContentRoot->show();

        if (expanded) {
            if (rankedEmojiPickerReveal) {
                rankedEmojiPickerReveal->show();
            }
            if (embeddedEmojiPicker) {
                embeddedEmojiPicker->show();
                embeddedEmojiPicker->focusSearch();
            }
        } else {
            rankedEmojiPickerReveal->setFixedHeight(0);
            rankedEmojiPickerReveal->hide();
            popup->setFixedSize(compactSize);
            positionRankedEmojiPopup();
            if (embeddedEmojiPicker) {
                rankedEmojiPickerDestroyTimer->start();
            }
        }
        return;
    }

    const qreal toProgress = expanded ? 1.0 : 0.0;
    const int duration = std::max(
        1,
        qRound(EmbeddedPickerAnimationMs
               * std::abs(toProgress - fromProgress)));
    rankedEmojiRevealAnimation->setDuration(duration);
    rankedEmojiRevealAnimation->setStartValue(fromProgress);
    rankedEmojiRevealAnimation->setEndValue(toProgress);
    rankedEmojiRevealAnimation->start();
}

void OutgoingPostCreator::positionRankedEmojiPopup()
{
    if (!rankedEmojiPopup || !addEmojiButton) {
        return;
    }

    QWidget* host = rankedEmojiPopup->parentWidget();
    if (!host || addEmojiButton->window() != host) {
        return;
    }

    const QPoint buttonTopLeft =
        addEmojiButton->mapTo(host, QPoint(0, 0));

    int x = buttonTopLeft.x()
        + (addEmojiButton->width() - rankedEmojiPopup->width()) / 2;
    const int maxX = qMax(
        RankedEmojiPopupMargin,
        host->width() - rankedEmojiPopup->width()
            - RankedEmojiPopupMargin);
    x = qBound(RankedEmojiPopupMargin, x, maxX);

    const bool animationRunning =
        rankedEmojiRevealAnimation
        && rankedEmojiRevealAnimation->state() == QAbstractAnimation::Running;
    if (!rankedEmojiPickerExpanded && !animationRunning) {
        const int aboveY = buttonTopLeft.y()
            - rankedEmojiPopup->height()
            - RankedEmojiPopupGap;
        const int belowY = buttonTopLeft.y()
            + addEmojiButton->height()
            + RankedEmojiPopupGap;
        const bool aboveFits = aboveY >= RankedEmojiPopupMargin;
        const bool belowFits =
            belowY + rankedEmojiPopup->height()
            <= host->height() - RankedEmojiPopupMargin;
        rankedEmojiPopupAbove = aboveFits || !belowFits;
    }

    int y = rankedEmojiPopupAbove
        ? buttonTopLeft.y()
            - rankedEmojiPopup->height()
            - RankedEmojiPopupGap
        : buttonTopLeft.y()
            + addEmojiButton->height()
            + RankedEmojiPopupGap;

    const int maxY = qMax(
        RankedEmojiPopupMargin,
        host->height() - rankedEmojiPopup->height()
            - RankedEmojiPopupMargin);
    y = qBound(RankedEmojiPopupMargin, y, maxY);

    rankedEmojiPopup->move(x, y);
    rankedEmojiPopup->raise();
}

void OutgoingPostCreator::scheduleRankedEmojiPopupHide()
{
    if (rankedEmojiPopup && rankedEmojiHideTimer) {
        rankedEmojiHideTimer->start();
    }
}

void OutgoingPostCreator::hideRankedEmojiPopup()
{
    if (rankedEmojiHideTimer) {
        rankedEmojiHideTimer->stop();
    }
    if (!rankedEmojiPopup) {
        return;
    }

    if (rankedEmojiRevealAnimation) {
        rankedEmojiRevealAnimation->stop();
    }

    auto* popup =
        static_cast<RankedEmojiPopupFrame*>(rankedEmojiPopup.data());
    if (popup) {
        popup->endSlideAnimation();
    }
    if (rankedEmojiContentRoot) {
        rankedEmojiContentRoot->show();
    }

    rankedEmojiPickerExpanded = false;
    if (rankedEmojiPickerReveal) {
        rankedEmojiPickerReveal->setFixedHeight(0);
        rankedEmojiPickerReveal->hide();
    }

    if (embeddedEmojiPicker && rankedEmojiPickerDestroyTimer) {
        rankedEmojiPickerDestroyTimer->start();
    }

    const int compactWidth =
        rankedEmojiPopup->property("rankedCompactWidth").toInt();
    const int compactHeight =
        rankedEmojiPopup->property("rankedCompactHeight").toInt();
    rankedEmojiPopup->setFixedSize(
        std::max(1, compactWidth),
        std::max(1, compactHeight));

    rankedEmojiPopup->hide();
}

void OutgoingPostCreator::destroyEmbeddedEmojiPicker()
{
    if (rankedEmojiPickerExpanded || !embeddedEmojiPicker) {
        return;
    }

    delete embeddedEmojiPicker.data();
    embeddedEmojiPicker.clear();
}

void OutgoingPostCreator::destroyRankedEmojiPopup()
{
    if (rankedEmojiHideTimer) {
        rankedEmojiHideTimer->stop();
    }
    if (rankedEmojiPickerDestroyTimer) {
        rankedEmojiPickerDestroyTimer->stop();
    }
    if (rankedEmojiRevealAnimation) {
        rankedEmojiRevealAnimation->stop();
    }

    if (rankedEmojiPopup) {
        rankedEmojiPopup->removeEventFilter(this);
        delete rankedEmojiPopup.data();
    }

    rankedEmojiPopup.clear();
    rankedEmojiContentRoot.clear();
    rankedEmojiFlowHost.clear();
    rankedEmojiPickerReveal.clear();
    embeddedEmojiPicker.clear();
    rankedEmojiPickerExpanded = false;
}

bool OutgoingPostCreator::event(QEvent* event)
{
#ifdef MATTERLEAST_VOICE_RECORDING
    if (event && event->type() == QEvent::Hide && voiceRecorder_
        && voiceRecorder_->active()) {
        voicePointerHeld_ = false;
        finishVoiceRecording(false);
    }
#endif
    const bool replyPropertyChanged = event
        && event->type() == QEvent::DynamicPropertyChange
        && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName()
            == QByteArray(PostProps::ReplyToPostId);

    const bool handled = MessageTextEditWidget::event(event);
    if (replyPropertyChanged) {
        schedulePersistentDraftSave();
    }
    return handled;
}

void OutgoingPostCreator::schedulePersistentDraftSave()
{
    if (suppressDraftPersistence || !draftSaveTimer || !draftSession.active() || !channel
        || isEditingPost()) {
        return;
    }
    draftSaveTimer->start();
}

void OutgoingPostCreator::savePersistentDraftNow()
{
    if (suppressDraftPersistence || !draftSession.active() || !channel || isEditingPost()) {
        return;
    }

    auto entry = draftSession.snapshot();
    entry.message = messageText();
    entry.replyToPostId = property(PostProps::ReplyToPostId).toString();
    entry.attachmentPaths.clear();
    for (const auto& item : previewAttachments())
        entry.attachmentPaths.push_back(item.path);
    const QPointer<OutgoingPostCreator> guard(this);
    if (!draftSession.update(entry) && guard)
        setStatusLabelText(tr("Recovered draft could not be stored."));
}

void OutgoingPostCreator::flushPersistentDraft()
{
    if (!draftSession.active() || !channel || isEditingPost()) {
        return;
    }

    const QPointer<OutgoingPostCreator> guard(this);
    if (draftSaveTimer && draftSaveTimer->isActive()) {
        draftSaveTimer->stop();
        savePersistentDraftNow();
    }

    if (guard)
        draftSession.flush();
}

void OutgoingPostCreator::discardPersistentDraft()
{
    if (draftSaveTimer) {
        draftSaveTimer->stop();
    }
    const QPointer<OutgoingPostCreator> guard(this);
    draftSession.discard();
    if (guard)
        draftSession.selectOrdinary();
}

void OutgoingPostCreator::restorePersistentDraft(const QString& draftKey)
{
    if (!draftSession.active() || !channel || isEditingPost() || outgoingPostData) {
        return;
    }

    // Switching between the ordinary conversation draft and a recovered
    // outbox draft must not discard edits still waiting in the debounce timer.
    // flushPersistentDraft() writes through the identity that is active before
    // we replace the active draft identity below.
    const QPointer<OutgoingPostCreator> guard(this);
    flushPersistentDraft();
    if (!guard)
        return;

    if (draftKey.isEmpty())
        draftSession.selectOrdinary();
    else if (!draftSession.selectDraft(draftKey))
        return;
    const auto draft = draftSession.snapshot();
    const bool found = !draft.message.isEmpty() || !draft.attachmentPaths.isEmpty()
        || !draft.replyToPostId.isEmpty();

    suppressDraftPersistence = true;
    releaseComposerAttachmentUploads();
    if (attachmentList) {
        attachmentParent->removeWidget(attachmentList);
        delete attachmentList;
        attachmentList = nullptr;
    }

    if (found) {
        QStringList attachmentIds;
        if (!draft.attachmentPaths.isEmpty()) {
            QStringList paths = draft.attachmentPaths;
            createAttachmentList(paths);
            for (const auto& item : previewAttachments()) {
                attachmentIds.push_back(item.id);
            }
        }
        // Upload IDs are session/editor-scoped. Rebind restored inline markup
        // to newly staged IDs using its persisted attachment ordering.
        setMessageText(LocalAttachmentMarkdown::rebindForEditor(draft.message, attachmentIds));
        setProperty(PostProps::ReplyToPostId, draft.replyToPostId);
        moveCursor(QTextCursor::End);
    } else {
        clear();
        setProperty(PostProps::ReplyToPostId, QString());
    }
    suppressDraftPersistence = false;
    updateSendButtonState();
}

void OutgoingPostCreator::setRootId(QString id)
{
	root_id = std::move(id);
    if (channel)
        draftSession.setConversation(channel->id, root_id);
}

} /* namespace Mattermost */