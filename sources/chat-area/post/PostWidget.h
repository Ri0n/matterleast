/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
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
#include <QPointer>

#include <functional>

#include <QDate>
#include <QJsonObject>
#include <QVector>
#include <QPair>
#include <QFont>
#include <QMargins>
#include <QPushButton>
#include <QSet>
#include <memory>
#include <vector>

#include "MessageContentWidget.h"
#include "backend/AttachmentService.h"
#include "backend/PostResidencyLease.h"
#include "backend/types/BackendPost.h"

class QCheckBox;
class QContextMenuEvent;
class QEvent;
class QFrame;
class QGraphicsOpacityEffect;
class QHBoxLayout;
class QLabel;
class QMouseEvent;
class QMoveEvent;
class QPaintEvent;
class QPropertyAnimation;
class QResizeEvent;
class QTimer;
class QSpacerItem;
class QTextBrowser;
class QToolButton;

namespace Ui {
class PostWidget;
}

class QAction;
class QMenu;

namespace Mattermost {

class ThreadFollowModel;

class Account;
class Backend;
class BackendUser;
class Storage;
class EmojiRegistry;
class BusyIndicatorWidget;
class QuotedPostPreview;
class PostAttachmentList;
class PostReactionList;
class PostPoll;
class ChatArea;
class PostListWidget;
class KTalkMeetingWidget;
class ReactionQuickBarController;
class ThreadSummaryWidget;

class PostWidget: public QWidget
{
    Q_OBJECT

public:
    enum class PresentationMode {
        Interactive,
        ReadOnlySnapshot,
        Pending,
    };

    explicit PostWidget(
        Account& account, BackendPost& post, QWidget* parent,
        ChatArea* chatArea,
        PresentationMode presentationMode = PresentationMode::Interactive);
    ~PostWidget();
    // Stop observing model/session state at logical removal, not DeferredDelete.
    void retirePresentation();
    bool presentationActive() const;
    void bindMessageContent(MessageContentWidget* content);
public:

    enum FormatType {
		messageOnly,
		entirePost
    };

    void setEdited (const QString& message);
    void updateReactions ();

    void markAsDeleted ();

    QString getSelectedText ();

    QString getMessageTimeString (uint64_t timestamp) const;
    QString formatForClipboardSelection (FormatType formatType) const;
    void clearTextSelection(const QWidget* receiver = nullptr);
    void activateDefault();
    bool handleAuthorClick(const QWidget* receiver);
    QWidget* threadHintAnchor() const;
    QWidget* menuHintAnchor() const;
    QWidget* headerHintAnchor(const QList<QTextBrowser*>& browsers) const;
    static QPushButton* createThreadButton(QWidget* parent);
    enum class Collection { None, Standard, Saved, Pinned };
    void setCollection(Collection collection, std::function<void()> deleteDraft = {});
    void openHintMenu(const QPoint& globalPos);
    bool scheduledActionsEnabled() const { return scheduledActions_; }
    bool containsDefaultClick(const QPoint& position) const;
    // Comfortable timeline width including post chrome, not sidebar or window
    // decorations. Modern currently uses the same reading width as Bubble.
    static int comfortableTimelineWidth(const QFont& font, const QPaintDevice* device, int columns);
    void setWholeMessageSelectionMode(bool enabled);
    void setWholeMessageSelected(bool selected);
    void setHovered(bool hovered, bool immediate = false);
    /** Render a server-originated, session-only out-of-channel mention hint. */
    void setEphemeralMentionNotice(const QJsonObject& ephemeralPost);

    /**
     * Presentation-only grouping state. This is deliberately mutable: source
     * paging/filtering/removal can change which post immediately precedes this
     * widget without recreating the post itself.
     */
    void setAuthorRunContinuation(bool continuation);
    // List-only date separator. Does not create or affect a semantic post.
    void setDayBoundary(const QDate& day);
    void setUnreadBoundary(bool visible);
    void setShowFullTimestamp(bool enabled);
    void enableScheduledActions();
    // @test-support Verify author grouping across retained rows after paging and removal.
    bool authorRunContinuation() const { return authorRunContinuation_; }

    bool wholeMessageSelectionMode() const { return wholeMessageSelectionMode_; }
    bool hasMessageHighlight() const;
    void refreshMessageInk();
    QList<QPointer<MessageContentWidget>> structuredContent_;
    // @test-support Check drag selection across thread boundaries independently of theme colors.
    bool wholeMessageSelected() const { return wholeMessageSelected_; }

    void clearMessageText ();

    void addThreadButton();
    Account* account() const;
    Backend* session() const;
    EmojiRegistry& emojiRegistry() const;

    void prepareInlineAttachmentContext(bool showPreviews = true)
    {
        if (!messageContent) {
            return;
        }

        QSet<QString> imageFileIds;
        for (const BackendFile& file : post.files) {
            if (file.mimeType.startsWith(
                    QStringLiteral("image"), Qt::CaseInsensitive)) {
                imageFileIds.insert(file.id);
            }
        }

        const QPointer<AttachmentService> attachmentService(&this->attachmentService());
        messageContent->setInlineAttachmentContext(
            imageFileIds,
            [attachmentService](
                const QString& fileId,
                bool thumbnail,
                MessageContentWidget::InlineImageDataCallback callback) {
                if (!attachmentService) {
                    if (callback) callback({});
                } else if (thumbnail) {
                    attachmentService->retrieveThumbnail(fileId, callback);
                } else {
                    attachmentService->retrievePreview(fileId, callback);
                }
            }, showPreviews);

    }

    bool isAttachmentRenderedInline(const QString& fileId) const
    {
        return messageContent
            && messageContent->inlineAttachmentFileIds().contains(fileId);
    }

    void setPendingAttachmentLabels(const QHash<QString, QString>& labels);
    void setPendingDeliveryPresentation(const QString& statusText,
                                        bool failed,
                                        std::function<void()> retry,
                                        std::function<void()> cancel);

    BackendPost&						post;
    QString								hoveredLink;
    QPushButton*						threadButton;

public slots:
    void openThreadWindow();
    void openThreadInNewTab();

private slots:
    void on_authorAvatar_clicked();

signals:
    // Collection rows delegate their default activation to the existing jump action.
    void defaultActivated();
    void timestampActivated();
    void scheduledDeleteRequested();
    void networkActionsChanged();
	void dimensionsChanged ();
    void wholeMessageSelectionToggled(const QString& postId, bool selected);
    void markUnreadRequested(const QString& postId);
    /** Drop an ephemeral hint from the owning chat after successful invites. */
    void ephemeralInviteDismissed(quint64 originalCreateAt);

protected:
    bool hasUnreadBoundary() const
    {
        return unreadBoundaryWidget_ && !unreadBoundaryWidget_->isHidden();
    }
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    friend class ReactionQuickBarController;
    friend class PostListWidget;

    void showPostContextMenu(const QPoint& globalPos, bool resolveHit = true);
    void handleThreadMiddleClick();
    void beginQuotedReply();
    QString postThreadFollowTeam() const;
    ThreadFollowModel* threadFollowModel();
    void bindFollowAffordance(QPushButton* button);
    QAction* addThreadFollowAction(QMenu& menu);
    void toggleThreadFollowing();
    void showThreadFollowFailure();
    static QString threadFollowActionText(bool known, bool following, bool loading, bool resolveOnClick = false);
    static QPushButton* createReactionGroup(QHBoxLayout* actions, QWidget*& slot);
    static QPushButton* createHoverButton(QWidget* parent, const QString& resource, const QString& tooltip);
    static QPushButton* createThreadFollowButton(QWidget* parent);
    void inviteEphemeralMentionedUsers();
    bool supportsHoverActions() const { return presentationMode_ == PresentationMode::Interactive || deleteDraft_; }
    bool refreshHoverVisibility();
    void animateHoverActions(bool visible, bool immediate = false);
    void positionHoverActions();
    void updateHoverActionsPalette();
    void refreshSaveAffordance();
    PostListWidget* postListWidget() const;
    void updateTimestampPresentation();
    void updateTimestampPalette();
    int headerMarkerIndex() const;
    void updateEditedIndicator();
    void updatePriorityIndicator();
    void setThreadFollowed(bool followed);
    void updateFollowIndicator();
    void updateFollowPixmap();
    void updateReceiptIndicator();
    void updateContinuationChrome(bool showTime);
    void applyChatTheme(const QString& theme);
    void updateBubbleWidth();
    void updateHeaderLayout();
    void scheduleBubbleFooter();
    void updateBubbleFooter();
    void rebuildPostRow(bool trailing);
    int bubbleMaximumWidth() const;
    bool bubbleShouldTrail(int maximumWidth) const;
    void refreshBubbleColors();
    bool bubbleOutgoing() const;
    int hoverAnchorRight() const;
    void updateDayBoundaryTheme();
    int presentationHeaderHeight() const;
    bool usesRelativeTimestamp() const;
    void ensureAuthor(bool openProfile = false);
    void refreshDirectoryName(bool request = true);
    void setAuthor(const BackendUser* user);
    void bindSession(Backend* session);
    void updateAuthorAvatar();
    void updateAuthorStatusEmoji();
    void createReactionList();
    void connectReactionActions();
    void ensureEngagementRow();
    void updateEngagementRow();
    int inlineEngagementGap() const;
    int inlineEngagementWidth() const;
    void updateEngagementRowMetrics();
    void connectMessageLinks(MessageContentWidget* content);
    void refreshMentionLinks();
    void refreshPermalinkPreviews();
    void refreshForwardedInfo();
    void refreshCallActions();
    void openUserProfile(const QString& username);
    void openGroupMention(const QString& groupId);
    void applyChatFont(const QString& serializedFont,
                       bool notifyGeometry = true);
    QString mentionTeamId() const;
    Storage& storage() const;
    AttachmentService& attachmentService() const;

    QPointer<Account>                  _account;
    QPointer<Backend>                  session_;
    QObject*                           sessionConnections_ = nullptr;
    QPointer<const BackendUser>        boundAuthor_;
    bool                               authorDialogPending_ = false;
    QObject*                           presentationConnections_ = nullptr;
    bool                               presentationRetired_ = false;
    PostResidencyLease                 residencyLease;
    Ui::PostWidget*						ui;
    std::unique_ptr<QuotedPostPreview>    quotedReplyPreview;
    std::vector<std::unique_ptr<QuotedPostPreview>> permalinkPreviews;
    std::unique_ptr<PostAttachmentList>	attachments;
    std::unique_ptr<PostPoll>			poll;
    std::unique_ptr<PostReactionList>	reactions;
    std::unique_ptr<KTalkMeetingWidget> ktalkMeeting_;
    MessageContentWidget*				messageContent;
    QPointer<ChatArea>                  parentChatArea;
    PresentationMode                    presentationMode_ = PresentationMode::Interactive;
    ThreadSummaryWidget*                threadSummary = nullptr;
    QWidget*                            callActions_ = nullptr;
    QPushButton*                        callPrimary_ = nullptr;
    QPushButton*                        callDecline_ = nullptr;
    QWidget*                            engagementRow_ = nullptr;
    QHBoxLayout*                        engagementLayout_ = nullptr;
    QCheckBox*                         wholeMessageCheck_ = nullptr;
    BusyIndicatorWidget*               pendingDeliveryIndicator_ = nullptr;
    bool                               pendingFailed_ = false;
    QWidget*                           pendingDeliveryRow_ = nullptr;
    QWidget*                           ephemeralMentionRow_ = nullptr;
    QLabel*                            ephemeralMentionLabel_ = nullptr;
    QLabel*                            ephemeralMentionFeedback_ = nullptr;
    QToolButton*                       ephemeralMentionInviteButton_ = nullptr;
    QVector<QPair<QString, QString>>   ephemeralInviteCandidates_;
    QString                            ephemeralMentionId_;
    QLabel*                            pendingDeliveryLabel_ = nullptr;
    QPushButton*                       pendingRetryButton_ = nullptr;
    QPushButton*                       pendingCancelButton_ = nullptr;
    std::function<void()>              pendingRetry_;
    Collection collection_ = Collection::None;
    QPushButton* unpinAffordance_ = nullptr;
    void requestPin(bool pinned);
    bool isSavedMessage() const;
    std::function<void()> deleteDraft_;
    std::function<void()>              pendingCancel_;
    QFrame*                            hoverActions_ = nullptr;
    QWidget*                           reactionQuickBarSlot_ = nullptr;
    QPushButton*                       inlineThreadButton_ = nullptr;
    void refreshInlineThreadButton();
    QPushButton*                       threadAffordance_ = nullptr;
    QPushButton*                       reactionAffordance_ = nullptr;
    QPushButton*                       replyAffordance_ = nullptr;
    QPushButton*                       followAffordance_ = nullptr;
    QMetaObject::Connection            followAffordanceConnection_;
    QMetaObject::Connection            followAffordancePendingConnection_;
    QMetaObject::Connection            followAffordanceRecoveryConnection_;
    ThreadFollowModel*                  postThreadFollow_ = nullptr;
    QPushButton*                       saveAffordance_ = nullptr;
    QPushButton*                       moreAffordance_ = nullptr;
    QLabel*                            continuationTime_ = nullptr;
    QLabel*                            editedIndicator_ = nullptr;
    QLabel*                            priorityIndicator_ = nullptr;
    bool                               threadFollowed_ = false;
    qreal                              followIndicatorDpr_ = 0;
    QLabel*                            followIndicator_ = nullptr;
    QLabel*                            receiptIndicator_ = nullptr;
    QLabel*                            statusEmojiLabel_ = nullptr;
    QLabel*                            forwardedInfoLabel_ = nullptr;
    QString                            requestedForwardedAuthorId_;
    QWidget*                           dayBoundaryWidget_ = nullptr;
    QLabel*                            dayBoundaryLabel_ = nullptr;
    QDate                              dayBoundaryDate_;
    QWidget*                           unreadBoundaryWidget_ = nullptr;
    QLabel*                            unreadBoundaryLabel_ = nullptr;
    bool                               fullTimestampVisible_ = false;
    bool                               scheduledActions_ = false;
    QGraphicsOpacityEffect*            hoverActionsOpacity_ = nullptr;
    QPropertyAnimation*                hoverActionsAnimation_ = nullptr;
    QTimer*                            hoverActionsHideTimer_ = nullptr;
    QTimer*                            timestampRefreshTimer_ = nullptr;
    bool                               hoverActionsWanted_ = false;
    bool                               hovered_ = false;
    bool                               wholeMessageSelectionMode_ = false;
    bool                               wholeMessageSelected_ = false;
    bool                                authorRunContinuation_ = false;
    QMargins                             normalRowMargins_;
    QSpacerItem*                        bubbleHeaderSpacer_ = nullptr;
    bool                                bubbleFooterPending_ = false;
    bool                                bubbleTheme_ = false;
    bool                                bubbleTrailing_ = false;
    bool                                bubbleAllowTrailing_ = true;
    QColor                              bubbleIncomingColor_;
    QColor                              bubbleOutgoingColor_;
    bool                                requestedAuthorRunContinuation_ = false;
    QFont                              chatFont_;
};

} /* namespace Mattermost */
