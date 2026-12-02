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
#include <QDateTime>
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
#include <QMouseEvent>
#include <QMimeData>
#include <QPalette>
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
#include "OutgoingAttachmentList.h"
#ifdef MATTERLEAST_VOICE_RECORDING
#include "VoiceMessageRecorder.h"
#include "VoiceRecordingPolicy.h"
#endif
#include "backend/Account.h"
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
	QString message;
	QString replyToPostId;
	QString pendingPostId;
    QString rootId;
    QJsonObject metadata;
	QList<QString> attachmentPaths;
    QList<QString> attachmentUploadIds;
	QList<QString> attachmentIds;
    qsizetype pendingUploadCount = 0;
    QString uploadFailureText;
};

OutgoingPostCreator::OutgoingPostCreator(QWidget* parent)
    : MessageTextEditWidget(parent)
    , postToEdit(nullptr)
    , attachmentList(nullptr)
{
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
    draftService = &account.drafts();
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
        if (isEditingPost()) {
            cancelPostEdit();
            return;
        }
		if (!property(PostProps::ReplyToPostId).toString().isEmpty()) {
			setProperty(PostProps::ReplyToPostId, QString());
			return;
		}
        suppressDraftPersistence = true;
		clear();
		postToEdit = nullptr;
		editResidencyLease.reset();
		setEditingVisual(false);
        suppressDraftPersistence = false;
        discardPersistentDraft();
		emit postEditFinished();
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

void OutgoingPostCreator::bindSession(Backend* session)
{
    if (backend == session && (session || !sessionEndingConnection_)) return;
    ++sessionGeneration_;
    disconnect(uploadConnection_);
    disconnect(sessionEndingConnection_);
    disconnect(sessionDestroyedConnection_);
    uploadConnection_ = {};
    sessionEndingConnection_ = {};
    sessionDestroyedConnection_ = {};
    backend = session;
    if (embeddedEmojiPicker)
        embeddedEmojiPicker->setContext(_emojiRegistry.data(), session);
    if (!session) {
        // The outbox owns ordinary sends. Only edits/polls can be waiting in
        // this editor; preserve their exact retry snapshot on interruption.
        if (outgoingPostData)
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
                    updateSendButtonState();
                    return;
                }
            }
        });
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
	createAttachmentList(files);
}

void OutgoingPostCreator::postEditInitiated(BackendPost& post)
{
	if (!repository_ || isCreatingPost()) {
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
	setPlainText(QuotedReplyFormat::stripFallback(post.message));
    suppressDraftPersistence = false;
	setFocus();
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
		const QColor accent = palette().color(QPalette::Highlight);
		setPlaceholderText(tr("Editing message"));
		setStyleSheet(
			QStringLiteral("QTextEdit { border: 2px solid %1; border-radius: 4px; padding: 2px; }")
				.arg(accent.name()));
		statusLabel->setText(tr("Editing message · Esc to cancel"));
		statusLabel->setStyleSheet(QStringLiteral("font-weight: 600;"));
	} else {
		setPlaceholderText(tr("Write a message"));
		setStyleSheet(QString());
		statusLabel->setStyleSheet(QString());
		if (!outgoingPostData) {
			statusLabel->clear();
		}
	}

	updateSendButtonState();
}

bool OutgoingPostCreator::isEditingPost() const
{
	return postToEdit
		|| (outgoingPostData && outgoingPostData->postToEdit);
}

static QString getStringInsideQuotes(const QString& str, int& nextPos)
{
	const int firstQuote = str.indexOf('"', nextPos);
	if (firstQuote == -1) {
		return QString();
	}

	const int lastQuote = str.indexOf('"', firstQuote + 1);
	if (lastQuote == -1) {
		return QString();
	}

	nextPos = lastQuote + 1;
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
	return QStringRef(&str, firstQuote + 1, lastQuote - firstQuote - 1).toString();
#else
	QStringView view(str);
	return view.sliced(firstQuote + 1, lastQuote - firstQuote - 1).toString();
#endif
}

void OutgoingPostCreator::sendPostButtonAction()
{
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

	const QString message = toPlainText();
	if (message.isEmpty() && !attachmentList) {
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

		BackendNewPollData initialPollData;
		int startPos = 6;
		QString str = getStringInsideQuotes(message, startPos);
		qDebug() << "got" << str << "pos" << startPos;

		if (!str.isEmpty()) {
			initialPollData.question = str;
		}

		str = getStringInsideQuotes(message, startPos);
		while (!str.isEmpty()) {
			initialPollData.options.push_back(str);
			str = getStringInsideQuotes(message, startPos);
		}

		if (message.indexOf("--progress", startPos) != -1) {
			initialPollData.showProgress = true;
		}
		if (message.indexOf("--anonymous", startPos) != -1) {
			initialPollData.isAnonymous = true;
		}
		if (message.indexOf("--public-add-option", startPos) != -1) {
			initialPollData.allowAddOptions = true;
		}

		auto* pollDialog = new NewPollDialog(this, initialPollData);
		QPointer<NewPollDialog> pollDialogGuard(pollDialog);
		connect(pollDialog, &QDialog::accepted, this, [this, pollDialogGuard] {
			if (!pollDialogGuard) {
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
	outgoingPostData->message = message;
	outgoingPostData->postToEdit = postToEdit;
    outgoingPostData->rootId = root_id;
	if (!outgoingPostData->postToEdit) {
		outgoingPostData->replyToPostId = replyToPostId;
        if (root_id.isEmpty())
            outgoingPostData->metadata = currentPostMetadata();
		outgoingPostData->pendingPostId = channel->storage.loginUser->id
			+ QLatin1Char(':') + QString::number(QDateTime::currentMSecsSinceEpoch());
	}
	postToEdit = nullptr;

	if (attachmentList) {
        const QList<OutgoingAttachmentItem> items = attachmentList->attachments();
        auto& uploads = AttachmentUploadService::instance(*backend);
        for (const OutgoingAttachmentItem& item : items) {
            outgoingPostData->attachmentPaths.push_back(item.path);
            outgoingPostData->attachmentUploadIds.push_back(item.id);

            const AttachmentUpload* upload = uploads.upload(item.id);
            const QString readyFileId =
                upload && upload->path == item.path
                && upload->state == AttachmentUploadState::Ready
                    ? upload->fileId
                    : QString();
            outgoingPostData->attachmentIds.push_back(readyFileId);

            qCInfo(lcUploadTrace).nospace()
                << "COMPOSER_SNAPSHOT itemId=" << item.id
                << " file=" << item.path
                << " uploadKnown=" << (upload != nullptr)
                << " uploading="
                << (upload && upload->state == AttachmentUploadState::Uploading)
                << " fileId=" << readyFileId;
        }
		attachmentList->setDisableInput(true);
	}

    qCInfo(lcUploadTrace).nospace()
        << "COMPOSER_SEND_START attachments="
        << outgoingPostData->attachmentPaths.size()
        << " rootId=" << outgoingPostData->rootId
        << " replyTo=" << outgoingPostData->replyToPostId;

	startSendPostSequence();
}

void OutgoingPostCreator::startSendPostSequence()
{
	sendFailed = false;

    // Ordinary messages become outbox operations immediately. PendingPostService
    // owns any still-running attachment uploads and the eventual post create,
    // so the editor can be cleared without waiting for upload completion.
    if (outgoingPostData && !outgoingPostData->postToEdit
        && !outgoingPostData->pollData) {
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
    for (qsizetype i = 0; i < outgoingPostData->attachmentPaths.size(); ++i) {
        if (i >= outgoingPostData->attachmentIds.size()
            || outgoingPostData->attachmentIds.at(i).isEmpty()) {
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
	} else {
		activityText = tr("Sending message…");
	}
	setStatusLabelText(activityText);
}

void OutgoingPostCreator::prepareAndSendPost()
{
	if (!outgoingPostData) {
		return;
	}

    while (outgoingPostData->attachmentIds.size()
           < outgoingPostData->attachmentPaths.size()) {
        outgoingPostData->attachmentIds.append(QString());
    }
    while (outgoingPostData->attachmentIds.size()
           > outgoingPostData->attachmentPaths.size()) {
        outgoingPostData->attachmentIds.removeLast();
    }

    QVector<qsizetype> missingIndexes;
    missingIndexes.reserve(outgoingPostData->attachmentPaths.size());
    for (qsizetype i = 0; i < outgoingPostData->attachmentPaths.size(); ++i) {
        if (outgoingPostData->attachmentIds.at(i).isEmpty()) {
            missingIndexes.push_back(i);
        }
    }

    if (missingIndexes.isEmpty()) {
        qCInfo(lcUploadTrace).nospace()
            << "COMPOSER_UPLOADS_READY count="
            << outgoingPostData->attachmentIds.size();
        setSendActivityText();
        sendPost();
        return;
    }

    qCInfo(lcUploadTrace).nospace()
        << "COMPOSER_UPLOAD_RETRY_BATCH missing=" << missingIndexes.size()
        << " total=" << outgoingPostData->attachmentPaths.size();

    if (!backend) {
        failSend();
        return;
    }
    outgoingPostData->pendingUploadCount = missingIndexes.size();
    outgoingPostData->uploadFailureText.clear();

    QPointer<OutgoingPostCreator> guard(this);
    const auto generation = sessionGeneration_;
    for (const qsizetype index : missingIndexes) {
        const QString filePath = outgoingPostData->attachmentPaths.at(index);
        qCInfo(lcUploadTrace).nospace()
            << "COMPOSER_UPLOAD_RETRY index=" << index
            << " file=" << filePath;
        backend->uploadFile(
            *channel,
            filePath,
            [guard, index, generation](QString fileId, QString errorText) {
                if (!guard || guard->sessionGeneration_ != generation || !guard->outgoingPostData
                    || index < 0
                    || index >= guard->outgoingPostData->attachmentIds.size()) {
                    return;
                }

                qCInfo(lcUploadTrace).nospace()
                    << "COMPOSER_UPLOAD_RETRY_RESULT index=" << index
                    << " fileId=" << fileId
                    << " error=" << errorText;

                if (fileId.isEmpty()) {
                    if (guard->outgoingPostData->uploadFailureText.isEmpty()) {
                        guard->outgoingPostData->uploadFailureText =
                            errorText.trimmed();
                    }
                } else {
                    guard->outgoingPostData->attachmentIds[index] = fileId;
                }

                if (guard->outgoingPostData->pendingUploadCount > 0) {
                    --guard->outgoingPostData->pendingUploadCount;
                }

                qsizetype uploadedCount = 0;
                for (const QString& id : guard->outgoingPostData->attachmentIds) {
                    if (!id.isEmpty()) {
                        ++uploadedCount;
                    }
                }

                if (guard->outgoingPostData->pendingUploadCount > 0) {
                    guard->setStatusLabelText(
                        guard->tr("Uploading attachments · %1 of %2 complete")
                            .arg(uploadedCount)
                            .arg(guard->outgoingPostData->attachmentPaths.size()));
                    return;
                }

                for (const QString& id : guard->outgoingPostData->attachmentIds) {
                    if (id.isEmpty()) {
                        QString status = guard->tr(
                            "Attachment upload failed · click Send to retry");
                        if (!guard->outgoingPostData->uploadFailureText.isEmpty()) {
                            status = guard->tr(
                                "Attachment upload failed: %1 · click Send to retry")
                                .arg(guard->outgoingPostData->uploadFailureText);
                        }
                        guard->failAttachmentUpload(status);
                        return;
                    }
                }

                guard->setSendActivityText();
                guard->sendPost();
            });
    }
}

void OutgoingPostCreator::sendPost()
{
	if (!outgoingPostData) {
		return;
	}

    qCInfo(lcUploadTrace).nospace()
        << "POST_SUBMIT attachmentPaths="
        << outgoingPostData->attachmentPaths.size()
        << " attachmentIds=" << outgoingPostData->attachmentIds
        << " rootId=" << outgoingPostData->rootId
        << " pendingPostId=" << outgoingPostData->pendingPostId;

	const QString attachmentsLogStr(outgoingPostData->attachmentIds.isEmpty()
	                                    ? "" : " (+attachments)");
	QPointer<OutgoingPostCreator> guard(this);
    if (!backend && (outgoingPostData->postToEdit || outgoingPostData->pollData)) {
        failSend();
        return;
    }

	if (outgoingPostData->postToEdit) {
        auto& service = backend->postCreator();
		qDebug() << "Send post edit" << attachmentsLogStr;
		service.editPost(*outgoingPostData->postToEdit,
		                 outgoingPostData->message,
		                 outgoingPostData->attachmentIds,
		                 [guard, generation = sessionGeneration_](BackendPost* post) {
			if (!guard || guard->sessionGeneration_ != generation) {
				return;
			}
			if (post) {
				guard->finishSend(post->id);
			} else {
				guard->failSend();
			}
		});
	} else if (outgoingPostData->pollData) {
        auto& service = backend->postCreator();
		service.submitPoll(*channel, *outgoingPostData->pollData,
		                   [guard, generation = sessionGeneration_](bool success) {
			if (!guard || guard->sessionGeneration_ != generation) {
				return;
			}
			if (success) {
				guard->finishSend();
			} else {
				guard->failSend();
			}
		});
	} else {
		qDebug() << "Send post" << attachmentsLogStr;
        QList<PendingAttachment> pendingAttachments;
        const qsizetype attachmentCount =
            outgoingPostData->attachmentPaths.size();
        pendingAttachments.reserve(attachmentCount);
        for (qsizetype i = 0; i < attachmentCount; ++i) {
            PendingAttachment attachment;
            attachment.path = outgoingPostData->attachmentPaths.at(i);
            if (i < outgoingPostData->attachmentUploadIds.size()) {
                attachment.uploadId =
                    outgoingPostData->attachmentUploadIds.at(i);
            }
            if (i < outgoingPostData->attachmentIds.size()) {
                attachment.fileId =
                    outgoingPostData->attachmentIds.at(i);
            }
            pendingAttachments.push_back(std::move(attachment));
        }

        if (!outbox_) {
            failSend();
            return;
        }
        const QString pendingPostId =
            outbox_->enqueueMessage(
                *channel,
                outgoingPostData->message,
                pendingAttachments,
                outgoingPostData->rootId,
                outgoingPostData->replyToPostId,
                outgoingPostData->pendingPostId,
                outgoingPostData->metadata);
        if (pendingPostId.isEmpty()) {
            failSend();
            return;
        }

        // The local outbox row is now the user's immediate acknowledgement.
        // Release the composer before any network round trip; the outbox owns
        // delivery/retry/correlation from this point on.
        if (outgoingPostData->rootId.isEmpty())
            resetMessagePriority();
        finishSend(pendingPostId);
	}
}

void OutgoingPostCreator::onDragEnterEvent(QDragEnterEvent* event)
{
	if (event->mimeData()->hasUrls()) {
		event->acceptProposedAction();
	}
}

void OutgoingPostCreator::onDragMoveEvent(QDragMoveEvent* event)
{
	if (event->mimeData()->hasUrls()) {
		event->acceptProposedAction();
	}
}

void OutgoingPostCreator::onDropEvent(QDropEvent* event)
{
	if (isWaitingForPostServerResponse()) {
		qDebug() << "Cannot attach files while sending a post";
		return;
	}

	QStringList files;
	for (auto& url : event->mimeData()->urls()) {
		files.push_back(url.toLocalFile());
	}
	createAttachmentList(files);
}

void OutgoingPostCreator::onPostReceived(BackendPost& post)
{
	if (!outgoingPostData) {
		return;
	}

	if (outgoingPostData->postToEdit) {
		if (post.id != outgoingPostData->postToEdit->id) {
			return;
		}
	} else if (outgoingPostData->pollData) {
		// Matterpoll's generated post has no composer correlation token. Its HTTP
		// submit response is therefore the acknowledgement for this operation.
		return;
	} else if (outgoingPostData->pendingPostId.isEmpty()
	           || post.pending_post_id != outgoingPostData->pendingPostId) {
		return;
	}

	finishSend(post.id);
}

void OutgoingPostCreator::finishSend(const QString& confirmedPostId)
{
	if (!outgoingPostData) {
		return;
	}

	const bool wasEdit = outgoingPostData->postToEdit != nullptr;
	const bool wasPoll = outgoingPostData->pollData != nullptr;
	if (wasEdit) {
		emit postEditFinished();
	}

	qCInfo(lcUploadTrace).nospace()
        << "COMPOSER_SEND_FINISH postId=" << confirmedPostId;

#ifdef MATTERLEAST_VOICE_RECORDING
    // The outbox has acknowledged the post. Do not delete the source file
    // earlier: retrying a failed upload must retain its original path.
    for (const QString& path : outgoingPostData->attachmentPaths) {
        if (VoiceMessageRecorder::isOwnedVoiceFile(path)) {
            QFile::remove(path);
        }
    }
#endif
	outgoingPostData.reset();
	editResidencyLease.reset();
	sendFailed = false;

    if (!wasEdit && draftService && channel) {
        discardPersistentDraft();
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

    if (wasEdit) {
        restorePersistentDraft();
    }

	if (!wasEdit && !wasPoll && !confirmedPostId.isEmpty() && chatLogWidget) {
		chatLogWidget->followOwnPost(confirmedPostId);
	}
}

void OutgoingPostCreator::failAttachmentUpload(const QString& statusText)
{
    if (!outgoingPostData) {
        return;
    }

    // Upload failure is not an ambiguous post mutation. Return to the editable
    // draft instead of trapping the composer in retry-only mode. This also lets
    // the user remove a file rejected by server policy before sending again.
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
	if (!attachmentList) {
		attachmentList = new OutgoingAttachmentList(this);
		attachmentParent->insertWidget(0, attachmentList);

        connect(attachmentList,
                &OutgoingAttachmentList::fileAdded,
                this,
                [this](const QString& itemId, const QString& path) {
                    qCInfo(lcUploadTrace).nospace()
                        << "COMPOSER_ATTACHMENT_ADDED itemId=" << itemId
                        << " file=" << path;
                    startAttachmentUpload(itemId, path);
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
#ifdef MATTERLEAST_VOICE_RECORDING
                    // Only our recorder's own files are disposable.
                    if (VoiceMessageRecorder::isOwnedVoiceFile(path)) {
                        QFile::remove(path);
                    }
#endif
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

	attachButton->setDisabled(outgoingPostData != nullptr);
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
	sendButton->setDisabled(!sendButtonEnabled);
	sendButton->setToolTip(tooltipText);
}

#ifdef MATTERLEAST_VOICE_RECORDING
bool OutgoingPostCreator::canOfferVoiceRecording() const
{
    return backend && VoiceRecordingPolicy::canOfferMicrophone(
        !toPlainText().isEmpty(), attachmentList != nullptr,
        postToEdit != nullptr, outgoingPostData != nullptr)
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

	const QString message = toPlainText();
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
        auto* emojiButton = new QPushButton(flowHost);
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
    if (suppressDraftPersistence || !draftSaveTimer || !draftService || !channel
        || isEditingPost()) {
        return;
    }
    draftSaveTimer->start();
}

void OutgoingPostCreator::savePersistentDraftNow()
{
    if (suppressDraftPersistence || !draftService || !channel || isEditingPost()) {
        return;
    }

    auto& drafts = *draftService;
    const QString message = toPlainText();
    const QString replyToPostId =
        property(PostProps::ReplyToPostId).toString();
    if (!activeRecoveredDraftKey.isEmpty()) {
        QStringList attachmentPaths;
        if (attachmentList) {
            for (const OutgoingAttachmentItem& item : attachmentList->attachments()) {
                attachmentPaths.push_back(item.path);
            }
        }
        drafts.updateRecoveredDraft(
            activeRecoveredDraftKey, message, replyToPostId,
            attachmentPaths);
    } else {
        drafts.updateDraft(
            channel->id, root_id, message, replyToPostId);
    }
}

void OutgoingPostCreator::flushPersistentDraft()
{
    if (!draftService || !channel || isEditingPost()) {
        return;
    }

    if (draftSaveTimer && draftSaveTimer->isActive()) {
        draftSaveTimer->stop();
        savePersistentDraftNow();
    }

    if (activeRecoveredDraftKey.isEmpty()) {
        draftService->flushDraft(channel->id, root_id);
    }
}

void OutgoingPostCreator::discardPersistentDraft()
{
    if (draftSaveTimer) {
        draftSaveTimer->stop();
    }
    if (draftService && channel) {
        auto& drafts = *draftService;
        if (!activeRecoveredDraftKey.isEmpty()) {
            drafts.removeDraftByKey(activeRecoveredDraftKey);
            activeRecoveredDraftKey.clear();
        } else {
            drafts.removeDraft(channel->id, root_id);
        }
    }
}

void OutgoingPostCreator::restorePersistentDraft(const QString& draftKey)
{
    if (!draftService || !channel || isEditingPost() || outgoingPostData) {
        return;
    }

    // Switching between the ordinary conversation draft and a recovered
    // outbox draft must not discard edits still waiting in the debounce timer.
    // flushPersistentDraft() writes through the identity that is active before
    // we replace activeRecoveredDraftKey below.
    flushPersistentDraft();

    DraftEntry draft;
    auto& drafts = *draftService;
    const bool requestedRecovered = !draftKey.isEmpty();
    const bool found = requestedRecovered
        ? drafts.findDraftByKey(draftKey, draft)
        : drafts.findDraft(channel->id, root_id, draft);

    suppressDraftPersistence = true;
    releaseComposerAttachmentUploads();
    if (attachmentList) {
        attachmentParent->removeWidget(attachmentList);
        delete attachmentList;
        attachmentList = nullptr;
    }

    activeRecoveredDraftKey =
        found && draft.isRecovered() ? draft.key() : QString();
    if (found) {
        setPlainText(draft.message);
        setProperty(PostProps::ReplyToPostId, draft.replyToPostId);
        moveCursor(QTextCursor::End);
        if (draft.isRecovered() && !draft.attachmentPaths.isEmpty()) {
            QStringList paths = draft.attachmentPaths;
            createAttachmentList(paths);
        }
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
}

} /* namespace Mattermost */