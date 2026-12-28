/**
 * @file OutgoingPostCreator.h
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

#pragma once

#include <memory>
#include <QBoxLayout>
#include <QJsonObject>
#include <QDateTime>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTextCursor>

#include "MessageTextEditWidget.h"
#include "backend/PostResidencyLease.h"
#include "application/ComposerDraftSession.h"
#include "fwd.h"

class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QLabel;
class QEvent;
class QFrame;
class QJsonObject;
class QMimeData;
class QImage;
class QPushButton;
class QTimer;
class QVariantAnimation;
class QWidget;

namespace Mattermost {

struct BackendNewPollData;
struct OutgoingPostData;
struct OutgoingAttachmentItem;

class Account;
class ConversationsManager;
class ChatLogWidget;
class DraftService;
class PostRepository;
class PendingPostService;
class EmojiPickerWidget;
class EmojiRegistry;
class VoiceMessageRecorder;

class OutgoingPostCreator: public MessageTextEditWidget {
	Q_OBJECT
public:
	explicit OutgoingPostCreator (QWidget *parent = nullptr);
	~OutgoingPostCreator();
public:
	void init(Account& account,
	          BackendChannel& channel,
	          ChatLogWidget& chatLogWidget,
	          QBoxLayout* attachmentParent,
	          QLabel& statusLabel,
	          QPushButton& attachButton,
	          QPushButton& addEmojiButton,
	          QPushButton& sendButton);
    void checkPostingPermission();
    void focusForTyping()
    {
        // Qt does not send another FocusIn if the editor already has focus.
        if (hasFocus()) emit typingRequested();
        else {
            // A programmatic reply should not trigger the style's keyboard focus ring.
            QScopedValueRollback<bool> guard(requestingTypingFocus_, true);
            setFocus(Qt::OtherFocusReason);
        }
    }
    bool requestingTypingFocus() const { return requestingTypingFocus_; }
	void setRootId(QString id);
    const QString& inlineReplyRoot() const { return inlineRoot; }
    bool canReplyInline() { return !isReadOnly() && !isEditingPost() && !outgoingPostData; }
    void setInlineRoot(const QString& id) { inlineRoot = id; }
	const QString& rootId() const { return root_id; }
    void restorePersistentDraft(const QString& draftKey = QString());
    void flushPersistentDraft();
	QString pollCommandTeamId() const;
	void onDragEnterEvent (QDragEnterEvent* event);
	void onDragMoveEvent (QDragMoveEvent* event);
	void onDropEvent (QDropEvent* event);
	void setStatusLabelText (const QString& string);
	const BackendPost* editingPost() const { return postToEdit; }
    QList<OutgoingAttachmentItem> previewAttachments() const;
    bool beginScheduledEdit(const QJsonObject& post);
    bool isScheduledEditing() const { return !scheduledEdit_.isEmpty(); }
    QDateTime scheduledEditTime() const;
    bool isRecordingVoiceMessage() const;

public slots:
	void onAttachButtonClick ();
    void insertImages();
	void createPoll ();
    void showMessagePriorityMenu();
	void sendPostButtonAction ();
	void postEditInitiated (BackendPost& post);
	void cancelPostEdit ();
    void toggleInlineCode()
    {
        QTextCursor cursor = textCursor();
        const QString text = toPlainText();
        const int selectionStart = cursor.selectionStart();
        const int selectionEnd = cursor.selectionEnd();
        const bool multilineSelection = cursor.hasSelection()
            && text.mid(selectionStart, selectionEnd - selectionStart)
                   .contains(QLatin1Char('\n'));

        const int position = cursor.position();
        const int lineStartMarker = position > 0
            ? text.lastIndexOf(QLatin1Char('\n'), position - 1)
            : -1;
        const int lineStart = lineStartMarker + 1;
        int lineEnd = text.indexOf(QLatin1Char('\n'), position);
        if (lineEnd < 0) {
            lineEnd = text.size();
        }
        const bool blankCurrentLine = !cursor.hasSelection()
            && text.mid(lineStart, lineEnd - lineStart).trimmed().isEmpty();

        if (blankCurrentLine) {
            if (lineEnd > lineStart) {
                cursor.setPosition(lineStart);
                cursor.setPosition(lineEnd, QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
                setTextCursor(cursor);
            }
            MessageTextEditWidget::toggleCodeBlock();
        } else if (multilineSelection) {
            MessageTextEditWidget::toggleCodeBlock();
        } else {
            MessageTextEditWidget::toggleInlineCode();
        }
    }

signals:
    void typingRequested();
    void composerHiddenByPermission(bool hidden);
    void inlineReplySent(const QString& id);
	void postEditFinished ();
    void previewAttachmentsChanged();
    void scheduledEditChanged();

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool canInsertFromMimeData(const QMimeData* source) const override;
    void insertFromMimeData(const QMimeData* source) override;

private:
    bool requestingTypingFocus_ = false;
    static bool hasLocalFileUrls(const QMimeData* source);
    bool canAttachMimeFiles() const;
    bool attachDroppedFiles(const QMimeData* source);
    void attachFiles(QStringList files, bool insertMarkdown = false);
    void editImage(const QString& path, const QImage& image, bool insertMarkdown);
    void insertImageFiles(QStringList files);
    int maxPostSize() const;
    bool attachOversizedPaste(const QString& text);
    void bindSession(Backend* session);
    void cancelScheduledEdit();
    void submitScheduledEdit(qint64 time, bool sendNow = false);
	void createAttachmentList(QStringList& files);
    void startAttachmentUpload(const QString& itemId, const QString& path);
#ifdef MATTERLEAST_VOICE_RECORDING
    void startVoiceRecording();
    void finishVoiceRecording(bool send);
    bool canOfferVoiceRecording() const;
    void showVoiceRecordingError(const QString& message);
#endif
    bool hasAttachmentUploadsInProgress() const;
    bool hasAttachmentUploadFailures() const;
	void updateSendButtonState ();
	void setEditingVisual(bool editing);
	void setSendActivityText();
	void finishSend(const QString& confirmedPostId = QString());
	void failSend(const QString& statusText = QString());
    void schedulePersistentDraftSave();
    void savePersistentDraftNow();
    void discardPersistentDraft();
    void failBeforeAdmission(const QString& statusText);
    void releaseComposerAttachmentUploads();
    void syncInlineImageAttachmentReferences(
        const QString& removedAttachmentId = QString());
    void showRankedEmojiPopup();
    void positionRankedEmojiPopup();
    void scheduleRankedEmojiPopupHide();
    void hideRankedEmojiPopup();
    void destroyRankedEmojiPopup();
    void rebuildRankedEmojiButtons();
    void toggleEmbeddedEmojiPicker();
    void setEmbeddedEmojiPickerExpanded(bool expanded, bool animate = true);
    void ensureEmbeddedEmojiPicker();
    void destroyEmbeddedEmojiPicker();
    bool messagePriorityAvailable();
    QJsonObject currentPostMetadata() const;
    void resetMessagePriority();
    void updateMessagePriorityButtonState();
	bool isEditingPost() const;
	bool isCreatingPost ();
	bool isWaitingForPostServerResponse ();

	void submitComposer(qint64 scheduledAt = 0);
	void startSendPostSequence ();
	void prepareAndSendPost ();
	void sendPost ();

private:
	QPointer<Backend>					backend;
    QPointer<ConversationsManager> conversations_;
    QMetaObject::Connection uploadConnection_;
    QMetaObject::Connection sessionEndingConnection_;
    QMetaObject::Connection sessionDestroyedConnection_;
    quint64 sessionGeneration_ = 0;
    qint64 nextPermissionCheck_ = 0;
    bool checkingPermission_ = false;
    bool postingDenied_ = false;
    bool permissionLocked_ = false;
    QJsonObject scheduledEdit_;
    QString scheduledPreviousDraftKey_;
    bool scheduledEditBusy_ = false;
    ComposerDraftSession                draftSession;
    QPointer<PostRepository>             repository_;
    QPointer<PendingPostService>         outbox_;
    QPointer<EmojiRegistry>             _emojiRegistry;
    QMetaObject::Connection              _emojiAddedConnection;
	BackendChannel*						channel = nullptr;
	ChatLogWidget*						chatLogWidget = nullptr;
	QLabel*								statusLabel = nullptr;
	QPushButton*						attachButton = nullptr;
	QPushButton*						addEmojiButton = nullptr;
	QPushButton*						sendButton = nullptr;
	const BackendPost*					postToEdit;
	PostResidencyLease					editResidencyLease;
	OutgoingAttachmentList*				attachmentList;
	std::unique_ptr<OutgoingPostData> 	outgoingPostData;
	bool								sendFailed = false;
	QBoxLayout* 						attachmentParent = nullptr;
	QString inlineRoot;
    QString root_id;
    QTimer*                             draftSaveTimer = nullptr;
    QTimer*                             rankedEmojiHideTimer = nullptr;
    QTimer*                             rankedEmojiPickerDestroyTimer = nullptr;
    QVariantAnimation*                  rankedEmojiRevealAnimation = nullptr;
    QPointer<QFrame>                    rankedEmojiPopup;
    QPointer<QWidget>                   rankedEmojiContentRoot;
    QPointer<QWidget>                   rankedEmojiFlowHost;
    QPointer<QWidget>                   rankedEmojiPickerReveal;
    QPointer<EmojiPickerWidget>         embeddedEmojiPicker;
    bool                                rankedEmojiPickerExpanded = false;
    bool                                rankedEmojiPopupAbove = true;
    bool                                suppressDraftPersistence = false;
    QString                             messagePriority;
#ifdef MATTERLEAST_VOICE_RECORDING
    VoiceMessageRecorder*               voiceRecorder_ = nullptr;
    bool                                voicePointerHeld_ = false;
    bool                                voiceReleaseOutside_ = false;
    QString                             voiceOriginalPlaceholder_;
#endif
    bool                                priorityRequestedAck = false;
    bool                                priorityPersistentNotifications = false;
};

} /* namespace Mattermost */
