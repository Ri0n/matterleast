#include "ui/FocusColor.h"
#include "backend/ActiveDirectory.h"
#include "ui/ContextMenus.h"
#include <array>
#include "navigation/ThreadNavigationOptions.h"
#include <algorithm>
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

#include "PostWidget.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "backend/FollowingModel.h"
#include "backend/ThreadFollowService.h"
#include "plugins/PluginManager.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QTextBlock>
#include <QTextDocument>
#include <QSignalBlocker>
#include <QPropertyAnimation>
#include <QPainter>
#include <QPainterPath>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QIcon>
#include <QLabel>
#include <QCheckBox>
#include <QCursor>
#include <QDateTime>
#include <QDebug>
#include <QDrag>
#include <QEvent>
#include <QFrame>
#include <QFontMetrics>
#include <QFontInfo>
#include <QLoggingCategory>
#include <QLocale>
#include <QMenu>
#include <QKeyEvent>
#include <QHash>
#include <QMessageBox>
#include <QVersionNumber>
#include "backend/PostCreateService.h"
#include "widgets/PostTimeMenu.h"
#include <QMimeData>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QTextCursor>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include "MessageContentWidget.h"
#include "ForwardPostDialog.h"
#include "Settings.h"
#include "graphics/AppearancePalette.h"
#include "graphics/BubbleSurface.h"
#include "options/AppearanceScheme.h"
#include "ui/ApplicationAppearance.h"
#include "PostPermalinkService.h"
#include "PostForwardPolicy.h"
#include "PostTimestampPresentation.h"
#include "PostDateBoundaryPresentation.h"
#include "ReactionChipStyle.h"
#include "ThreadSummaryWidget.h"
#include "UserMentionLinkifier.h"
#include "attachments/AttachedImageFile.h"
#include "build-config.h"
#if BUILD_MULTIMEDIA
#include "attachments/AttachedVideoFile.h"
#endif
#include "attachments/AttachmentBatchSave.h"
#include "attachments/AttachedBinaryFile.h"
#include "attachments/PostAttachmentList.h"
#include "attachments/PostPoll.h"
#include "backend/Backend.h"
#include "backend/ReadReceiptService.h"
#include "backend/MentionGroupService.h"
#include "chat-area/outgoing-post/MentionAutocomplete.h"
#include "backend/PostProps.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/ChatArea.h"
#include "chat-area/PostListWidget.h"
#include "chat-area/QuotedPostPreview.h"
#include "chat-area/QuotedReplyController.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/ThreadWindowTitle.h"
#include "choose-emoji-dialog/ChooseEmojiDialog.h"
#include "info-dialogs/UserProfileDialog.h"
#include "integrations/KTalkMeetingWidget.h"
#include "navigation/AppNavigationService.h"
#include "options/MLOptions.h"
#include "reactions/PostReactionList.h"
#include "ui/AvatarUtils.h"
#include "ui/BusyIndicator.h"
#include "ui/IconUtils.h"
#include "../InlineThreadExcerpt.h"
#include "ui/CompactPushButton.h"
#include "ui/TextLinkButton.h"
#include "ui/ThemeIconWidgets.h"
#include "application/ThreadFollowModel.h"
#include "ui/EmojiFont.h"
#include "ui/UserStatusEmoji.h"
#include "ui/HoverEmoji.h"
#include "ui_PostWidget.h"

namespace Mattermost {

Q_LOGGING_CATEGORY(bubbleGeometryLog, "mattermost.chat.bubble", QtWarningMsg)


namespace {
// A bubble's ignored horizontal size policy can make Qt probe a zero-width
// post for sizeHint(), charging one line per reaction. PostReactionList
// already publishes the wrapped minimum height at its actual width.
class EngagementLayout final : public QHBoxLayout
{
public:
    using QHBoxLayout::QHBoxLayout;
    bool hasHeightForWidth() const override { return false; }
};

QString savedPostIconPath(bool saved)
{
    return saved ? QStringLiteral(":/icons/bookmark-filled") : QStringLiteral(":/icons/bookmark");
}

QString internalLinkValue(const QUrl& url)
{
    QString value = url.path();
    while (value.startsWith(QLatin1Char('/'))) {
        value.remove(0, 1);
    }
    return value;
}

QString quotedPostId(const BackendPost& post)
{
    return post.props.toObject()
        .value(QString::fromLatin1(PostProps::ReplyToPostId)).toString();
}

QString displayMessage(const BackendPost& post, const QString& wireMessage)
{
    if (post.isDeleted) {
        return post.poll ? QStringLiteral("(Poll deleted)")
                         : QStringLiteral("(Message deleted)");
    }
    const QString text = quotedPostId(post).isEmpty()
        ? wireMessage : QuotedReplyFormat::stripFallback(wireMessage);
    return textWithPermalinkPreview(text, post.embeds);
}


void updateAuthorNameColor(QLabel* authorName, bool ownPost,
                           const QPalette& basePalette)
{
    if (!authorName) {
        return;
    }

    QColor color = selectionColors().messageText;
    if (!color.isValid()) color = basePalette.color(QPalette::WindowText);
    if (ownPost) {
        color = basePalette.color(QPalette::Link);
    }

    QPalette authorPalette = authorName->palette();
    authorPalette.setColor(QPalette::WindowText, color);
    authorPalette.setColor(QPalette::Text, color);
    authorName->setPalette(authorPalette);
}

} // namespace

static void refreshEmbeddedSelection(MessageContentWidget* content)
{
    const auto& roles = selectionColors();
    const auto apply = [&](QWidget* editor) {
        auto palette = editor->palette();
        const auto inherited = content->palette();
        palette.setColor(QPalette::Highlight, roles.chatTextSelection.isValid()
            ? roles.chatTextSelection : inherited.color(QPalette::Highlight));
        palette.setColor(QPalette::HighlightedText, roles.chatTextSelectionText.isValid()
            ? roles.chatTextSelectionText : inherited.color(QPalette::HighlightedText));
        editor->setPalette(palette);
    };
    for (auto* editor : content->findChildren<QPlainTextEdit*>()) apply(editor);
    for (auto* browser : content->findChildren<QTextBrowser*>())
        if (browser->objectName() != QLatin1String("messageRichText")) apply(browser);
}

PostWidget::PostWidget(Account& account,
                       BackendPost& post,
                       QWidget* parent,
                       ChatArea* chatArea,
                       PresentationMode presentationMode)
    : QWidget(parent)
    , post(post)
    , threadButton(nullptr)
    , _account(&account)
    , session_(account.backend())
    , presentationConnections_(new QObject(this))
    , residencyLease(account.posts().leasePost(post))
    , ui(new Ui::PostWidget)
    , messageContent(nullptr)
    , parentChatArea(chatArea)
    , presentationMode_(presentationMode)
{
    if (!residencyLease) {
        qFatal("PostWidget requires an owned BackendPost body");
    }
    ui->setupUi(this);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    connect(this, &PostWidget::dimensionsChanged, this, &PostWidget::updateBubbleWidth);
    normalRowMargins_ = ui->horizontalLayout_2->contentsMargins();
    // postRootLayout has zero spacing for day dividers. Qt inherits that zero
    // for this nested row unless explicitly overridden, placing text flush
    // against the 48px avatar. Match the existing left avatar inset.
    ui->horizontalLayout_2->setSpacing(normalRowMargins_.left());

    // Match Mattermost header geometry: author and timestamp form one compact
    // left-aligned cluster, with the remaining width trailing after them.
    ui->authorName->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    statusEmojiLabel_ = new QLabel(this);
    statusEmojiLabel_->setObjectName(QStringLiteral("authorCustomStatusEmoji"));
    statusEmojiLabel_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    ui->horizontalLayout->insertWidget(
        ui->horizontalLayout->indexOf(ui->authorName) + 1,
        statusEmojiLabel_, 0, Qt::AlignVCenter);
    statusEmojiLabel_->hide();
    if (chatArea && chatArea->inlineThreads()) {
        connect(&ThreadAppearance::instance(), &ThreadAppearance::changed, this, [this] {
            refreshInlineThreadButton();
            update();
        });
    }
    if (chatArea && chatArea->inlineThreads() && !post.root_id.isEmpty()) {
        ui->postRootLayout->setContentsMargins(12, 0, 0, 0);
        const int index = ui->horizontalLayout->indexOf(ui->time) + 1;
        inlineThreadButton_ = createThreadButton(this);
        inlineThreadButton_->setObjectName(QStringLiteral("inlineThreadButton"));
        refreshInlineThreadButton();
        connect(inlineThreadButton_, &QPushButton::clicked, this, &PostWidget::openThreadWindow);
        ui->horizontalLayout->insertWidget(index, inlineThreadButton_, 0, Qt::AlignVCenter);
        ui->horizontalLayout->insertWidget(index + 1,
            new InlineThreadExcerpt(account, chatArea->getChannel(), post.root_id, ThreadExcerptMode::Compact, this), 1);
    }
    ui->time->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    ui->time->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui->horizontalLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    // Font-sensitive utility widgets (pending delivery, reactions, thread
    // summary) must be constructed against the final chat font. Constructing
    // them first with QApplication/default metrics and applying CHAT_FONT only
    // at the end gives the row a transient larger sizeHint, which LongList can
    // legitimately measure before the subsequent FontChange/layout settles.
    auto* chatFontOption = MLOptions::instance()->optionObject<QString>(
        CHAT_FONT, font().toString());
    applyChatFont(chatFontOption->value().toString(), false);

    connect(&emojiRegistry(),
            &EmojiRegistry::customEmojiAdded,
            presentationConnections_, [this](const QString& name) {
        // Reaction identity is already complete in BackendPost. Registry changes
        // affect presentation only, so repaint a matching named reaction without
        // rewriting its semantic key.
        if (this->post.reactions.find(name) != this->post.reactions.end()) {
            updateReactions();
        }
        if (this->post.author
            && UserStatusEmoji::name(*this->post.author) == name) {
            updateAuthorStatusEmoji();
        }
    });

    if (presentationMode_ == PresentationMode::Interactive) {
        if (!postListWidget()) {
        // Standalone post widgets retain their local action surface. Rows in
        // PostListWidget use its one shared, viewport-owned toolbar instead.
        // Post actions are an overlay, not part of row geometry. Parent the
        // surface to the LongList viewport so it may float slightly above this
        // row without being clipped by PostWidget.
        QWidget* overlayHost = parentWidget() ? parentWidget() : this;
        hoverActions_ = new QFrame(overlayHost);
        hoverActions_->setObjectName(QStringLiteral("postHoverActions"));
        hoverActions_->setFrameShape(QFrame::NoFrame);
        hoverActions_->setAutoFillBackground(false);
        updateHoverActionsPalette();
        hoverActions_->hide();
        hoverActions_->installEventFilter(this);

        auto* actionsLayout = new QHBoxLayout(hoverActions_);
        actionsLayout->setContentsMargins(3, 2, 3, 2);
        actionsLayout->setSpacing(1);

        const auto makeActionButton = [this, actionsLayout](
                const QString& resource, const QString& tooltip) {
            auto* button = createHoverButton(hoverActions_, resource, tooltip);
            button->installEventFilter(this);
            actionsLayout->addWidget(button);
            return button;
        };

        reactionAffordance_ = createReactionGroup(actionsLayout, reactionQuickBarSlot_);
        reactionAffordance_->installEventFilter(this);
        reactionAffordance_->setProperty(
            "matterleastPostOwner",
            QVariant::fromValue(static_cast<QObject*>(this)));
        connect(reactionAffordance_, &QPushButton::clicked, this, [this] {
            if (!session()) return;
            QPointer<PostWidget> guard(this);
            ChooseEmojiDialog::showFor(emojiRegistry(), session(), *this, [guard](Emoji emoji) {
                if (guard && guard->session())
                    guard->session()->reactToPost(guard->post, emoji.name, Backend::ReactionAction::EnsureAdded);
            });
        });

        const bool canThread =
            parentChatArea && !parentChatArea->isThread && post.root_id.isEmpty();
        if (canThread) {
            threadAffordance_ = makeActionButton(QStringLiteral(":/icons/message-balloon"), tr("Open thread"));
            connect(threadAffordance_, &QPushButton::clicked,
                    this, &PostWidget::openThreadWindow);
        }

        if (parentChatArea) {
            replyAffordance_ = makeActionButton(QStringLiteral(":/icons/reply"), tr("Reply"));
            replyAffordance_->setObjectName(QStringLiteral("postReplyButton"));
            connect(replyAffordance_, &QPushButton::clicked, this, &PostWidget::beginQuotedReply);
            if (canThread) {
                followAffordance_ = createThreadFollowButton(hoverActions_);
                followAffordance_->installEventFilter(this);
                actionsLayout->addWidget(followAffordance_);
                connect(followAffordance_, &QPushButton::clicked,
                        this, &PostWidget::toggleThreadFollowing);
            }
        }

        saveAffordance_ = makeActionButton(QStringLiteral(":/icons/bookmark"), tr("Save message"));
        saveAffordance_->setObjectName(QStringLiteral("postSaveButton"));
        refreshSaveAffordance();
        connect(saveAffordance_, &QPushButton::clicked, this, [this] {
            if (session() && !this->post.isDeleted) {
                session()->setPostSaved(this->post.id, !isSavedMessage());
            }
        });

        moreAffordance_ = makeActionButton(QStringLiteral(":/icons/more-horizontal"), tr("More actions"));
        connect(moreAffordance_, &QPushButton::clicked, this, [this] {
            if (moreAffordance_) {
                showPostContextMenu(moreAffordance_->mapToGlobal(
                    QPoint(0, moreAffordance_->height())));
            }
        });

        hoverActionsOpacity_ = new QGraphicsOpacityEffect(hoverActions_);
        hoverActionsOpacity_->setOpacity(0.0);
        hoverActions_->setGraphicsEffect(hoverActionsOpacity_);
        hoverActionsAnimation_ = new QPropertyAnimation(
            hoverActionsOpacity_, "opacity", this);
        hoverActionsAnimation_->setDuration(120);
        connect(hoverActionsAnimation_, &QPropertyAnimation::finished,
                this, [this] {
            if (hoverActions_ && !hoverActionsWanted_) {
                hoverActions_->hide();
            }
        });

        hoverActionsHideTimer_ = new QTimer(this);
        hoverActionsHideTimer_->setSingleShot(true);
        hoverActionsHideTimer_->setInterval(160);
        connect(hoverActionsHideTimer_, &QTimer::timeout, this, [this] {
            if (hovered_ || (hoverActions_ && hoverActions_->underMouse())) {
                return;
            }
            hoverActionsWanted_ = false;
            updateContinuationChrome(false);
            if (!hoverActions_ || !hoverActionsOpacity_
                || !hoverActionsAnimation_) {
                return;
            }
            hoverActionsAnimation_->stop();
            hoverActionsAnimation_->setStartValue(
                hoverActionsOpacity_->opacity());
            hoverActionsAnimation_->setEndValue(0.0);
            hoverActionsAnimation_->start();
        });

        }

        continuationTime_ = new QLabel(this);
        continuationTime_->setObjectName(QStringLiteral("continuationTime"));
        continuationTime_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        continuationTime_->setFixedWidth(48);
        continuationTime_->setFont(ui->time->font());
        continuationTime_->hide();
    }
	ui->authorAvatar->setFrameShape(QFrame::NoFrame);
	ui->authorName->setText(post.getDisplayAuthorName());

    if (presentationMode_ == PresentationMode::Pending) {
        pendingDeliveryIndicator_ = new BusyIndicatorWidget(ui->postBody);
        pendingDeliveryIndicator_->setObjectName(QStringLiteral("pendingDeliveryIndicator"));
        pendingDeliveryIndicator_->setToolTip(tr("Sending"));
        pendingDeliveryIndicator_->setAccessibleName(tr("Message is sending"));
        ui->postBody->installEventFilter(this);
    }

    updateAuthorNameColor(ui->authorName, post.isOwnPost(), palette());

	messageContent = new MessageContentWidget(this);
    followApplicationAppearance(messageContent, [this] {
        updateAuthorNameColor(ui->authorName, this->post.isOwnPost(), palette());
        updateTimestampPalette();
        refreshMessageInk();
        update();
        refreshEmbeddedSelection(messageContent);
        for (const auto& content : structuredContent_)
            if (content) refreshEmbeddedSelection(content);
        updateHoverActionsPalette();
    });
    bindMessageContent(messageContent);
    messageContent->setExternalImageService(&attachmentService());
    const int messageIndex = ui->verticalLayout->count();
    ui->verticalLayout->addWidget(messageContent);
	messageContent->setMessage(displayMessage(post, post.message));
    if (presentationMode_ == PresentationMode::Interactive
        && post.type == QLatin1String("custom_calls")
        && PluginManager::instance()) {
        auto& calls = *PluginManager::instance();
        callActions_ = new QWidget(this);
        auto* layout = new QHBoxLayout(callActions_);
        layout->setContentsMargins(0, 0, 0, 0);
        callPrimary_ = new QPushButton(callActions_);
        callDecline_ = new QPushButton(tr("Decline"), callActions_);
        callPrimary_->setObjectName(QStringLiteral("acceptIncomingCall"));
        callDecline_->setObjectName(QStringLiteral("declineIncomingCall"));
        layout->addWidget(callPrimary_);
        layout->addWidget(callDecline_);
        layout->addStretch();
        ui->verticalLayout->insertWidget(messageIndex + 1, callActions_);
        connect(&calls, &PluginManager::incomingCallStarted, presentationConnections_,
                [this] { refreshCallActions(); });
        connect(&calls, &PluginManager::incomingCallClosed, presentationConnections_,
                [this] { refreshCallActions(); });
        connect(&calls, &PluginManager::callsSnapshotChanged, presentationConnections_,
                [this] { refreshCallActions(); });
        connect(&calls, &PluginManager::callsAvailabilityChanged, presentationConnections_,
                [this] { refreshCallActions(); });
        connect(callPrimary_, &QPushButton::clicked, this, [this] {
            if (presentationActive() && session() && PluginManager::instance()
                && !this->post.isDeleted && !this->post.hidden)
                PluginManager::instance()->activateCallCard(_account->id(), this->post.channel_id, this->post.id,
                    callPrimary_->property("callAction").toString(), presentationConnections_,
                    [this] { return presentationActive() && session() && !this->post.isDeleted && !this->post.hidden; });
        });
        connect(callDecline_, &QPushButton::clicked, this, [this] {
            if (presentationActive() && session() && PluginManager::instance()
                && !this->post.isDeleted && !this->post.hidden)
                PluginManager::instance()->activateCallCard(_account->id(), this->post.channel_id, this->post.id,
                    QStringLiteral("decline"), presentationConnections_);
        });
        refreshCallActions();
    }
    refreshForwardedInfo();
	refreshPermalinkPreviews();
    updateTimestampPresentation();
    updateTimestampPalette();

    if (parentChatArea && parentChatArea->isThread) {
        // Every materialized thread row observes the same persistent setting.
        // Updating a label in place preserves scroll anchors and avoids
        // reloading any thread history (including detached thread windows).
        auto* formatOption = MLOptions::instance()->optionObject<bool>(
            THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
        timestampRefreshTimer_ = new QTimer(this);
        timestampRefreshTimer_->setObjectName(
            QStringLiteral("threadTimestampRefreshTimer"));
        timestampRefreshTimer_->setSingleShot(true);
        const auto updateRefreshTimer = [this] {
            if (usesRelativeTimestamp() && !fullTimestampVisible_) {
                timestampRefreshTimer_->start(
                    PostTimestampPresentation::threadRefreshIntervalMs(
                        static_cast<qint64>(this->post.create_at)));
            } else {
                timestampRefreshTimer_->stop();
            }
        };
        connect(timestampRefreshTimer_, &QTimer::timeout, this,
                [this, updateRefreshTimer] {
            updateTimestampPresentation();
            updateRefreshTimer();
        });
        connect(formatOption, &MLOptionObject::changed, presentationConnections_,
                [this, updateRefreshTimer](const QVariant&) {
            updateTimestampPresentation();
            updateRefreshTimer();
            ui->horizontalLayout->invalidate();
            updateGeometry();
        });
        updateRefreshTimer();
    }

    if (presentationMode_ != PresentationMode::Pending
        && !post.isDeleted && KTalkMeetingWidget::supports(post)) {
        auto meeting = std::make_unique<KTalkMeetingWidget>(session(), post, this);
        if (meeting->isValid()) {
            ktalkMeeting_ = std::move(meeting);
            ui->verticalLayout->insertWidget(
                messageIndex + 1, ktalkMeeting_.get(), 0, Qt::AlignLeft);
        }
    }

    if (post.author && !session())
        setAuthor(post.author);

    const QString replyPostId = quotedPostId(post);
    if (!post.isDeleted && !replyPostId.isEmpty() && parentChatArea) {
        BackendPost* quotedPost = parentChatArea->channel.postIdToPost.value(replyPostId, nullptr);
        if (quotedPost && quotedPost != &post) {
            quotedReplyPreview = std::make_unique<QuotedPostPreview>(this, 2);
            quotedReplyPreview->setPost(*quotedPost);
            connect(quotedReplyPreview.get(), &QuotedPostPreview::dimensionsChanged,
                    this, &PostWidget::dimensionsChanged);
            quotedReplyPreview->setActivatedCallback([this, replyPostId] {
                if (_account) _account->navigation().openPost(replyPostId);
            });
            ui->verticalLayout->insertWidget(1, quotedReplyPreview.get());
        } else {
            QPointer<PostWidget> guard(this);
            account.posts().loadPost(
                replyPostId,
                [guard, replyPostId](const PostRepository::PostResult& result) {
                    if (!guard || !guard->presentationActive() || !result.success || !guard->parentChatArea
                        || guard->quotedReplyPreview || guard->post.isDeleted) {
                        return;
                    }
                    BackendPost* loaded = guard->parentChatArea->channel.postIdToPost
                        .value(replyPostId, nullptr);
                    if (!loaded || loaded == &guard->post) {
                        return;
                    }

                    guard->quotedReplyPreview =
                        std::make_unique<QuotedPostPreview>(guard, 2);
                    guard->quotedReplyPreview->setPost(*loaded);
                    connect(guard->quotedReplyPreview.get(),
                            &QuotedPostPreview::dimensionsChanged,
                            guard, &PostWidget::dimensionsChanged);
                    guard->quotedReplyPreview->setActivatedCallback(
                        [guard, replyPostId] {
                            if (guard && guard->presentationActive())
                                guard->_account->navigation().openPost(replyPostId);
                        });
                    guard->ui->verticalLayout->insertWidget(
                        1, guard->quotedReplyPreview.get());
                    emit guard->dimensionsChanged();
                });
        }
	}

	if (!post.isDeleted && !post.files.empty()) {
		attachments = std::make_unique<PostAttachmentList>(attachmentService(), this);
        refreshMessageInk();
		connect(attachments.get(), &PostAttachmentList::dimensionsChanged,
		        this, &PostWidget::dimensionsChanged);
		ui->verticalLayout->addWidget(attachments.get());
        auto* previewOption = MLOptions::instance()->optionObject<bool>(
            DOWNLOAD_IMAGE_PREVIEWS, DOWNLOAD_IMAGE_PREVIEWS_DEFAULT);
        const bool hasMedia = std::any_of(post.files.cbegin(), post.files.cend(),
            [](const BackendFile& file) {
                return file.mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)
                    || file.mediaKind() != BackendFile::MediaKind::None;
            });
        const auto applyPreviewPolicy = [this, previewOption] {
            const bool visible = previewOption->value().toBool();
            if (attachments->imagePreviewsVisible() == visible && attachments->filesInitialized())
                return;
            attachments->setFiles(this->post.files, this->post.getDisplayAuthorName(), visible);
        };
        if (hasMedia) connect(previewOption, &MLOptionObject::changed, presentationConnections_,
            [applyPreviewPolicy](const QVariant&) { applyPreviewPolicy(); });
        applyPreviewPolicy();
	}

	if (presentationMode_ != PresentationMode::Pending
        && !post.isDeleted && post.poll) {
		clearMessageText();
		poll = std::make_unique<PostPoll>(session(), post, *post.poll, this);
		ui->verticalLayout->addWidget(poll.get());
	}

    if (presentationMode_ != PresentationMode::Pending) {
        createReactionList();
    }

	if (presentationMode_ != PresentationMode::Pending
        && parentChatArea && !parentChatArea->isThread) {
        if (presentationMode_ == PresentationMode::Interactive && post.root_id.isEmpty()) {
            connect(MLOptions::instance()->optionObject<bool>(SHOW_THREAD_FOLLOW_ICON, true),
                    &MLOptionObject::changed, presentationConnections_,
                    [this] { updateFollowIndicator(); });
        }
        addThreadButton();
	}

    connect(chatFontOption, &MLOptionObject::changed, presentationConnections_,
            [this](const QVariant& value) {
        applyChatFont(value.toString());
    });
    connect(&account, &Account::sessionChanged, presentationConnections_,
            [this](Backend* session) { bindSession(session); });
    connect(&account, &Account::retainedDataClearing, presentationConnections_,
            [this] { retirePresentation(); });
    bindSession(account.backend());
    auto* theme = MLOptions::instance()->optionObject<QString>(
        CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
    connect(theme, &MLOptionObject::changed, presentationConnections_,
            [this](const QVariant& value) { applyChatTheme(value.toString()); });
    const auto resizeAvatar = [this] {
        const int size = qBound(0, MLOptions::instance()->value<int>(CHAT_AVATAR_SIZE, 48), 48);
        ui->authorAvatar->setFixedSize(size, authorRunContinuation_ ? 0 : size);
        ui->authorAvatar->setVisible(size > 0);
        updateAuthorAvatar();
        emit dimensionsChanged();
    };
    connect(MLOptions::instance()->optionObject<int>(CHAT_AVATAR_SIZE, 48),
            &MLOptionObject::changed, presentationConnections_, resizeAvatar);
    resizeAvatar();
    connect(MLOptions::instance()->optionObject<bool>(CHAT_STACK_REACTIONS, false),
            &MLOptionObject::changed, presentationConnections_, [this] {
        updateEngagementRow();
        emit dimensionsChanged();
    });
    auto* columns = MLOptions::instance()->optionObject<int>(
        CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT);
    connect(columns, &MLOptionObject::changed, presentationConnections_, [this] {
        if (bubbleTheme_)
            emit dimensionsChanged();
    });
    auto* allowTrailing = MLOptions::instance()->optionObject<bool>(
        CHAT_BUBBLE_ALLOW_TRAILING, CHAT_BUBBLE_ALLOW_TRAILING_DEFAULT);
    bubbleAllowTrailing_ = allowTrailing->value().toBool();
    connect(allowTrailing, &MLOptionObject::changed, presentationConnections_,
            [this](const QVariant& value) {
        bubbleAllowTrailing_ = value.toBool();
        if (bubbleTheme_)
            emit dimensionsChanged();
    });
    applyChatTheme(theme->value().toString());
    for (const auto* key : {APPEARANCE_DESKTOP_MODE, APPEARANCE_SYSTEM_LIGHT_SCHEME,
                            APPEARANCE_SYSTEM_DARK_SCHEME}) {
        auto* scheme = MLOptions::instance()->optionObject<QString>(key, QStringLiteral("default"));
        connect(scheme, &MLOptionObject::changed, presentationConnections_, [this] { refreshBubbleColors(); });
    }
    auto* customSchemes = MLOptions::instance()->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
    connect(customSchemes, &MLOptionObject::changed, presentationConnections_, [this] { refreshBubbleColors(); });
    refreshBubbleColors();
}

Account* PostWidget::account() const
{
    return _account.data();
}

Backend* PostWidget::session() const
{
    return presentationActive() ? session_.data() : nullptr;
}

void PostWidget::bindSession(Backend* transport)
{
    if (!presentationActive()) return;
    if (session_ == transport && sessionConnections_)
        return;
    delete sessionConnections_;
    sessionConnections_ = nullptr;
    session_ = transport;
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (post.author && !post.poll) refreshDirectoryName(false);
    else ui->authorName->setText(post.getDisplayAuthorName());
#endif
    authorDialogPending_ = false;
    if (postThreadFollow_) postThreadFollow_->clear();
    if (!transport) setThreadFollowed(false);
    updateReceiptIndicator();
    refreshCallActions();
    if (reactionAffordance_) reactionAffordance_->setEnabled(transport != nullptr);
    if (followAffordance_) {
        bindFollowAffordance(followAffordance_);
        if (!postListWidget())
            refreshHoverVisibility();
    }
    if (!postListWidget()) refreshSaveAffordance();
    if (poll) poll->setSession(transport);
    if (ktalkMeeting_) ktalkMeeting_->setSession(transport);
    if (threadSummary) threadSummary->setSession(transport);
    emit networkActionsChanged();
    if (!transport) return;
    sessionConnections_ = new QObject(this);
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (auto* directory = ActiveDirectory::forSession(transport)) {
        connect(directory, &ActiveDirectory::changed, sessionConnections_, [this] {
            if (!presentationActive()) return;
            if (post.author) refreshDirectoryName();
            if (forwardedInfoLabel_) refreshForwardedInfo();
            if (!messageContent || !post.message.contains(QLatin1Char('@'))) return;
            bool changed = false;
            for (auto* browser : messageContent->findChildren<QTextBrowser*>()) {
                auto& document = *browser->document();
                for (const auto& login : UserMentionLinkifier::userMentions(document)) {
                    if (const auto* user = storage().getUserByUsername(login))
                        changed |= UserMentionLinkifier::setUserDisplayName(
                            document, login, user->getDisplayName(isVisible()));
                }
            }
            if (changed) {
                updateBubbleWidth();
                emit dimensionsChanged();
            }
        });
        if (directory->enabled() && post.author)
            QTimer::singleShot(240, sessionConnections_, [this] { refreshDirectoryName(); });
    }
#endif
    if (presentationMode_ == PresentationMode::Interactive) {
        if (parentChatArea && !parentChatArea->isThread && post.root_id.isEmpty() && !post.id.isEmpty()) {
            auto& service = ThreadFollowService::instance(*transport);
            const auto refresh = [this, &service] {
                setThreadFollowed(service.cachedFollowing(post.id).value_or(false));
            };
            connect(&service, &ThreadFollowService::membershipResolved, sessionConnections_,
                    [this](const QString& id, bool followed) {
                if (id == post.id) setThreadFollowed(followed);
            });
            connect(transport, &Backend::onRealtimeRecovered, sessionConnections_, refresh);
            refresh();
        }
        auto& receipts = transport->readReceipts();
        connect(&receipts, &ReadReceiptService::changed, sessionConnections_,
            [this](const QString& channelId) {
                if (channelId.isEmpty() || channelId == post.channel_id) {
                    if (channelId.isEmpty()) {
                        if (auto* transport = session()) transport->readReceipts().watchOwn(post);
                    }
                    updateReceiptIndicator();
                }
            });
        receipts.watchOwn(post);
    }
    connect(transport, &Backend::sessionEnding, sessionConnections_,
            [this] { bindSession(nullptr); });
    connect(transport, &QObject::destroyed, sessionConnections_,
            [this] { bindSession(nullptr); });
    connect(transport, &Backend::onFlaggedPostChanged, sessionConnections_,
            [this](const QString& postId, bool) {
        if (postId != post.id) return;
        if (!postListWidget()) refreshSaveAffordance();
        emit networkActionsChanged();
    });
    const QString teamId = mentionTeamId();
    if (parentChatArea) {
        auto& groupService = MentionGroupService::instance(*transport);
        connect(&groupService, &MentionGroupService::groupsChanged,
                sessionConnections_, [this](const QString& changedTeamId) {
            if (!changedTeamId.isEmpty() && changedTeamId == mentionTeamId()) {
                refreshMentionLinks();
            }
        });
        connect(parentChatArea.data(), &ChatArea::teamContextChanged, sessionConnections_,
                [this] { refreshMentionLinks(); });
        if (!teamId.isEmpty())
            groupService.ensureTeamGroups(teamId);
    }

    // Profile requests are lazy and may finish after a post widget has already
    // rendered an unresolved user ID. Rebind on every successful profile
    // arrival, including a later request from another view or a reconnect.
    auto& profileService = UserProfileService::instance(*transport);
    connect(&profileService, &UserProfileService::profileResolved, sessionConnections_,
            [this](const QString& userId) {
        if (userId == forwardedCopyInfo(this->post.props).originalAuthorId) {
            refreshForwardedInfo();
        }
        const BackendUser* author = storage().getUserById(userId);
        if (author) {
            bool changed = false;
            for (auto* browser : messageContent->findChildren<QTextBrowser*>())
                changed |= UserMentionLinkifier::setUserDisplayName(
                    *browser->document(), author->username, author->getDisplayName(false));
            if (changed) {
                updateBubbleWidth();
                emit dimensionsChanged();
            }
        }
        if (userId != this->post.user_id) {
            return;
        }
        if (!author) {
            return;
        }
        // resolveReferences can already have filled post.author without
        // connecting this widget to the user's avatar and presence.
        if (boundAuthor_ != author || this->post.author != author
            || ui->authorName->text() != this->post.getDisplayAuthorName())
            setAuthor(author);
    });

    // A visible cached row can predate the startup reset of profile requests.
    connect(transport, &Backend::accountDataStarting, sessionConnections_, [this] {
        authorDialogPending_ = false;
        ensureAuthor();
    });
    connect(transport, &Backend::onRealtimeRecovered, sessionConnections_, [this] { ensureAuthor(); });
    if (post.author)
        setAuthor(post.author);
    ensureAuthor();

    requestedForwardedAuthorId_.clear();
    refreshForwardedInfo();
    refreshMentionLinks();
}

bool PostWidget::presentationActive() const
{
    return !presentationRetired_ && !_account.isNull();
}

void PostWidget::retirePresentation()
{
    if (presentationRetired_) return;
    presentationRetired_ = true;
    bindFollowAffordance(nullptr);
    delete presentationConnections_;
    presentationConnections_ = nullptr;
    delete sessionConnections_;
    sessionConnections_ = nullptr;
    session_.clear();
    if (postThreadFollow_) postThreadFollow_->clear();
    parentChatArea.clear();
    if (timestampRefreshTimer_) timestampRefreshTimer_->stop();
    if (hoverActionsHideTimer_) hoverActionsHideTimer_->stop();
    if (threadSummary) threadSummary->retirePresentation();
    if (reactions) reactions->retirePresentation();
    // Keep the body until physical destruction; asynchronous code can still
    // have a reference on its current stack. Suppress stale geometry/actions.
    blockSignals(true);
}

PostWidget::~PostWidget()
{
    retirePresentation();
    // hoverActions_ is parented to the LongList viewport so it can paint
    // outside this row. It is still logically owned by this PostWidget.
    if (hoverActionsAnimation_) {
        hoverActionsAnimation_->stop();
    }
    // The list-owned bar is borrowed only while this row is its active target.
    // It outlives materialized rows and must never be deleted by them.
    if (hoverActions_
        && !hoverActions_->property("matterleastSharedPostHoverActions").toBool()) {
        delete hoverActions_;
    }
    hoverActions_ = nullptr;
	delete ui;
}

QPushButton* PostWidget::createThreadButton(QWidget* parent)
{
    auto* button = new ThemeIconButton(parent);
    button->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/message-balloon"));
    button->setProperty(ThemeIconToolbarProperty, true);
    button->setToolTip(tr("Open thread"));
    button->setAccessibleName(button->toolTip());
    button->setCursor(Qt::PointingHandCursor);
    sizeInterfaceAction(button, 16, {22, 22});
    return button;
}

void PostWidget::refreshInlineThreadButton()
{
    if (!inlineThreadButton_) return;
    QPalette colors;
    colors.setColor(QPalette::ButtonText, ThreadAppearance::instance().colors().accentFor(post.root_id, palette()));
    inlineThreadButton_->setPalette(colors);
    inlineThreadButton_->setEnabled(!post.isDeleted && !wholeMessageSelectionMode_
                                    && presentationMode_ == PresentationMode::Interactive);
}

void PostWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!presentationActive()) return;
    if (event && event->type() == QEvent::LayoutDirectionChange) {
        // QHBoxLayout mirrors the logical order automatically; repaint the
        // physical avatar-side corner after a direction change.
        updateContinuationChrome(hoverActionsWanted_);
        update();
        return;
    }
    if (!event || (event->type() != QEvent::PaletteChange
                   && event->type() != QEvent::ApplicationPaletteChange)) {
        return;
    }

    refreshInlineThreadButton();
    refreshBubbleColors();
    updateAuthorAvatar();
    updateAuthorNameColor(ui->authorName, post.isOwnPost(), palette());
    updateHoverActionsPalette();
    updateTimestampPalette();
    update();
    const auto childWidgets = findChildren<QWidget*>();
    for (QWidget* child : childWidgets) {
        if (child) {
            child->update();
        }
    }
    if (QWidget* viewportWidget = parentWidget()) {
        viewportWidget->update();
    }
}

bool PostWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == followIndicator_ && event && event->type() == QEvent::Paint
        && !qFuzzyCompare(followIndicatorDpr_, devicePixelRatioF()))
        updateFollowPixmap();
    if (watched == ui->postBody && event) {
        if (event->type() == QEvent::Resize)
            updateContinuationChrome(hoverActionsWanted_);
        if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
            scheduleBubbleFooter();
    }
    if (watched == engagementRow_ && event && presentationActive()
        && (event->type() == QEvent::Show || event->type() == QEvent::Resize
            || event->type() == QEvent::LayoutRequest)) {
        const auto previous = engagementLayout_->direction();
        updateEngagementRowMetrics();
        if (previous != engagementLayout_->direction())
            QTimer::singleShot(0, this, &PostWidget::dimensionsChanged);
    }
    if (scheduledActions_ && watched == ui->time && event
        && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease
            || event->type() == QEvent::MouseButtonDblClick)) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) {
            if (event->type() == QEvent::MouseButtonRelease)
                emit timestampActivated();
            return true;
        }
    }
    QWidget* watchedWidget = qobject_cast<QWidget*>(watched);
    if (event && hoverActions_ && watchedWidget
        && (watchedWidget == hoverActions_
            || hoverActions_->isAncestorOf(watchedWidget))) {
        if (event->type() == QEvent::Enter) {
            if (hoverActionsHideTimer_) {
                hoverActionsHideTimer_->stop();
            }
            animateHoverActions(true);
        } else if (event->type() == QEvent::Leave && !hovered_) {
            if (hoverActionsHideTimer_) {
                hoverActionsHideTimer_->start();
            }
        }
    }

    if (event && event->type() == QEvent::MouseButtonRelease) {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::MiddleButton) {
            if (watched == threadAffordance_) {
                handleThreadMiddleClick();
                return true;
            }
            auto* viewport = qobject_cast<QWidget*>(watched);
            auto* browser = viewport
                ? qobject_cast<QTextBrowser*>(viewport->parentWidget())
                : nullptr;
            if (browser && browser->viewport() == viewport) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                const QPoint pos = mouseEvent->position().toPoint();
#else
                const QPoint pos = mouseEvent->pos();
#endif
                const QString anchor = browser->anchorAt(pos);
                if (!anchor.isEmpty()) {
                    const QUrl url(anchor);
                    const bool profileLink =
                        url.scheme() == QStringLiteral("mattermost-user")
                        || url.scheme() == QStringLiteral("mattermost-group");
                    if (!profileLink && _account) {
                        _account->navigation().openUrlInTab(url);
                        event->accept();
                        return true;
                    }
                }
            }
        }
    }

    return QWidget::eventFilter(watched, event);
}

void PostWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (!event) {
        return;
    }
    showPostContextMenu(event->globalPos());
    event->accept();
}

bool PostWidget::hasMessageHighlight() const
{
    return wholeMessageSelected_ || property("_mmqt_contextMenuActive").toBool();
}

void PostWidget::paintEvent(QPaintEvent* event)
{
    QWidget::paintEvent(event);
    const bool inlineMode = parentChatArea && parentChatArea->inlineThreads();
    const bool inlineReply = inlineMode && !post.root_id.isEmpty();
    // Restored replies can establish the thread before its summary arrives.
    const bool starter = inlineMode && !inlineReply && !post.isDeleted && post.has_thread;
    // Align the whole thread to the starter avatar, independent of reply indentation.
    constexpr int barWidth = 3;
    const int avatarLeft = normalRowMargins_.left();
    const QRect threadBar(avatarLeft - barWidth, 0, barWidth, height());
    QColor accent;
    if (inlineReply || starter) {
        QPainter painter(this);
        const auto& colors = ThreadAppearance::instance().colors();
        accent = colors.accentFor(inlineReply ? post.root_id : post.id, palette());
        if (inlineReply)
            painter.fillRect(rect().adjusted(avatarLeft, 0, 0, 0), colors.tint(accent));
    }
    const bool highlighted = hasMessageHighlight();
    if (bubbleTheme_ && hovered_ && !highlighted && selectionColors().messageHover.isValid()) {
        QPainter painter(this);
        painter.fillRect(rect().adjusted(0, presentationHeaderHeight(), 0, 0), selectionColors().messageHover);
    } else if (hovered_ && inlineReply && !(highlighted && selectionColors().message.isValid())) {
        QPainter painter(this);
        painter.setClipRect(rect().adjusted(0, presentationHeaderHeight(), 0, 0));
        const auto overlay = PostListWidget::postHoverOverlay(palette());
        if (!bubbleTheme_) painter.setOpacity(ThreadAppearance::instance().colors().opacity);
        painter.fillRect(rect().adjusted(avatarLeft, 0, 0, 0), overlay);
    }
    // Row feedback belongs behind the message surface and below separators.
    if (highlighted) {
        auto selected = selectionColors().message;
        if (!selected.isValid()) {
            selected = palette().color(QPalette::Highlight);
            selected.setAlpha(34);
        }
        QPainter painter(this);
        painter.fillRect(rect().adjusted(0, presentationHeaderHeight(), 0, 0), selected);
    }
    if (accent.isValid()) QPainter(this).fillRect(threadBar, accent);
    if (bubbleTheme_) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor fill = bubbleOutgoing() ? bubbleOutgoingColor_ : bubbleIncomingColor_;
        const QColor text = palette().color(QPalette::Text);
        const bool avatarOnRight = bubbleTrailing_ != (layoutDirection() == Qt::RightToLeft);
        BubbleSurface::drawMessage(painter, ui->postBody->geometry(), avatarOnRight, fill, text);
        if (dayBoundaryLabel_ && !dayBoundaryWidget_->isHidden()) {
            const QRectF date(dayBoundaryLabel_->mapTo(this, QPoint(0, 0)),
                              dayBoundaryLabel_->size());
            QPainterPath path;
            path.addRoundedRect(date.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
            BubbleSurface::draw(painter, path, bubbleIncomingColor_, text);
        }
    }
}

PostListWidget* PostWidget::postListWidget() const
{
    for (QWidget* parent = parentWidget(); parent; parent = parent->parentWidget()) {
        if (auto* list = dynamic_cast<PostListWidget*>(parent)) {
            return list;
        }
    }
    return nullptr;
}

void PostWidget::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    positionHoverActions();
}

void PostWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateBubbleWidth();
    positionHoverActions();
}

void PostWidget::setWholeMessageSelectionMode(bool enabled)
{
    if (wholeMessageSelectionMode_ == enabled) {
        return;
    }
    wholeMessageSelectionMode_ = enabled;
    refreshInlineThreadButton();
    if (enabled && !wholeMessageCheck_) {
        wholeMessageCheck_ = new QCheckBox(this);
        wholeMessageCheck_->setToolTip(tr("Select message"));
        wholeMessageCheck_->setAccessibleName(tr("Select message"));
        wholeMessageCheck_->setChecked(wholeMessageSelected_);
        ui->horizontalLayout_2->insertWidget(0, wholeMessageCheck_, 0, Qt::AlignTop);
        connect(wholeMessageCheck_, &QCheckBox::toggled, this, [this](bool checked) {
            wholeMessageSelected_ = checked;
            update();
            emit wholeMessageSelectionToggled(this->post.id, checked);
        });
    }
    if (wholeMessageCheck_) {
        wholeMessageCheck_->setVisible(enabled);
    }
    if (enabled) {
        clearTextSelection();
    }
    animateHoverActions(hovered_);
    updateBubbleWidth();
    updateGeometry();
    update();
}

void PostWidget::refreshMessageInk()
{
    // Updating MessageContentWidget's own palette would rebuild the document.
    const auto& roles = selectionColors();
    const QColor ink = hasMessageHighlight() ? roles.messageSelectedText
        : hovered_ ? roles.messageHoverText : roles.messageText;
    messageContent->setProseColors(ink, roles.chatTextSelection, roles.chatTextSelectionText);
    for (const auto& content : structuredContent_)
        if (content) content->setProseColors(ink, roles.chatTextSelection, roles.chatTextSelectionText);
    if (attachments) {
        QPalette filePalette;
        if (roles.chatDivider.isValid()) filePalette.setColor(QPalette::Mid, roles.chatDivider);
        if (ink.isValid()) {
            filePalette.setColor(QPalette::WindowText, ink);
            filePalette.setColor(QPalette::Text, ink);
        }
        attachments->setPalette(filePalette);
    }
}

void PostWidget::setWholeMessageSelected(bool selected)
{
    wholeMessageSelected_ = selected;
    refreshMessageInk();
    if (wholeMessageCheck_) {
        const QSignalBlocker blocker(wholeMessageCheck_);
        wholeMessageCheck_->setChecked(selected);
    }
    update();
}

void PostWidget::setHovered(bool hovered, bool immediate)
{
    if (!supportsHoverActions()) {
        hovered_ = false;
        animateHoverActions(false, immediate);
        return;
    }
    if (hovered_ == hovered && !immediate) {
        return;
    }

    if (hovered_ != hovered && ((parentChatArea && parentChatArea->inlineThreads())
        || (bubbleTheme_ && selectionColors().messageHover.isValid())))
        update();
    hovered_ = hovered;
    if (selectionColors().messageHoverText.isValid()) refreshMessageInk();
    if (hovered_) {
        if (hoverActionsHideTimer_) {
            hoverActionsHideTimer_->stop();
        }
        animateHoverActions(true, immediate);
    } else if (immediate) {
        if (hoverActionsHideTimer_) {
            hoverActionsHideTimer_->stop();
        }
        animateHoverActions(false, true);
    } else if (hoverActionsHideTimer_) {
        // Let the pointer cross from the row into the floating action surface.
        hoverActionsHideTimer_->start();
    } else {
        animateHoverActions(false);
    }

    updateContinuationChrome(hovered_ && !wholeMessageSelectionMode_);
}

void PostWidget::applyChatTheme(const QString& theme)
{
    const bool bubble = theme == QLatin1String("bubble");
    if (bubbleTheme_ == bubble)
        return;
    bubbleTheme_ = bubble;

    auto* row = ui->horizontalLayout_2;
    ui->postBody->setSizePolicy(bubble ? QSizePolicy::Ignored : QSizePolicy::Expanding,
                                QSizePolicy::Preferred);
    ui->verticalLayout->setContentsMargins(bubble ? 10 : 0, bubble ? 6 : 0,
                                           bubble ? 10 : 0, bubble ? 6 : 0);
    if (!bubble)
        ui->postBody->setMaximumWidth(QWIDGETSIZE_MAX);
    rebuildPostRow(bubble && bubbleShouldTrail(bubbleMaximumWidth()));
    // Bubble displays each post independently; retain the source grouping
    // decision so switching back to Modern restores the original layout.
    {
        const QSignalBlocker blocker(this);
        updateFollowIndicator();
        setAuthorRunContinuation(requestedAuthorRunContinuation_);
    }
    updateReceiptIndicator();
    updateDayBoundaryTheme();
    updateBubbleWidth();
    row->invalidate();
    row->activate();
    updateGeometry();
    positionHoverActions();
    update();
    emit dimensionsChanged();
}

void PostWidget::rebuildPostRow(bool trailing)
{
    bubbleTrailing_ = trailing;
    auto* row = ui->horizontalLayout_2;
    // The row retains its checkbox, avatar and the same body widgets.
    row->removeWidget(ui->authorAvatar);
    row->removeWidget(ui->postBody);
    // Only the theme-owned stretch can remain beside the selection checkbox.
    for (int i = row->count() - 1; i >= 0; --i) {
        if (row->itemAt(i)->spacerItem())
            delete row->takeAt(i);
    }
    if (bubbleTrailing_) {
        row->addStretch();
        row->addWidget(ui->postBody, 1);
        row->addWidget(ui->authorAvatar, 0, Qt::AlignTop);
    } else {
        row->addWidget(ui->authorAvatar, 0, Qt::AlignTop);
        row->addWidget(ui->postBody, 1);
        if (bubbleTheme_)
            row->addStretch();
    }
    row->invalidate();
}

int PostWidget::comfortableTimelineWidth(const QFont& font, const QPaintDevice* device, int columns)
{
    const int body = MessageContentWidget::bubbleTextWidth(font, device, columns) + 2 * 10;
    // PostWidget.ui: avatar width 48, two 6px insets and a 6px avatar gap.
    // A Bubble body also occupies at most 85% of the timeline row.
    return std::max(body + 48 + 3 * 6, (body * 100 + 84) / 85);
}

int PostWidget::bubbleMaximumWidth() const
{
    const auto padding = ui->verticalLayout->contentsMargins();
    const int columns = std::clamp(MLOptions::instance()->optionObject<int>(
        CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT)->value().toInt(),
        CHAT_BUBBLE_COLUMNS_MIN, CHAT_BUBBLE_COLUMNS_MAX);
    return MessageContentWidget::bubbleTextWidth(chatFont_, this, columns)
        + 2 * padding.left();
}

bool PostWidget::bubbleShouldTrail(int maximumWidth) const
{
    // QHBoxLayout mirrors logical leading/trailing in RTL. Keep the existing
    // viewport-wide threshold and author colors independent of this setting.
    return bubbleAllowTrailing_ && bubbleOutgoing() && width() <= 2 * maximumWidth;
}

void PostWidget::refreshBubbleColors()
{
    const QString scheme = effectiveApplicationColorScheme();
    if (AppearanceScheme::isManualScheme(scheme)) {
        const auto chat = AppearancePalette::forScheme(scheme).chat;
        bubbleIncomingColor_ = chat.incoming;
        bubbleOutgoingColor_ = chat.outgoing;
    } else {
        const QColor base = palette().color(QPalette::Base);
        const auto mix = [base](const QColor& tint, qreal amount) {
            return QColor::fromRgbF(base.redF() * (1 - amount) + tint.redF() * amount,
                base.greenF() * (1 - amount) + tint.greenF() * amount,
                base.blueF() * (1 - amount) + tint.blueF() * amount);
        };
        bubbleIncomingColor_ = mix(palette().color(QPalette::Text), 0.055);
        bubbleOutgoingColor_ = mix(palette().color(QPalette::Highlight), 0.20);
    }
    if (receiptIndicator_)
        updateReceiptIndicator();
    update();
}

bool PostWidget::bubbleOutgoing() const
{
    // Presentation direction must not depend on asynchronously hydrated
    // author profiles or the action eligibility of a deleted post.
    const auto* owner = _account ? _account->storage()->loginUser : nullptr;
    return owner ? owner->id == post.user_id : post.isOwnPost();
}

int PostWidget::hoverAnchorRight() const
{
    return bubbleTheme_ ? ui->postBody->geometry().right() + 1 : width();
}

void PostWidget::updateBubbleWidth()
{
    if (!bubbleTheme_ || !presentationActive() || !messageContent)
        return;
    const auto margins = ui->horizontalLayout_2->contentsMargins();
    const int spacing = ui->horizontalLayout_2->spacing();
    int available = width() - margins.left() - margins.right()
        - ui->authorAvatar->width() - 2 * spacing;
    if (wholeMessageCheck_ && !wholeMessageCheck_->isHidden())
        available -= wholeMessageCheck_->sizeHint().width() + spacing;
    const auto padding = ui->verticalLayout->contentsMargins();
    const int horizontalPadding = padding.left() + padding.right();
    const int maximum = bubbleMaximumWidth();
    // Use a viewport-wide threshold, independent of individual message
    // lengths, selection checkboxes or avatar positions.
    const bool trailing = bubbleShouldTrail(maximum);
    const bool alignmentChanged = trailing != bubbleTrailing_;
    if (alignmentChanged)
        rebuildPostRow(trailing);
    const int limit = std::max(1, std::min({available, maximum,
                                           width() * 85 / 100}));
    int natural = messageContent->bubbleWidthHint(std::max(1, maximum - horizontalPadding));
    // Measure children independently of the attachment list's current
    // viewport. Its cached item widths describe the previous layout and
    // would otherwise prevent shrinking (or growing again after a resize).
    for (int i = 0; i < ui->verticalLayout->count(); ++i) {
        auto* item = ui->verticalLayout->itemAt(i);
        if (!item || item->isEmpty() || (attachments && item->widget() == attachments.get()))
            continue;
        natural = std::max(natural, item->sizeHint().width());
    }
    if (attachments && !attachments->isHidden())
        natural = std::max(natural, attachments->bubbleWidthHint(std::max(1, limit - horizontalPadding)));
    // Keep the inline width reachable when a previously narrow bubble grows.
    if (threadSummary && reactions && !MLOptions::instance()->value<bool>(CHAT_STACK_REACTIONS, false))
        natural = std::max(natural, inlineEngagementWidth());
    natural += horizontalPadding;
    // Rich cards are not ordinary prose. Give them the full font-relative
    // reading width, including bot cards installed outside messageContent.
    const auto props = post.props.toObject();
    const auto blocks = props.value(QStringLiteral("mm_blocks"));
    if (quotedReplyPreview || !permalinkPreviews.empty()
        || poll || callActions_ || ktalkMeeting_
        || !props.value(QStringLiteral("attachments")).toArray().isEmpty()
        || !blocks.toArray().isEmpty() || !blocks.toObject().isEmpty())
        natural = limit;
    const int target = std::min(limit, std::max(1, natural));
    const bool widthChanged = ui->postBody->maximumWidth() != target;
    if (widthChanged)
        ui->postBody->setMaximumWidth(target);
    if ((widthChanged || alignmentChanged) && bubbleGeometryLog().isDebugEnabled()) {
        // Inspect the actual geometry after Qt's parent layout has settled.
        // Log only font/geometry metadata, never message content or identity.
        QTimer::singleShot(0, this, [this, maximum, natural, available, target] {
            if (!bubbleTheme_ || !presentationActive())
                return;
            const QFontInfo resolved(QFont(chatFont_, this));
            qCDebug(bubbleGeometryLog) << "BUBBLE_GEOMETRY"
                << "requestedFont" << chatFont_.toString()
                << "resolvedFamily" << resolved.family()
                << "resolvedPixelSize" << resolved.pixelSize()
                << "dpi" << logicalDpiX() << logicalDpiY()
                << "dpr" << devicePixelRatioF()
                << "row" << width() << "available" << available
                << "cap" << maximum << "natural" << natural
                << "target" << target << "actual" << ui->postBody->width();
        });
    }
    if (widthChanged || alignmentChanged) {
        ui->postRootLayout->invalidate();
        ui->postRootLayout->activate();
        positionHoverActions();
        update();
    }
    scheduleBubbleFooter();
}

void PostWidget::updateDayBoundaryTheme()
{
    if (!dayBoundaryWidget_)
        return;
    for (auto* rule : dayBoundaryWidget_->findChildren<QFrame*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (rule != dayBoundaryLabel_)
            rule->setVisible(!bubbleTheme_);
    }
    dayBoundaryWidget_->layout()->setAlignment(dayBoundaryLabel_,
        bubbleTheme_ ? Qt::AlignHCenter : Qt::Alignment{});
    dayBoundaryLabel_->setContentsMargins(bubbleTheme_ ? 10 : 0, bubbleTheme_ ? 3 : 0,
                                           bubbleTheme_ ? 10 : 0, bubbleTheme_ ? 3 : 0);
}

void PostWidget::setAuthorRunContinuation(bool continuation)
{
    requestedAuthorRunContinuation_ = continuation;
    // An edited message needs its own header for the persistent edit marker.
    continuation = continuation && !(parentChatArea && parentChatArea->inlineThreads()
        && !post.root_id.isEmpty()) && !bubbleTheme_ && !post.edit_at && post.priority.isEmpty()
        && (!followIndicator_ || followIndicator_->isHidden());
    if (authorRunContinuation_ == continuation) {
        return;
    }

    authorRunContinuation_ = continuation;

    // Keep the avatar gutter width stable so body text never jumps horizontally,
    // but collapse all repeated author-header height for continuation rows.
    ui->authorAvatar->setFixedHeight(continuation ? 0 : ui->authorAvatar->width());
    ui->authorName->setVisible(!continuation);
    updateAuthorStatusEmoji();
    ui->time->setVisible(!continuation);

    if (continuation) {
        ui->authorAvatar->clear();
        ui->horizontalLayout_2->setContentsMargins(
            normalRowMargins_.left(), 0,
            normalRowMargins_.right(), 2);
    } else {
        ui->horizontalLayout_2->setContentsMargins(
            normalRowMargins_.left(), normalRowMargins_.top(),
            normalRowMargins_.right(), normalRowMargins_.bottom());
        updateAuthorAvatar();
    }

    updateReceiptIndicator();
    updateContinuationChrome(hovered_ && !wholeMessageSelectionMode_);

    positionHoverActions();
    ui->horizontalLayout_2->invalidate();
    ui->verticalLayout->invalidate();
    updateGeometry();
    emit dimensionsChanged();
}

void PostWidget::setDayBoundary(const QDate& day)
{
    if (dayBoundaryDate_ == day)
        return;
    dayBoundaryDate_ = day;

    // Most posts are not date boundaries (and threads/collections have none).
    // Materialize this decorative surface only for an actual day transition.
    if (!dayBoundaryWidget_ && day.isValid()) {
        // Date headers share their post's virtualized row, keeping source indices,
        // post IDs, paging, unread cursors and navigation anchors unchanged.
        dayBoundaryWidget_ = new QWidget(this);
        dayBoundaryWidget_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        dayBoundaryWidget_->setObjectName(QStringLiteral("postDayBoundary"));
        auto* dayLayout = new QHBoxLayout(dayBoundaryWidget_);
        dayLayout->setContentsMargins(12, 8, 12, 4);
        dayLayout->setSpacing(12);
        const auto addRule = [dayLayout, this] {
            auto* rule = new QFrame(dayBoundaryWidget_);
            rule->setFrameShape(QFrame::HLine);
            rule->setFrameShadow(QFrame::Plain);
            rule->setForegroundRole(QPalette::Mid);
            rule->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            dayLayout->addWidget(rule, 1);
        };
        addRule();
        dayBoundaryLabel_ = new QLabel(dayBoundaryWidget_);
        dayBoundaryLabel_->setObjectName(QStringLiteral("postDayBoundaryLabel"));
        dayBoundaryLabel_->setAlignment(Qt::AlignCenter);
        // QPalette::Mid is a frame/shadow role, not a text color. In dark
        // themes it can resolve to black even when WindowText is light.
        dayBoundaryLabel_->setForegroundRole(QPalette::WindowText);
        dayLayout->addWidget(dayBoundaryLabel_);
        addRule();
        ui->postRootLayout->insertWidget(0, dayBoundaryWidget_);
        dayBoundaryWidget_->hide();
        dayBoundaryLabel_->setFont(chatFont_);
        updateTimestampPalette();
        updateDayBoundaryTheme();
    }
    if (!dayBoundaryWidget_)
        return;

    dayBoundaryLabel_->setText(PostDateBoundaryPresentation::label(day));
    dayBoundaryWidget_->setVisible(day.isValid());
    ui->postRootLayout->invalidate();
    positionHoverActions();
    updateGeometry();
    emit dimensionsChanged();
}

int PostWidget::presentationHeaderHeight() const
{
    int height = 0;
    for (auto* divider : {dayBoundaryWidget_, unreadBoundaryWidget_}) {
        if (divider && !divider->isHidden())
            height += divider->sizeHint().height();
    }
    return height;
}

void PostWidget::setUnreadBoundary(bool visible)
{
    if (!unreadBoundaryWidget_ && !visible)
        return;
    if (unreadBoundaryWidget_ && visible == !unreadBoundaryWidget_->isHidden())
        return;
    if (!unreadBoundaryWidget_) {
        unreadBoundaryWidget_ = new QWidget(this);
        unreadBoundaryWidget_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        unreadBoundaryWidget_->setObjectName(QStringLiteral("postUnreadBoundary"));
        auto* layout = new QHBoxLayout(unreadBoundaryWidget_);
        layout->setContentsMargins(12, 6, 12, 6);
        layout->setSpacing(10);
        const auto addRule = [&] {
            auto* rule = new QWidget(unreadBoundaryWidget_);
            rule->setFixedHeight(1);
            rule->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            rule->setBackgroundRole(QPalette::Link);
            rule->setAutoFillBackground(true);
            layout->addWidget(rule, 1);
        };
        addRule();
        unreadBoundaryLabel_ = new QLabel(tr("Unread"), unreadBoundaryWidget_);
        unreadBoundaryLabel_->setObjectName(QStringLiteral("postUnreadBoundaryLabel"));
        unreadBoundaryLabel_->setFont(chatFont_);
        unreadBoundaryLabel_->setForegroundRole(QPalette::Link);
        unreadBoundaryLabel_->setAlignment(Qt::AlignCenter);
        layout->addWidget(unreadBoundaryLabel_);
        addRule();
        // The date (if any) precedes the unread line; both are outside
        // the body and are measured as part of the existing semantic row.
        ui->postRootLayout->insertWidget(dayBoundaryWidget_ ? 1 : 0, unreadBoundaryWidget_);
    }
    unreadBoundaryWidget_->setVisible(visible);
    ui->postRootLayout->invalidate();
    positionHoverActions();
    updateGeometry();
    emit dimensionsChanged();
}

void PostWidget::enableScheduledActions()
{
    if (scheduledActions_) return;
    scheduledActions_ = true;
    ui->time->setCursor(Qt::PointingHandCursor);
    ui->time->installEventFilter(this);
    ui->time->setAccessibleName(tr("Change scheduled time"));
    auto* remove = new ThemeIconButton(ui->postBody);
    remove->setObjectName(QStringLiteral("scheduledDeleteButton"));
    remove->setFixedSize(26, 24);
    remove->setIconSize(QSize(16, 16));
    remove->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/trash"));
    remove->setToolTip(tr("Delete scheduled message"));
    remove->setAccessibleName(remove->toolTip());
    ui->horizontalLayout->addWidget(remove);
    connect(remove, &QPushButton::clicked, this, &PostWidget::scheduledDeleteRequested);
    updateBubbleWidth();
}

void PostWidget::setShowFullTimestamp(bool enabled)
{
    if (fullTimestampVisible_ == enabled)
        return;
    fullTimestampVisible_ = enabled;
    // Long regional dates must remain readable even in a narrow collection
    // pane; allow the timestamp label to wrap instead of clipping its date.
    ui->time->setWordWrap(enabled);
    updateTimestampPresentation();
    if (timestampRefreshTimer_) {
        if (usesRelativeTimestamp() && !fullTimestampVisible_) {
            timestampRefreshTimer_->start(
                PostTimestampPresentation::threadRefreshIntervalMs(
                    static_cast<qint64>(post.create_at)));
        } else {
            timestampRefreshTimer_->stop();
        }
    }
    ui->horizontalLayout->invalidate();
    updateGeometry();
    emit dimensionsChanged();
}

void PostWidget::clearTextSelection(const QWidget* receiver)
{
    if (messageContent) {
        messageContent->clearSelection(receiver);
    }
    if (ui && ui->authorName && ui->authorName != receiver
        && ui->authorName->selectionStart() >= 0) {
        ui->authorName->setSelection(0, 0);
    }
}

bool PostWidget::refreshHoverVisibility()
{
    const bool root = parentChatArea && !parentChatArea->isThread && post.root_id.isEmpty();
    const bool mixed = parentChatArea && !parentChatArea->isThread && parentChatArea->inlineThreads();
    const auto show = [this](QWidget* button, const char* id, bool eligible = true) {
        const int position = button && eligible && !deleteDraft_ ? ContextMenus::hoverPosition(id) : -1;
        if (button) button->setVisible(position >= 0);
        return qMakePair(position, button);
    };
    std::array buttons{
        show(reactionAffordance_ ? reactionAffordance_->parentWidget() : nullptr, ContextMenus::Id::Reaction),
        show(threadAffordance_, ContextMenus::Id::OpenThread, root || mixed),
        show(replyAffordance_, ContextMenus::Id::Reply, bool(parentChatArea)),
        show(followAffordance_, ContextMenus::Id::Follow, root && !postThreadFollowTeam().isEmpty()),
        show(saveAffordance_, ContextMenus::Id::Save),
        show(unpinAffordance_, ContextMenus::Id::Unpin, collection_ == Collection::Pinned),
        show(moreAffordance_, ContextMenus::Id::More)
    };
    if (deleteDraft_) return ContextMenus::hoverPosition(ContextMenus::Id::DeleteDraft) >= 0;
    std::sort(buttons.begin(), buttons.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    int index = 0;
    for (const auto& [position, button] : buttons) {
        if (position < 0) continue;
        auto* layout = static_cast<QHBoxLayout*>(button->parentWidget()->layout());
        if (layout->indexOf(button) != index) layout->insertWidget(index, button);
        ++index;
    }
    return index > 0;
}

void PostWidget::animateHoverActions(bool visible, bool immediate)
{
    visible = visible
        && supportsHoverActions()
        && !wholeMessageSelectionMode_ && !post.isDeleted;
    hoverActionsWanted_ = visible;

    updateContinuationChrome(visible);

    if (auto* list = postListWidget()) {
        list->showPostHoverActions(*this, visible, immediate);
        return;
    }
    if (!hoverActions_ || !hoverActionsOpacity_ || !hoverActionsAnimation_) {
        return;
    }

    if (visible && !refreshHoverVisibility()) {
        hoverActions_->hide();
        return;
    }
    hoverActionsAnimation_->stop();
    if (visible) {
        positionHoverActions();
        hoverActions_->show();
        hoverActions_->raise();
    }

    if (immediate) {
        hoverActionsOpacity_->setOpacity(visible ? 1.0 : 0.0);
        if (!visible) {
            hoverActions_->hide();
        }
        return;
    }

    hoverActionsAnimation_->setStartValue(hoverActionsOpacity_->opacity());
    hoverActionsAnimation_->setEndValue(visible ? 1.0 : 0.0);
    hoverActionsAnimation_->start();
}

bool PostWidget::usesRelativeTimestamp() const
{
    return parentChatArea && parentChatArea->isThread
        && MLOptions::instance()->value<bool>(
            THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
}

void PostWidget::updateTimestampPresentation()
{
    const qint64 timestamp = static_cast<qint64>(post.create_at);
    const QLocale locale = QLocale::system();
    const QString fullTimestamp =
        PostTimestampPresentation::fullTimestamp(timestamp, locale);
    const QString visibleTime = fullTimestampVisible_ ? fullTimestamp
        : usesRelativeTimestamp()
            ? PostTimestampPresentation::threadRelativeTime(timestamp,
                QDateTime::currentMSecsSinceEpoch(), locale)
            : PostTimestampPresentation::absoluteTime(timestamp, locale);

    ui->time->setText(visibleTime);
    ui->time->setToolTip(fullTimestamp);
    updateBubbleWidth();
    ui->time->adjustSize();

    if (continuationTime_) {
        // Narrow continuation timestamps live in the fixed avatar gutter. Keep
        // them as a regional clock time even when the full thread header uses
        // a longer relative label, otherwise "22 hours ago" would overlap body
        // text instead of behaving like Mattermost's narrow timestamp.
        auto clock = PostTimestampPresentation::absoluteTime(timestamp, locale);
        // A 12-hour locale with a day-period suffix can exceed the avatar
        // gutter. The compact local 24-hour clock still exposes the full
        // locale-specific timestamp in the tooltip.
        if (QFontMetrics(continuationTime_->font()).horizontalAdvance(clock)
                > ui->authorAvatar->width())
            clock = locale.toString(QDateTime::fromMSecsSinceEpoch(timestamp).time(),
                                    QStringLiteral("HH:mm"));
        continuationTime_->setText(clock);
        continuationTime_->setToolTip(fullTimestamp);
        updateContinuationChrome(hoverActionsWanted_);
    }
    if (receiptIndicator_)
        updateReceiptIndicator();
}

int PostWidget::headerMarkerIndex() const
{
    const int time = ui->horizontalLayout->indexOf(ui->time);
    return time + (followIndicator_ && !followIndicator_->isHidden() ? 2 : 1);
}

void PostWidget::updateEditedIndicator()
{
    if (!post.edit_at || post.isDeleted) {
        if (editedIndicator_)
            editedIndicator_->hide();
        return;
    }
    if (!editedIndicator_) {
        editedIndicator_ = new QLabel(ui->postBody);
        editedIndicator_->setObjectName(QStringLiteral("postEditedIndicator"));
        editedIndicator_->setAlignment(Qt::AlignCenter);
        editedIndicator_->setAccessibleName(tr("Edited"));
        ui->horizontalLayout->insertWidget(headerMarkerIndex(),
                                           editedIndicator_, 0, Qt::AlignVCenter);
    }
    const int size = qMax(10, QFontMetrics(ui->time->font()).height());
    editedIndicator_->setPixmap(IconUtils::tintedSymbolicPixmap(
        QStringLiteral(":/icons/edit"), ui->time->palette().color(QPalette::WindowText),
        QSize(size, size), devicePixelRatioF()));
    editedIndicator_->setFixedSize(size, size);
    editedIndicator_->setToolTip(tr("Edited: %1").arg(
        PostTimestampPresentation::fullTimestamp(static_cast<qint64>(post.edit_at))));
    editedIndicator_->show();
}

void PostWidget::updatePriorityIndicator()
{
    if (post.isDeleted || post.priority.isEmpty()) {
        if (priorityIndicator_)
            priorityIndicator_->hide();
        return;
    }
    if (!priorityIndicator_) {
        priorityIndicator_ = new QLabel(ui->postBody);
        priorityIndicator_->setObjectName(QStringLiteral("postPriorityIndicator"));
        priorityIndicator_->setTextFormat(Qt::PlainText);
        ui->horizontalLayout->insertWidget(headerMarkerIndex(),
                                            priorityIndicator_, 0, Qt::AlignVCenter);
    }
    const bool urgent = post.priority == QLatin1String("urgent");
    const auto label = urgent ? tr("Urgent") : tr("Important");
    priorityIndicator_->setText(urgent ? QStringLiteral("!!") : QStringLiteral("!"));
    priorityIndicator_->setToolTip(label);
    priorityIndicator_->setAccessibleName(label);
    auto font = ui->time->font();
    font.setBold(true);
    priorityIndicator_->setFont(font);
    auto colors = priorityIndicator_->palette();
    const bool dark = palette().color(QPalette::Window).lightness() < 128;
    colors.setColor(QPalette::WindowText, urgent
        ? QColor(dark ? "#ff8585" : "#b42318") : palette().color(QPalette::WindowText));
    priorityIndicator_->setPalette(colors);
    priorityIndicator_->show();
}

void PostWidget::setThreadFollowed(bool followed)
{
    if (threadFollowed_ == followed) return;
    threadFollowed_ = followed;
    updateFollowIndicator();
}

void PostWidget::updateFollowPixmap()
{
    followIndicatorDpr_ = devicePixelRatioF();
    followIndicator_->setPixmap(IconUtils::tintedSymbolicPixmap(
        QStringLiteral(":/icons/bell-filled"), ui->time->palette().color(QPalette::WindowText),
        followIndicator_->contentsRect().size(), followIndicatorDpr_));
}

void PostWidget::updateFollowIndicator()
{
    const bool show = threadFollowed_ && !post.isDeleted
        && MLOptions::instance()->value<bool>(SHOW_THREAD_FOLLOW_ICON, true);
    if (!show && !followIndicator_) return;
    if (!followIndicator_) {
        followIndicator_ = new QLabel(ui->postBody);
        followIndicator_->setObjectName(QStringLiteral("postFollowIndicator"));
        followIndicator_->setAttribute(Qt::WA_TransparentForMouseEvents);
        followIndicator_->installEventFilter(this);
        ui->postBody->installEventFilter(this);
    }
    const bool wasShown = !followIndicator_->isHidden();
    if (show) {
        const auto metrics = ui->time->fontMetrics();
        const int size = qMax(10, metrics.capHeight() + 3);
        int padding = 0;
        if (!bubbleTheme_) {
            // Align the icon with the ink of the clock digits. A one-sided
            // margin shifts the centre by half its size within a centred row.
            const auto digits = metrics.tightBoundingRect(QStringLiteral("0123456789"));
            padding = metrics.ascent() - metrics.descent() + 2 * digits.y() + digits.height();
        }
        followIndicator_->setContentsMargins(0, qMax(0, padding), 0, qMax(0, -padding));
        followIndicator_->setFixedSize(size, size + qAbs(padding));
        updateFollowPixmap();
        const int index = ui->horizontalLayout->indexOf(ui->time) + 1;
        const int current = ui->horizontalLayout->indexOf(followIndicator_);
        if (bubbleTheme_ && current >= 0)
            ui->horizontalLayout->removeWidget(followIndicator_);
        else if (!bubbleTheme_ && current != index)
            ui->horizontalLayout->insertWidget(index, followIndicator_, 0, Qt::AlignVCenter);
    }
    followIndicator_->setVisible(show);
    const bool wasContinuation = authorRunContinuation_;
    setAuthorRunContinuation(requestedAuthorRunContinuation_);
    if (wasContinuation == authorRunContinuation_) {
        updateReceiptIndicator();
        if (wasShown != show && !bubbleTheme_) emit dimensionsChanged();
    }
}

void PostWidget::updateReceiptIndicator()
{
    const QFontMetrics metrics(ui->time->font());
    const int markHeight = qMax(7, qRound((metrics.xHeight() + metrics.capHeight()) / 2.0));
    const int readWidth = qRound(markHeight * 1.62);
    updateHeaderLayout();
    if (presentationMode_ == PresentationMode::Pending) {
        if (!pendingDeliveryIndicator_)
            return;
        // Only Bubble has a spinner. Modern dims pending body content, not
        // the author, actions or timeline. No effect is allocated for ordinary
        // confirmed posts (including posts whose receipt is unavailable).
        pendingDeliveryIndicator_->setFixedSize(readWidth, markHeight);
        pendingDeliveryIndicator_->setAnimating(bubbleTheme_ && !pendingFailed_);
        const bool dim = !bubbleTheme_ && !pendingFailed_;
        for (auto* content : {static_cast<QWidget*>(messageContent),
                              static_cast<QWidget*>(attachments.get())}) {
            if (!content)
                continue;
            if (dim && !content->graphicsEffect()) {
                auto* effect = new QGraphicsOpacityEffect(content);
                effect->setObjectName(QStringLiteral("pendingDeliveryOpacity"));
                effect->setOpacity(0.5);
                content->setGraphicsEffect(effect);
            } else if (!dim && content->graphicsEffect()
                       && content->graphicsEffect()->objectName() == QLatin1String("pendingDeliveryOpacity")) {
                content->setGraphicsEffect(nullptr);
            }
        }
        if (pendingDeliveryLabel_) {
            auto colors = pendingDeliveryLabel_->palette();
            const auto color = bubbleTheme_ ? palette().color(QPalette::Disabled, QPalette::Text)
                : AppearancePalette::receiptColor(QColor(210, 62, 62), palette().color(QPalette::Window));
            colors.setColor(QPalette::WindowText, color);
            pendingDeliveryLabel_->setPalette(colors);
            const auto status = pendingDeliveryIndicator_->toolTip();
            pendingDeliveryLabel_->setText(bubbleTheme_ ? status : QStringLiteral("! ") + status);
        }
        scheduleBubbleFooter();
        updateContinuationChrome(hoverActionsWanted_);
        return;
    }
    if (presentationMode_ != PresentationMode::Interactive || !post.isOwnPost()
        || !ReadReceiptService::eligible(post)) {
        if (receiptIndicator_) {
            receiptIndicator_->setProperty("receiptState", 0);
            receiptIndicator_->hide();
        }
        scheduleBubbleFooter();
        updateContinuationChrome(hoverActionsWanted_);
        return;
    }
    auto* transport = session();
    const auto state = transport ? transport->readReceipts().status(post) : 1;
    // Server acceptance (also the fallback when read receipts are unsupported)
    // is the ordinary Modern state. Avoid even allocating a label for it.
    if (!bubbleTheme_ && state != 2) {
        if (receiptIndicator_) {
            receiptIndicator_->setProperty("receiptState", state);
            receiptIndicator_->hide();
        }
        updateContinuationChrome(hoverActionsWanted_);
        return;
    }
    if (!receiptIndicator_) {
        receiptIndicator_ = new QLabel(ui->postBody);
        receiptIndicator_->setObjectName(QStringLiteral("postReceiptIndicator"));
        receiptIndicator_->setTextFormat(Qt::PlainText);
        ui->postBody->installEventFilter(this);
    }
    // Bubble uses a corner overlay; Modern continuations use the avatar gutter.
    if (bubbleTheme_ || authorRunContinuation_) {
        ui->horizontalLayout->removeWidget(receiptIndicator_);
        QWidget* parent = bubbleTheme_ ? ui->postBody : this;
        if (receiptIndicator_->parentWidget() != parent)
            receiptIndicator_->setParent(parent);
    } else if (ui->horizontalLayout->indexOf(receiptIndicator_) < 0) {
        receiptIndicator_->setParent(ui->postBody);
        ui->horizontalLayout->insertWidget(headerMarkerIndex(),
                                           receiptIndicator_, 0, Qt::AlignVCenter);
    }
    receiptIndicator_->setAlignment(bubbleTheme_ ? Qt::AlignRight | Qt::AlignVCenter
                                                 : Qt::AlignLeft | Qt::AlignVCenter);
    const auto ids = transport ? transport->readReceipts().readers(post) : QStringList{};
    QStringList names;
    for (const auto& id : ids) names.append(storage().getUserDisplayNameByUserId(id));
    const auto description = !names.isEmpty() ? tr("Read by: %1").arg(names.join(QStringLiteral(", ")))
        : state == 2 ? tr("Conversation viewed by recipient") : tr("Accepted by server");
    receiptIndicator_->setProperty("receiptState", state);
    receiptIndicator_->setFont(ui->time->font());
    receiptIndicator_->setToolTip(authorRunContinuation_
        ? ui->time->toolTip() + QLatin1Char('\n') + description : description);
    receiptIndicator_->setAccessibleName(description);
    auto colors = ui->time->palette();
    const QColor background = bubbleTheme_ && bubbleOutgoingColor_.isValid()
        ? bubbleOutgoingColor_ : palette().color(QPalette::Window);
    const QColor preferred = state == 2 ? palette().color(QPalette::Link)
        : palette().color(QPalette::WindowText);
    colors.setColor(QPalette::WindowText, AppearancePalette::receiptColor(preferred, background));
    receiptIndicator_->setPalette(colors);
    // Psi's native DeliveryIndicator geometry, shared as SVG with Quick.
    // Keep the full double-check slot stable when the receipt changes.
    const int extent = bubbleTheme_ ? markHeight : qBound(7, markHeight, 9);
    const int slotWidth = bubbleTheme_ ? readWidth : qRound(extent * 1.62);
    const int markWidth = state == 2 ? slotWidth : qRound(extent * 1.17);
    receiptIndicator_->setPixmap(IconUtils::tintedSymbolicPixmap(
        state == 2 ? QStringLiteral(":/icons/receipt-read") : QStringLiteral(":/icons/receipt-sent"),
        colors.color(QPalette::WindowText), QSize(markWidth, extent), devicePixelRatioF()));
    receiptIndicator_->setFixedSize(slotWidth, extent);
    // Continuation visibility is owned by the clock/receipt switch below.
    if (bubbleTheme_ || !authorRunContinuation_)
        receiptIndicator_->show();
    scheduleBubbleFooter();
    updateContinuationChrome(hoverActionsWanted_);
}

void PostWidget::updateHeaderLayout()
{
    const bool show = bubbleTheme_ && followIndicator_ && !followIndicator_->isHidden();
    // The bell occupies only the header. The 4px gap to the text is
    // already included in the difference between outer and corner insets.
    const int width = show ? followIndicator_->width() : 0;
    const int height = show ? followIndicator_->height() : 0;
    auto* header = ui->horizontalLayout;
    // Separate the author header from the first content row by a small,
    // font-relative gap. Continuations have no header and keep their old spacing.
    const int gap = authorRunContinuation_ ? 0
        : qMax(2, qRound(QFontMetrics(chatFont_, this).height() * 0.25));
    const QMargins margins(0, 0, width, gap);
    const int savedHeight = bubbleHeaderSpacer_ ? bubbleHeaderSpacer_->sizeHint().height() : 0;
    if (header->contentsMargins() == margins && savedHeight == height)
        return;
    if (height && !bubbleHeaderSpacer_) {
        bubbleHeaderSpacer_ = new QSpacerItem(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
        header->addSpacerItem(bubbleHeaderSpacer_);
    }
    if (bubbleHeaderSpacer_)
        bubbleHeaderSpacer_->changeSize(0, height, QSizePolicy::Fixed, QSizePolicy::Fixed);
    header->setContentsMargins(margins);
    header->invalidate();
    updateGeometry();
    emit dimensionsChanged();
}

void PostWidget::scheduleBubbleFooter()
{
    if (!bubbleTheme_ || bubbleFooterPending_ || !presentationActive()
        || (!receiptIndicator_ && !pendingDeliveryIndicator_))
        return;
    bubbleFooterPending_ = true;
    QTimer::singleShot(0, this, [this] {
        if (bubbleTheme_ && presentationActive())
            updateBubbleFooter();
        bubbleFooterPending_ = false;
    });
}

void PostWidget::updateBubbleFooter()
{
    auto* layout = ui->verticalLayout;
    layout->activate();
    QWidget* delivery = pendingDeliveryIndicator_
        ? static_cast<QWidget*>(pendingDeliveryIndicator_) : receiptIndicator_;
    constexpr int inset = 6;
    constexpr int gap = 4;
    int bottomPadding = inset;
    if (delivery && !delivery->isHidden()) {
        // Evaluate the corner at the end of content, before any reserved
        // footer. This is independent of the current extra bottom padding.
        int contentBottom = inset;
        for (int i = layout->count() - 1; i >= 0; --i) {
            auto* item = layout->itemAt(i);
            if (item && !item->isEmpty()) {
                contentBottom = qMax(contentBottom, item->geometry().bottom() + 1);
                break;
            }
        }
        const int left = ui->postBody->width() - inset - delivery->width() - gap;
        const QRect corner(left, contentBottom - delivery->height() - gap,
                           delivery->width() + gap + inset, delivery->height() + gap);
        for (int i = layout->count() - 1; i >= 0; --i) {
            auto* item = layout->itemAt(i);
            if (!item || item->isEmpty() || !item->geometry().intersects(corner))
                continue;
            if (item->widget() == messageContent
                && !messageContent->intersectsContent(corner.translated(-messageContent->pos())))
                continue;
            bottomPadding += delivery->height() + gap;
            break;
        }
    }
    if (layout->contentsMargins().bottom() != bottomPadding) {
        layout->setContentsMargins(10, inset, 10, bottomPadding);
        updateGeometry();
        emit dimensionsChanged();
    }
    updateContinuationChrome(hoverActionsWanted_);
}

void PostWidget::updateContinuationChrome(bool showTime)
{
    QWidget* delivery = pendingDeliveryIndicator_
        ? static_cast<QWidget*>(pendingDeliveryIndicator_) : receiptIndicator_;
    if (bubbleTheme_ && followIndicator_ && !followIndicator_->isHidden()) {
        const int inset = ui->verticalLayout->contentsMargins().top();
        followIndicator_->move(qMax(0, ui->postBody->width() - inset - followIndicator_->width()), inset);
        followIndicator_->raise();
    }
    if (bubbleTheme_ && delivery && delivery->parentWidget() == ui->postBody) {
        const int inset = ui->verticalLayout->contentsMargins().top();
        delivery->move(qMax(0, ui->postBody->width() - inset - delivery->width()),
                       qMax(0, ui->postBody->height() - inset - delivery->height()));
        delivery->raise();
    }
    if (!continuationTime_) return;
    const int gutter = ui->authorAvatar->width();
    const int left = ui->authorAvatar->mapTo(this, QPoint()).x();
    const int top = presentationHeaderHeight() + ui->horizontalLayout_2->contentsMargins().top();
    const int lineHeight = QFontMetrics(chatFont_, this).height();
    const int clockHeight = QFontMetrics(continuationTime_->font(), this).height();
    continuationTime_->setFixedSize(gutter, clockHeight);
    continuationTime_->setAlignment((layoutDirection() == Qt::RightToLeft
        ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
    continuationTime_->move(left, top + qMax(0, (lineHeight - clockHeight) / 2));
    const bool fits = QFontMetrics(continuationTime_->font())
        .horizontalAdvance(continuationTime_->text()) <= gutter;
    const bool clockVisible = showTime && hovered_ && authorRunContinuation_
        && !wholeMessageSelectionMode_ && fits;
    const bool continuationReceipt = !bubbleTheme_ && authorRunContinuation_
        && receiptIndicator_ && receiptIndicator_->parentWidget() == this;
    if (continuationReceipt) {
        const bool read = receiptIndicator_->property("receiptState").toInt() == 2;
        receiptIndicator_->setVisible(read && !clockVisible && !wholeMessageSelectionMode_);
        const int x = layoutDirection() == Qt::RightToLeft ? left
            : left + gutter - receiptIndicator_->width();
        receiptIndicator_->move(x, top + qMax(0, (lineHeight - receiptIndicator_->height()) / 2));
        if (!receiptIndicator_->isHidden()) receiptIndicator_->raise();
        // The pointer reveals the clock instead of the check. Keep the
        // reader names available from that same gutter's tooltip.
        continuationTime_->setToolTip(read ? receiptIndicator_->toolTip() : ui->time->toolTip());
    } else {
        continuationTime_->setToolTip(ui->time->toolTip());
    }
    continuationTime_->setVisible(clockVisible);
    if (clockVisible) continuationTime_->raise();
}

void PostWidget::updateTimestampPalette()
{
    QColor muted = selectionColors().chatMuted;
    if (!muted.isValid()) {
        muted = palette().color(QPalette::WindowText);
        muted.setAlphaF(0.73f);
    }

    QPalette timePalette = ui->time->palette();
    timePalette.setColor(QPalette::WindowText, muted);
    timePalette.setColor(QPalette::Text, muted);
    ui->time->setPalette(timePalette);
    updateEditedIndicator();
    updatePriorityIndicator();
    updateFollowIndicator();
    updateReceiptIndicator();

    if (continuationTime_) {
        QColor continuationMuted = muted;
        if (!selectionColors().chatMuted.isValid()) continuationMuted.setAlphaF(0.50f);
        QPalette continuationPalette = continuationTime_->palette();
        continuationPalette.setColor(QPalette::WindowText, continuationMuted);
        continuationPalette.setColor(QPalette::Text, continuationMuted);
        continuationTime_->setPalette(continuationPalette);
    }

    if (dayBoundaryLabel_) {
        QPalette rules;
        if (selectionColors().chatDivider.isValid())
            rules.setColor(QPalette::Mid, selectionColors().chatDivider);
        dayBoundaryWidget_->setPalette(rules);
        // Follow the current post/theme foreground, including live palette
        // changes. Do not use Mid/Midlight as a label foreground role.
        QPalette dividerPalette = dayBoundaryLabel_->palette();
        dividerPalette.setColor(QPalette::WindowText, muted);
        dividerPalette.setColor(QPalette::Text, muted);
        dayBoundaryLabel_->setPalette(dividerPalette);
    }
}

void PostWidget::setCollection(Collection collection, std::function<void()> deleteDraft)
{
    collection_ = collection;
    deleteDraft_ = std::move(deleteDraft);
}

void PostWidget::requestPin(bool pinned)
{
    QPointer<Backend> origin = session();
    if (!origin || !presentationActive() || post.isDeleted || origin->pinChangePending(post.id)) return;
    origin->setPostPinnedChecked(post.id, post.channel_id, pinned,
        [guard = QPointer<PostWidget>(this), origin, pinned](bool ok) {
            if (ok || !guard || !origin || guard->session() != origin || !guard->presentationActive()) return;
            auto* warning = new QMessageBox(QMessageBox::Warning,
                pinned ? tr("Pin message") : tr("Unpin message"),
                tr("Could not update pinned messages. Please try again."), QMessageBox::Ok, guard);
            warning->setAttribute(Qt::WA_DeleteOnClose);
            warning->open();
        });
}

bool PostWidget::isSavedMessage() const
{
    // Flagged results can arrive before the preference snapshot.
    return collection_ == Collection::Saved || (session() && session()->isPostFlagged(post.id));
}

void PostWidget::refreshSaveAffordance()
{
    if (!saveAffordance_) return;
    const auto* transport = session();
    const bool saved = isSavedMessage();
    const QString text = saved ? tr("Remove from saved") : tr("Save message");
    saveAffordance_->setEnabled(transport != nullptr);
    saveAffordance_->setProperty(ThemeIconResourceProperty, savedPostIconPath(saved));
    saveAffordance_->update();
    saveAffordance_->setToolTip(text);
    saveAffordance_->setAccessibleName(text);
}

void PostWidget::updateHoverActionsPalette()
{
    if (auto* list = postListWidget()) {
        list->updatePostHoverActionsPalette(*this);
        return;
    }
    if (!hoverActions_) {
        return;
    }

    PostListWidget::styleHoverActions(*hoverActions_, palette().color(QPalette::Base),
                                      palette().color(QPalette::Mid));
}

void PostWidget::positionHoverActions()
{
    // Anchor floating actions to the message, below its presentation dividers.
    const int contentTop = presentationHeaderHeight();
    updateContinuationChrome(hoverActionsWanted_);

    if (auto* list = postListWidget()) {
        list->positionPostHoverActions(*this);
        return;
    }
    if (!hoverActions_ || !hoverActions_->parentWidget()) {
        return;
    }

    hoverActions_->adjustSize();
    QWidget* host = hoverActions_->parentWidget();
    const QPoint rowTopLeft = mapTo(host, QPoint(0, 0));
    const int maxX = std::max(0, host->width() - hoverActions_->width() - 4);
    const int maxY = std::max(0, host->height() - hoverActions_->height());

    const int x = std::max(
        0, std::min(rowTopLeft.x() + hoverAnchorRight() - hoverActions_->width() - 8,
                    maxX));
    const int y = std::max(
        0, std::min(rowTopLeft.y() + contentTop - hoverActions_->height() / 2, maxY));
    hoverActions_->move(x, y);
}

void PostWidget::beginQuotedReply()
{
    if (presentationActive() && parentChatArea && !post.isDeleted)
        QuotedReplyController::instance(*parentChatArea).begin(post);
}

QString PostWidget::postThreadFollowTeam() const
{
    if (!parentChatArea || !session() || !_account || post.isDeleted || post.id.isEmpty()
        || presentationMode_ != PresentationMode::Interactive)
        return {};
    const auto& channel = parentChatArea->getChannel();
    if (post.channel_id != channel.id)
        return {};
    return ThreadFollowModel::teamFor(*_account, channel,
        post.root_id.isEmpty() ? post.id : post.root_id, parentChatArea->teamContextId());
}

QPushButton* PostWidget::createReactionGroup(QHBoxLayout* actions, QWidget*& slot)
{
    // Reorder the pair together. Only the slot grows, to the left of the button.
    auto* group = new QWidget(actions->parentWidget());
    auto* pair = new QHBoxLayout(group);
    pair->setContentsMargins(0, 0, 0, 0);
    pair->setSpacing(0);
    slot = new QWidget(group);
    slot->setObjectName(QStringLiteral("reactionQuickBarSlot"));
    slot->setMaximumWidth(0);
    auto* content = new QHBoxLayout(slot);
    content->setContentsMargins(0, 0, 0, 0);
    content->setSpacing(0);
    pair->addWidget(slot);
    auto* button = createHoverButton(group, QStringLiteral(":/icons/emoji"), tr("Add reaction"));
    button->setObjectName(QStringLiteral("postReactionButton"));
    pair->addWidget(button);
    actions->addWidget(group);
    return button;
}

QPushButton* PostWidget::createHoverButton(QWidget* parent, const QString& resource, const QString& tooltip)
{
    auto* button = new ThemeIconButton(parent);
    button->setProperty(MenuFeedbackProperty, true);
    button->setProperty(ThemeIconResourceProperty, resource);
    button->setProperty(ThemeIconToolbarProperty, true);
    button->setFlat(true);
    sizeInterfaceAction(button, resource == QStringLiteral(":/icons/bell") ? 18 : 16, {28, 28});
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    return button;
}

QPushButton* PostWidget::createThreadFollowButton(QWidget* parent)
{
    auto* button = createHoverButton(parent, QStringLiteral(":/icons/bell"), tr("Thread subscription"));
    button->setObjectName(QStringLiteral("postThreadFollowButton"));
    button->setProperty(ThemeIconSubtextProperty, true);
    return button;
}

QString PostWidget::threadFollowActionText(bool known, bool following, bool loading, bool resolveOnClick)
{
    if (loading)
        return tr("Checking thread subscription…");
    if (!known)
        return resolveOnClick ? tr("Thread subscription") : tr("Thread subscription unavailable");
    return following ? tr("Unfollow thread") : tr("Follow thread");
}

void PostWidget::bindFollowAffordance(QPushButton* button)
{
    disconnect(followAffordanceConnection_);
    disconnect(followAffordancePendingConnection_);
    disconnect(followAffordanceRecoveryConnection_);
    followAffordance_ = button;
    if (!button)
        return;

    // The list lends one button to successive rows. Hover alone never fetches
    // membership, and a lookup or mutation can only update the current root.
    const auto display = [button](std::optional<bool> following, bool pending) {
        button->setProperty(ThemeIconResourceProperty, following.value_or(false)
            ? QStringLiteral(":/icons/bell-filled") : QStringLiteral(":/icons/bell"));
        button->setProperty(ThemeIconSubtextProperty, !following.value_or(false));
        button->setProperty(ThemeIconBusyProperty, pending);
        const auto label = threadFollowActionText(following.has_value(), following.value_or(false),
                                                  pending && !following.has_value(), true);
        button->setToolTip(label);
        button->setAccessibleName(label);
        button->setEnabled(!pending);
        button->update();
    };
    if (!session() || postThreadFollowTeam().isEmpty()) {
        display(std::nullopt, false);
        return;
    }
    auto& service = ThreadFollowService::instance(*session());
    const auto root = post.root_id.isEmpty() ? post.id : post.root_id;
    const auto refresh = [display, &service, root] {
        display(service.cachedFollowing(root), service.followUpdatePending(root));
    };
    refresh();
    followAffordanceConnection_ = connect(&service, &ThreadFollowService::membershipResolved,
        button, [refresh, root](const QString& id, bool) {
            if (id == root)
                refresh();
        });
    followAffordancePendingConnection_ = connect(&service, &ThreadFollowService::followUpdateChanged,
        button, [refresh, root](const QString& id) {
            if (id == root)
                refresh();
        });
    followAffordanceRecoveryConnection_ = connect(session(), &Backend::onRealtimeRecovered,
        button, refresh);
}

ThreadFollowModel* PostWidget::threadFollowModel()
{
    if (!postThreadFollow_) {
        postThreadFollow_ = new ThreadFollowModel;
        postThreadFollow_->setParent(this);
        connect(postThreadFollow_, &ThreadFollowModel::failed, this, &PostWidget::showThreadFollowFailure);
    }
    return postThreadFollow_;
}

QAction* PostWidget::addThreadFollowAction(QMenu& menu)
{
    const auto team = postThreadFollowTeam();
    if (team.isEmpty())
        return nullptr;
    const auto root = post.root_id.isEmpty() ? post.id : post.root_id;
    auto* model = threadFollowModel();
    QAction* action = menu.addAction(QString());
    action->setObjectName(QStringLiteral("postThreadFollowAction"));
    const auto refresh = [action, model] {
        const auto text = threadFollowActionText(model->known(), model->following(), model->loading());
        action->setText(text);
        action->setEnabled(model->canToggle());
        IconUtils::setMenuActionIcon(*action, model->following()
            ? QStringLiteral(":/icons/bell-filled") : QStringLiteral(":/icons/bell"));
    };
    connect(model, &ThreadFollowModel::changed, action, refresh);
    connect(action, &QAction::triggered, this, [this, model, team] {
        if (postThreadFollowTeam() == team)
            model->toggle();
    });
    model->bind(session(), team, root);
    refresh();
    return action;
}

void PostWidget::toggleThreadFollowing()
{
    const auto team = postThreadFollowTeam();
    if (team.isEmpty())
        return;
    const auto root = post.root_id.isEmpty() ? post.id : post.root_id;
    auto& service = ThreadFollowService::instance(*session());
    if (service.followUpdatePending(root))
        return;
    const QPointer<PostWidget> guard(this);
    const QPointer<Backend> transport(session());
    service.toggleFollowing(team, root, [guard, transport](bool success) {
        if (!success && guard && transport && guard->session() == transport)
            guard->showThreadFollowFailure();
    });
}

void PostWidget::showThreadFollowFailure()
{
    auto* warning = new QMessageBox(QMessageBox::Warning, tr("Thread subscription"),
        tr("Could not change thread subscription."), QMessageBox::Ok, window());
    warning->setAttribute(Qt::WA_DeleteOnClose);
    warning->open();
}

void PostWidget::openHintMenu(const QPoint& globalPos)
{
    if (menuHintAnchor()) showPostContextMenu(globalPos, false);
}

void PostWidget::showPostContextMenu(const QPoint& globalPos, bool resolveHit)
{
    if (post.isDeleted) {
        return;
    }

    setProperty("_mmqt_contextMenuActive", true);
    refreshMessageInk();
    update();

    QMenu menu(this);
    ContextMenus::install(menu, ContextMenus::Message);
    const auto icon = [](const QString& path) { return IconUtils::menuIcon(path); };
    // PostContextMenuRouter delivers every descendant's ContextMenu here, so
    // image targets are resolved from the original click point.
    QWidget* hit = resolveHit ? childAt(mapFromGlobal(globalPos)) : nullptr;
    AttachedImageFile* attachedImage = nullptr;
    AttachedBinaryFile* attachedBinary = nullptr;
#if BUILD_MULTIMEDIA
    AttachedVideoFile* attachedMedia = nullptr;
#endif
    for (QWidget* current = hit; current && current != this;
         current = current->parentWidget()) {
        if ((attachedImage = qobject_cast<AttachedImageFile*>(current))) {
            break;
        }
        if ((attachedBinary = qobject_cast<AttachedBinaryFile*>(current))) {
            break;
        }
#if BUILD_MULTIMEDIA
        if ((attachedMedia = qobject_cast<AttachedVideoFile*>(current))) {
            break;
        }
#endif
    }
    const MessageContentWidget::InlineImage inlineImage =
        !attachedImage && messageContent && hit && messageContent->isAncestorOf(hit)
            ? messageContent->inlineImageAt(globalPos)
            : MessageContentWidget::InlineImage {};
    if (attachedImage) {
        QPointer<AttachedImageFile> target(attachedImage);
        auto* imageEntry = menu.addAction(icon(QStringLiteral(":/icons/copy")), tr("Copy image"),
                       this, [this, target] {
            if (target) {
                AttachedImageFile::copyFileImageToClipboard(
                    attachmentService(), target->imageFileId(), target->displayedImage());
            }
        });
        imageEntry->setProperty("contextEntry", ContextMenus::Id::Image);
        auto* saveImageEntry = menu.addAction(tr("Save image as..."),
                       this, [target] {
            if (target) {
                target->saveImageAs();
            }
        });
        saveImageEntry->setProperty("contextEntry", ContextMenus::Id::SaveImage);
        menu.addSeparator();
    }
#if BUILD_MULTIMEDIA
    else if (attachedMedia) {
        QPointer<AttachedVideoFile> target(attachedMedia);
        auto* attachmentEntry = menu.addAction(tr("Save attachment as…"), this, [target] {
            if (target) target->saveAttachmentAs();
        });
        attachmentEntry->setProperty("contextEntry", ContextMenus::Id::Attachment);
        menu.addSeparator();
    }
#endif
    else if (attachedBinary) {
        QPointer<AttachedBinaryFile> target(attachedBinary);
        auto* attachmentEntry = menu.addAction(tr("Save attachment as…"), this, [target] {
            if (target) target->saveAttachmentAs();
        });
        attachmentEntry->setProperty("contextEntry", ContextMenus::Id::Attachment);
        menu.addSeparator();
    }
    else if (!inlineImage.isNull()) {
        auto* imageEntry = menu.addAction(icon(QStringLiteral(":/icons/copy")), tr("Copy image"),
                       this, [this, inlineImage] {
            AttachedImageFile::copyFileImageToClipboard(
                attachmentService(), inlineImage.fileId, inlineImage.rendered);
        });
        imageEntry->setProperty("contextEntry", ContextMenus::Id::Image);
        menu.addSeparator();
    }

    // One directory chooser for every file in the post, including images
    // rendered inline in its Markdown body (not only visible attachment cards).
    if (post.files.size() >= 2) {
        auto* allEntry = menu.addAction(
            icon(QStringLiteral(":/icons/menu-file")),
            tr("Save all attachments to…"),
            this, [this] {
                AttachmentBatchSave::chooseFolderAndSave(
                    attachmentService(), post.files, this);
            });
        allEntry->setProperty("contextEntry", ContextMenus::Id::All);
        menu.addSeparator();
    }

    if (presentationMode_ != PresentationMode::Interactive || !session()) {
        if (!hoveredLink.isEmpty()) {
            QAction* copyLinkAction = menu.addAction(
                icon(QStringLiteral(":/icons/link")), tr("Copy link to clipboard"));
            copyLinkAction->setProperty("contextEntry", ContextMenus::Id::CopyLink);
            connect(copyLinkAction, &QAction::triggered, this, [this] {
                QApplication::clipboard()->setText(hoveredLink);
            });
        }

        const QString selectedText = getSelectedText();
        if (!selectedText.isEmpty()) {
            QAction* copySelectedAction = menu.addAction(
                icon(QStringLiteral(":/icons/copy")), tr("Copy selected text"));
            copySelectedAction->setProperty("contextEntry", ContextMenus::Id::Selection);
            connect(copySelectedAction, &QAction::triggered, this, [selectedText] {
                QApplication::clipboard()->setText(selectedText);
            });
        }

        QAction* copyMessageAction = menu.addAction(
            icon(QStringLiteral(":/icons/copy")), tr("Copy message text"));
        copyMessageAction->setProperty("contextEntry", ContextMenus::Id::Copy);
        connect(copyMessageAction, &QAction::triggered, this, [this] {
            QApplication::clipboard()->setText(
                formatForClipboardSelection(messageOnly));
        });

        if (deleteDraft_) {
            auto* action = menu.addAction(icon(QStringLiteral(":/icons/trash")),
                QCoreApplication::translate("ContextMenus", "Delete draft"));
            action->setProperty("contextEntry", ContextMenus::Id::DeleteDraft);
            connect(action, &QAction::triggered, this, deleteDraft_);
        }
        if (presentationMode_ == PresentationMode::Pending && pendingCancel_) {
            menu.addSeparator();
            QAction* cancelAction = menu.addAction(
                icon(QStringLiteral(":/icons/trash")),
                tr("Cancel unsent message"));
            cancelAction->setProperty("contextEntry", ContextMenus::Id::Cancel);
            connect(cancelAction, &QAction::triggered, this, [this] {
                if (pendingCancel_) {
                    pendingCancel_();
                }
            });
        }

        if (post.author) {
            menu.addSeparator();
            QAction* profileAction = menu.addAction(
                icon(QStringLiteral(":/icons/members")),
                tr("View %1's profile").arg(post.author->getDisplayName()));
            profileAction->setProperty("contextEntry", ContextMenus::Id::Profile);
            connect(profileAction, &QAction::triggered, this, [this] {
                if (!post.author || !_account) {
                    return;
                }
                auto* dialog =
                    new UserProfileDialog(*_account, *post.author, this);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->show();
            });
        }

        menu.exec(globalPos);
        setProperty("_mmqt_contextMenuActive", false);
        refreshMessageInk();
        update();
        return;
    }

    if (parentChatArea) {
        const QString selection = getSelectedText();
        if (!selection.trimmed().isEmpty()) {
            auto* quoteEntry = menu.addAction(icon(QStringLiteral(":/icons/reply")), tr("Quote selection"), this,
                           [this, selection] {
                if (presentationActive() && parentChatArea && !post.isDeleted)
                    QuotedReplyController::instance(*parentChatArea).insertSelection(post, selection);
            });
            quoteEntry->setProperty("contextEntry", ContextMenus::Id::Quote);
        }
        QAction* replyAction = menu.addAction(icon(QStringLiteral(":/icons/reply")), tr("Reply"));
        replyAction->setProperty("contextEntry", ContextMenus::Id::Reply);
        connect(replyAction, &QAction::triggered, this, &PostWidget::beginQuotedReply);
        if (_account && threadHintAnchor()) {
            auto* open = menu.addAction(tr("Open thread"));
            open->setProperty("contextEntry", ContextMenus::Id::OpenThread);
            open->setObjectName(QStringLiteral("openThreadAction"));
            IconUtils::setMenuActionIcon(*open, QStringLiteral(":/icons/message-balloon"));
            connect(open, &QAction::triggered, this, &PostWidget::openThreadWindow);
            auto* current = menu.addAction(QCoreApplication::translate("ContextMenus", "Open in current tab"));
            current->setObjectName(QStringLiteral("openThreadInCurrentTabAction"));
            current->setProperty("contextEntry", ContextMenus::Id::OpenCurrentTab);
            IconUtils::setMenuActionIcon(*current, QStringLiteral(":/icons/message-balloon"));
            connect(current, &QAction::triggered, this, [this] {
                if (_account && threadHintAnchor())
                    emit parentChatArea->threadInCurrentTabRequested(post.root_id.isEmpty() ? post.id : post.root_id);
            });
            auto* openTab = menu.addAction(icon(QStringLiteral(":/icons/open-in-new-tab")),
                                           QObject::tr("Open in new tab"));
            openTab->setProperty("contextEntry", ContextMenus::Id::OpenTab);
            openTab->setObjectName(QStringLiteral("openThreadInTabAction"));
            connect(openTab, &QAction::triggered, this, &PostWidget::openThreadInNewTab);
            const bool tabOnly = ContextMenus::threadComboUsesNewTab();
            auto* combo = menu.addAction(tabOnly ? openTab->text() : open->text());
            combo->setProperty("contextEntry", ContextMenus::Id::OpenCombo);
            combo->setObjectName(QStringLiteral("openThreadComboAction"));
            IconUtils::setMenuActionIcon(*combo, tabOnly ? QStringLiteral(":/icons/open-in-new-tab")
                                                         : QStringLiteral(":/icons/message-balloon"));
            connect(combo, &QAction::triggered, this,
                    tabOnly ? &PostWidget::openThreadInNewTab : &PostWidget::openThreadWindow);
        }
        menu.addSeparator();
    }

    if (post.isOwnPost()) {
        if (parentChatArea) {
            QAction* editAction = menu.addAction(icon(QStringLiteral(":/icons/edit")), tr("Edit"));
            editAction->setProperty("contextEntry", ContextMenus::Id::Edit);
            connect(editAction, &QAction::triggered, this, [this] {
                parentChatArea->editPost(post);
            });
        }
        QAction* deleteAction = menu.addAction(icon(QStringLiteral(":/icons/trash")), tr("Delete"));
        deleteAction->setProperty("contextEntry", ContextMenus::Id::Delete);
        connect(deleteAction, &QAction::triggered, this, [this] {
            if (session()) session()->deletePost(post.id);
        });
        menu.addSeparator();
    }

    if (!hoveredLink.isEmpty()) {
        QAction* copyLinkAction = menu.addAction(icon(QStringLiteral(":/icons/link")),
                                                tr("Copy link to clipboard"));
        copyLinkAction->setProperty("contextEntry", ContextMenus::Id::CopyLink);
        connect(copyLinkAction, &QAction::triggered, this, [this] {
            QApplication::clipboard()->setText(hoveredLink);
        });
    }

    // Forward uses the server's canonical SiteURL so Mattermost expands a
    // native preview. Copy message link uses the team-independent redirect
    // URL instead, without an extra HTTP request.
    if (!post.id.isEmpty()) {
        QAction* forwardAction = menu.addAction(
            QIcon::fromTheme(QStringLiteral("mail-forward"),
                             icon(QStringLiteral(":/icons/link"))),
            tr("Forward"));
        forwardAction->setProperty("contextEntry", ContextMenus::Id::Forward);
        connect(forwardAction, &QAction::triggered, this, [this] {
            if (!session()) return;
            auto* dialog = new ForwardPostDialog(*session(), post, window(),
                parentChatArea ? parentChatArea->teamContextId() : QString(), _account.data());
            dialog->show();
        });
    }

    QAction* copyMessageLinkAction = menu.addAction(icon(QStringLiteral(":/icons/link")),
                                                    tr("Copy message link"));
    copyMessageLinkAction->setProperty("contextEntry", ContextMenus::Id::MessageLink);
    connect(copyMessageLinkAction, &QAction::triggered, this, [this] {
        if (!session()) return;
        const QString link = PostPermalinkService::redirectPermalink(*session(), post.id);
        if (!link.isEmpty()) {
            QApplication::clipboard()->setText(link);
        }
    });

    const QString selectedText = getSelectedText();
    if (!selectedText.isEmpty()) {
        QAction* copySelectedAction = menu.addAction(icon(QStringLiteral(":/icons/copy")),
                                                     tr("Copy selected text"));
        copySelectedAction->setProperty("contextEntry", ContextMenus::Id::Selection);
        connect(copySelectedAction, &QAction::triggered, this, [selectedText] {
            QApplication::clipboard()->setText(selectedText);
        });
    }

    QAction* copyMessageAction = menu.addAction(icon(QStringLiteral(":/icons/copy")),
                                                tr("Copy post message"));
    copyMessageAction->setProperty("contextEntry", ContextMenus::Id::Copy);
    connect(copyMessageAction, &QAction::triggered, this, [this] {
        QApplication::clipboard()->setText(formatForClipboardSelection(messageOnly));
    });

    QAction* unreadAction = menu.addAction(icon(QStringLiteral(":/icons/unread")),
                                           tr("Mark as unread"));
    unreadAction->setProperty("contextEntry", ContextMenus::Id::Unread);
    connect(unreadAction, &QAction::triggered, this, [this] {
        emit markUnreadRequested(post.id);
    });

    if (auto* follow = addThreadFollowAction(menu))
        follow->setProperty("contextEntry", ContextMenus::Id::Follow);

    const bool saved = isSavedMessage();
    QAction* saveAction = menu.addAction(
        icon(savedPostIconPath(saved)),
        saved ? tr("Remove from saved") : tr("Save message"));
    saveAction->setProperty("contextEntry", ContextMenus::Id::Save);
    connect(saveAction, &QAction::triggered, this, [this, saved] {
        if (session() && !post.isDeleted) {
            session()->setPostSaved(post.id, !saved);
        }
    });

    if (!post.isDeleted && !post.id.isEmpty()
        && QVersionNumber::fromString(session()->serverVersion()) >= QVersionNumber(7, 2)) {
        auto* reminder = menu.addMenu(icon(QStringLiteral(":/icons/clock")), tr("Remind me"));
        reminder->menuAction()->setProperty("contextEntry", ContextMenus::Id::Reminder);
        const QPointer<Backend> origin(session());
        const QString postId = post.id;
        PostTimeMenu::populate(*reminder, false, this, [guard = QPointer<PostWidget>(this), origin, postId](QDateTime when) {
            if (!guard || !origin || guard->session() != origin || guard->post.isDeleted)
                return;
            origin->postCreator().remindPost(postId, when.toSecsSinceEpoch(),
                [guard, origin](bool success, const QString& error) {
                    if (!success && guard && origin && guard->session() == origin)
                        QMessageBox::warning(guard, guard->tr("Reminder failed"), error);
                    // Success is confirmed by the server's ephemeral post.
                });
        });
    }

    const bool pinned = collection_ == Collection::Pinned || post.is_pinned;
    QAction* pinAction = menu.addAction(
        icon(QStringLiteral(":/icons/pin")),
        pinned ? tr("Unpin message") : tr("Pin message"));
    pinAction->setProperty("contextEntry", ContextMenus::Id::Pin);
    pinAction->setEnabled(!session()->pinChangePending(post.id));
    connect(pinAction, &QAction::triggered, this, [this, pinned] { requestPin(!pinned); });

    if (post.author) {
        menu.addSeparator();
        QAction* profileAction = menu.addAction(
            icon(QStringLiteral(":/icons/members")),
            tr("View %1's profile").arg(post.author->getDisplayName()));
        profileAction->setProperty("contextEntry", ContextMenus::Id::Profile);
        connect(profileAction, &QAction::triggered, this, [this] {
            if (!post.author || !_account) {
                return;
            }
            auto* dialog = new UserProfileDialog(*_account, *post.author, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->show();
        });
    }

    menu.exec(globalPos);
    setProperty("_mmqt_contextMenuActive", false);
    refreshMessageInk();
    update();
}

void PostWidget::setEphemeralMentionNotice(const QJsonObject& ephemeralPost)
{
    if (presentationMode_ != PresentationMode::Interactive || !parentChatArea
        || post.isDeleted || !post.isOwnPost()) {
        return;
    }
    const QJsonObject details = ephemeralPost.value(QStringLiteral("props"))
        .toObject().value(QStringLiteral("add_channel_member")).toObject();
    if (ephemeralPost.value(QStringLiteral("type")).toString()
            != QStringLiteral("system_ephemeral") || details.isEmpty()) {
        return;
    }

    const QString noticeId = ephemeralPost.value(QStringLiteral("id")).toString();
    if (noticeId.isEmpty() || ephemeralMentionId_ == noticeId) {
        return;
    }
    const QJsonArray ids = details.value(
        QStringLiteral("not_in_channel_user_ids")).toArray();
    const QJsonArray usernames = details.value(
        QStringLiteral("not_in_channel_usernames")).toArray();
    const QJsonArray groupUsernames = details.value(
        QStringLiteral("not_in_groups_usernames")).toArray();
    if (ids.size() != usernames.size()
        || (usernames.isEmpty() && groupUsernames.isEmpty())) {
        return;
    }

    // Server-side group restrictions are not bypassed even when the sender
    // otherwise has manage_*_channel_members. Never offer to add these users.
    QSet<QString> restrictedIds;
    for (const QJsonValue& value : details.value(
             QStringLiteral("not_in_groups_user_ids")).toArray()) {
        restrictedIds.insert(value.toString());
    }
    QSet<QString> restrictedNames;
    for (const QJsonValue& value : groupUsernames) {
        restrictedNames.insert(value.toString());
    }

    ephemeralMentionId_ = noticeId;
    ephemeralInviteCandidates_.clear();
    QStringList mentionedNames;
    QStringList nonInvitableNames;
    for (int i = 0; i < ids.size(); ++i) {
        const QString userId = ids.at(i).toString();
        const QString username = usernames.at(i).toString();
        if (username.isEmpty()) {
            continue;
        }
        const QString display = QStringLiteral("@") + username;
        mentionedNames.append(display);
        if (restrictedIds.contains(userId) || restrictedNames.contains(username)) {
            nonInvitableNames.append(display);
        } else if (!userId.isEmpty()) {
            ephemeralInviteCandidates_.append(qMakePair(userId, username));
        }
    }
    for (const QJsonValue& value : groupUsernames) {
        const QString username = value.toString();
        if (!username.isEmpty()) {
            const QString display = QStringLiteral("@") + username;
            if (!mentionedNames.contains(display)) {
                mentionedNames.append(display);
            }
            if (!nonInvitableNames.contains(display)) {
                nonInvitableNames.append(display);
            }
        }
    }
    if (mentionedNames.isEmpty()) {
        return;
    }

    if (!ephemeralMentionRow_) {
        ephemeralMentionRow_ = new QWidget(this);
        ephemeralMentionRow_->setObjectName(QStringLiteral("ephemeralMentionNotice"));
        auto* rowLayout = new QVBoxLayout(ephemeralMentionRow_);
        rowLayout->setContentsMargins(0, 4, 0, 4);
        rowLayout->setSpacing(4);

        ephemeralMentionLabel_ = new QLabel(ephemeralMentionRow_);
        ephemeralMentionLabel_->setObjectName(QStringLiteral("ephemeralMentionText"));
        ephemeralMentionLabel_->setWordWrap(true);
        ephemeralMentionLabel_->setTextFormat(Qt::PlainText);
        ephemeralMentionLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        rowLayout->addWidget(ephemeralMentionLabel_);

        ephemeralMentionInviteButton_ = new TextLinkButton(ephemeralMentionRow_);
        ephemeralMentionInviteButton_->setObjectName(
            QStringLiteral("inviteMentionedUsersButton"));
        connect(ephemeralMentionInviteButton_, &QToolButton::clicked,
                this, &PostWidget::inviteEphemeralMentionedUsers);

        auto* actions = new QHBoxLayout;
        actions->setContentsMargins(0, 0, 0, 0);
        actions->addWidget(ephemeralMentionInviteButton_, 0, Qt::AlignLeft);
        actions->addStretch();
        rowLayout->addLayout(actions);

        ephemeralMentionFeedback_ = new QLabel(ephemeralMentionRow_);
        ephemeralMentionFeedback_->setObjectName(
            QStringLiteral("ephemeralMentionFeedback"));
        ephemeralMentionFeedback_->setTextFormat(Qt::PlainText);
        ephemeralMentionFeedback_->setWordWrap(true);
        ephemeralMentionFeedback_->hide();
        rowLayout->addWidget(ephemeralMentionFeedback_);

        // This is visual chrome *under the original post*, not an additional
        // source row. The underlying server timeline and read cursor stay intact.
        ui->verticalLayout->addWidget(ephemeralMentionRow_);
    }

    ephemeralMentionLabel_->setText(
        tr("%1 did not get notified by your mention because they are not in this channel.")
            .arg(mentionedNames.join(QStringLiteral(", "))));
    if (!nonInvitableNames.isEmpty()) {
        ephemeralMentionLabel_->setText(
            ephemeralMentionLabel_->text() + QLatin1Char(' ')
            + tr("%1 cannot be invited because of the channel's group restrictions.")
                  .arg(nonInvitableNames.join(QStringLiteral(", "))));
    }
    if (parentChatArea->channel.membershipPolicyEnforced) {
        ephemeralMentionLabel_->setText(
            ephemeralMentionLabel_->text() + QLatin1Char(' ')
            + tr("This channel's membership policy prevents direct invitations."));
    }
    ephemeralMentionFeedback_->hide();
    ephemeralMentionInviteButton_->setText(tr("Add to channel"));
    ephemeralMentionInviteButton_->hide();
    ephemeralMentionInviteButton_->setEnabled(false);
    ephemeralMentionRow_->show();

    if (session() && !ephemeralInviteCandidates_.isEmpty()
        && !parentChatArea->channel.membershipPolicyEnforced) {
        const QString currentId = ephemeralMentionId_;
        QPointer<PostWidget> guard(this);
        session()->canAddChannelMembers(parentChatArea->channel,
            [guard, currentId](bool permitted) {
                if (!guard || !guard->presentationActive() || guard->ephemeralMentionId_ != currentId
                    || !guard->ephemeralMentionInviteButton_) {
                    return;
                }
                guard->ephemeralMentionInviteButton_->setVisible(permitted);
                guard->ephemeralMentionInviteButton_->setEnabled(permitted);
                guard->ui->verticalLayout->invalidate();
                guard->updateGeometry();
                emit guard->dimensionsChanged();
            });
    }

    ui->verticalLayout->invalidate();
    updateGeometry();
    emit dimensionsChanged();
}

void PostWidget::inviteEphemeralMentionedUsers()
{
    if (!session() || !parentChatArea || !ephemeralMentionInviteButton_
        || ephemeralInviteCandidates_.isEmpty()) {
        return;
    }
    ephemeralMentionInviteButton_->setEnabled(false);
    ephemeralMentionInviteButton_->setText(tr("Adding…"));

    struct InviteBatch {
        int remaining = 0;
        QStringList failures;
    };
    auto batch = std::make_shared<InviteBatch>();
    const auto candidates = ephemeralInviteCandidates_;
    batch->remaining = candidates.size();

    QPointer<PostWidget> guard(this);
    const QString noticeId = ephemeralMentionId_;
    for (const auto& candidate : candidates) {
        const QString userId = candidate.first;
        const QString username = candidate.second;
        session()->addChannelMember(parentChatArea->channel, userId,
            [guard, noticeId, batch, userId, username]
            (bool success, const QString& error) {
                if (!guard || !guard->presentationActive() || guard->ephemeralMentionId_ != noticeId) {
                    return;
                }
                if (success) {
                    auto& remaining = guard->ephemeralInviteCandidates_;
                    for (int i = remaining.size() - 1; i >= 0; --i) {
                        if (remaining.at(i).first == userId) {
                            remaining.removeAt(i);
                        }
                    }
                } else {
                    batch->failures.append(
                        QStringLiteral("@%1: %2").arg(username, error));
                }

                if (--batch->remaining != 0) {
                    return;
                }
                if (guard->ephemeralInviteCandidates_.isEmpty()) {
                    guard->ephemeralMentionRow_->hide();
                    emit guard->ephemeralInviteDismissed(guard->post.create_at);
                } else {
                    guard->ephemeralMentionInviteButton_->setText(
                        guard->tr("Retry adding"));
                    guard->ephemeralMentionInviteButton_->setEnabled(true);
                    guard->ephemeralMentionFeedback_->setText(
                        batch->failures.join(QLatin1Char('\n')));
                    guard->ephemeralMentionFeedback_->show();
                }
                guard->ui->verticalLayout->invalidate();
                guard->updateGeometry();
                emit guard->dimensionsChanged();
            });
    }
}

void PostWidget::setPendingAttachmentLabels(const QHash<QString, QString>& labels)
{
    if (presentationMode_ == PresentationMode::Pending && attachments)
        attachments->setUploadLabels(labels);
}

void PostWidget::setPendingDeliveryPresentation(
    const QString& statusText,
    bool failed,
    std::function<void()> retry,
    std::function<void()> cancel)
{
    if (presentationMode_ != PresentationMode::Pending) {
        return;
    }

    pendingRetry_ = std::move(retry);
    pendingCancel_ = std::move(cancel);
    pendingFailed_ = failed;

    if (pendingDeliveryIndicator_) {
        pendingDeliveryIndicator_->setToolTip(statusText);
        pendingDeliveryIndicator_->setAccessibleName(statusText);
    }

    // A textual row appears only when user action is needed.
    if (!failed) {
        updateReceiptIndicator();
        if (!pendingDeliveryRow_ || !pendingDeliveryRow_->isVisible()) {
            return;
        }
        pendingDeliveryRow_->hide();
        ui->verticalLayout->invalidate();
        updateGeometry();
        QTimer::singleShot(0, this, [this] {
            ui->verticalLayout->invalidate();
            ui->verticalLayout->activate();
            updateGeometry();
            emit dimensionsChanged();
        });
        return;
    }

    const bool geometryChanged =
        !pendingDeliveryRow_ || !pendingDeliveryRow_->isVisible();

    if (!pendingDeliveryRow_) {
        pendingDeliveryRow_ = new QWidget(this);
        auto* layout = new QHBoxLayout(pendingDeliveryRow_);
        layout->setContentsMargins(0, 4, 0, 0);
        layout->setSpacing(6);

        pendingDeliveryLabel_ = new QLabel(pendingDeliveryRow_);
        pendingDeliveryLabel_->setTextFormat(Qt::PlainText);
        pendingDeliveryLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(pendingDeliveryLabel_);
        layout->addStretch();

        pendingRetryButton_ = new CompactPushButton(tr("Retry"), pendingDeliveryRow_);
        pendingRetryButton_->setFlat(true);
        pendingRetryButton_->setCursor(Qt::PointingHandCursor);
        pendingRetryButton_->setToolTip(tr("Retry sending this message"));
        connect(pendingRetryButton_, &QPushButton::clicked, this, [this] {
            if (pendingRetry_) {
                pendingRetry_();
            }
        });
        layout->addWidget(pendingRetryButton_);

        pendingCancelButton_ = new CompactPushButton(tr("Cancel"), pendingDeliveryRow_);
        pendingCancelButton_->setFlat(true);
        pendingCancelButton_->setCursor(Qt::PointingHandCursor);
        pendingCancelButton_->setToolTip(tr("Cancel this unsent message"));
        connect(pendingCancelButton_, &QPushButton::clicked, this, [this] {
            if (pendingCancel_) {
                pendingCancel_();
            }
        });
        layout->addWidget(pendingCancelButton_);

        ui->verticalLayout->addWidget(pendingDeliveryRow_);
    }

    updateReceiptIndicator();
    pendingRetryButton_->setVisible(true);
    pendingCancelButton_->setVisible(static_cast<bool>(pendingCancel_));
    pendingDeliveryRow_->show();

    if (!geometryChanged) {
        return;
    }

    pendingDeliveryRow_->updateGeometry();
    ui->verticalLayout->invalidate();
    updateGeometry();
    QTimer::singleShot(0, this, [this] {
        if (!pendingDeliveryRow_) {
            return;
        }
        ui->verticalLayout->invalidate();
        ui->verticalLayout->activate();
        updateGeometry();
        emit dimensionsChanged();
    });
}

void PostWidget::refreshDirectoryName(bool request)
{
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (!_account || !post.author || post.poll) return;
    const auto local = _account->directoryName(*post.author, request && session() && isVisible());
    const auto text = local.isEmpty() ? post.serverAuthorName() : local;
    if (ui->authorName->text() != text) {
        ui->authorName->setText(text);
        updateBubbleWidth();
    }
#else
    Q_UNUSED(request);
#endif
}

void PostWidget::setAuthor(const BackendUser* user)
{
    if (!presentationActive()) return;
	if (!user) {
		return;
	}

    if (boundAuthor_ != user)
        ui->authorAvatar->clear();
    boundAuthor_ = user;
    if (parentChatArea && presentationMode_ == PresentationMode::Interactive) {
        ui->authorName->setCursor(user->username.isEmpty() ? Qt::IBeamCursor : Qt::PointingHandCursor);
        ui->authorName->setToolTip(user->username.isEmpty() ? QString() : QLatin1Char('@') + user->username);
    }
	post.author = user;
    ui->authorName->setText(post.getDisplayAuthorName());
#ifdef MATTERLEAST_HAS_DIRECTORY
    ui->authorName->setTextFormat(Qt::PlainText);
    refreshDirectoryName(false);
    if (auto* directory = ActiveDirectory::get(session()); directory && directory->enabled())
        QTimer::singleShot(240, this, [this] { refreshDirectoryName(); });
#endif
    updateBubbleWidth();
    updateAuthorStatusEmoji();
    updateAuthorNameColor(ui->authorName, post.isOwnPost(), palette());

	connect(user, &BackendUser::onAvatarChanged,
	        this, &PostWidget::updateAuthorAvatar, Qt::UniqueConnection);
	connect(user, &BackendUser::onStatusChanged,
	        this, &PostWidget::updateAuthorAvatar, Qt::UniqueConnection);
    connect(user, &BackendUser::onCustomStatusChanged,
            this, &PostWidget::updateAuthorStatusEmoji, Qt::UniqueConnection);

	if (auto* account = _account.data(); account)
	    AvatarService::forAccount(*account)->ensureAvatar(*user);
	if (!user->avatar.isNull() && user->avatar_picture_update == user->last_picture_update) {
		updateAuthorAvatar();
	}

    // onStatusChanged already refreshes every bound row for this user.
    if (user->status.isEmpty() && session())
        UserProfileService::instance(*session()).ensureStatuses({user->id});
}

void PostWidget::updateAuthorStatusEmoji()
{
    if (!presentationActive()) return;
    if (!statusEmojiLabel_) return;
    if (!post.author || authorRunContinuation_) {
        HoverEmoji::clear(statusEmojiLabel_);
        statusEmojiLabel_->hide();
        return;
    }
    const int size = qBound(14, QFontMetrics(ui->authorName->font()).height(), 22);
    QString source;
    const QPixmap image = UserStatusEmoji::pixmap(
        emojiRegistry(), *post.author, size, ui->authorName->font(), &source);
    HoverEmoji::setLabel(statusEmojiLabel_, image, source);
    statusEmojiLabel_->setToolTip(UserStatusEmoji::text(*post.author));
    statusEmojiLabel_->setVisible(!image.isNull());
}

void PostWidget::updateAuthorAvatar()
{
    if (!presentationActive()) return;
    if (authorRunContinuation_ || !ui->authorAvatar->width()) {
        ui->authorAvatar->clear();
        return;
    }

	if (!post.author || post.author->avatar.isNull()) {
		ui->authorAvatar->clear();
		return;
	}

	const QPixmap pixmap = avatarPixmap(post.author->avatar);
	if (pixmap.isNull())
	    return; // A cache miss is not an avatar removal.
	ui->authorAvatar->setPixmap(
		AvatarUtils::withStatus(pixmap, ui->authorAvatar->width(), post.author->status,
                                ui->authorAvatar->width() / 4,
		                        palette().color(QPalette::Window)));
}

void PostWidget::refreshCallActions()
{
    if (!callActions_ || !presentationActive()) return;
    QString action;
    if (session() && PluginManager::instance() && !post.isDeleted && !post.hidden) {
        const bool ended = post.props.toObject().value(QStringLiteral("end_at")).toVariant().toLongLong() > 0;
        action = PluginManager::instance()->callCardAction(_account->id(), post.channel_id, post.id, ended);
    }
    const bool visible = !action.isEmpty();
    const bool decline = action == QLatin1String("accept");
    const auto label = decline ? tr("Accept") : action == QLatin1String("callback")
        ? (post.isOwnPost() ? tr("Call again") : tr("Call back")) : tr("Join call");
    const bool geometryChanged = visible != !callActions_->isHidden()
        || decline != !callDecline_->isHidden() || callPrimary_->text() != label;
    callPrimary_->setProperty("callAction", action);
    callPrimary_->setText(label);
    callDecline_->setVisible(decline);
    callActions_->setVisible(visible);
    // The actionable card replaces the server's generic status text. Keep
    // the fallback when offline or no action is currently available.
    messageContent->setVisible(!visible);
    if (geometryChanged) emit dimensionsChanged();
}

void PostWidget::setEdited(const QString& message)
{
    setAuthorRunContinuation(requestedAuthorRunContinuation_);
    updateEditedIndicator();
    updatePriorityIndicator();
    updateReceiptIndicator();
    updateBubbleWidth();
	messageContent->setMessage(displayMessage(post, message));
    refreshCallActions();
    refreshForwardedInfo();
	refreshPermalinkPreviews();

	if (post.poll) {
		clearMessageText();
		std::unique_ptr<PostPoll> newPoll =
			std::make_unique<PostPoll>(session(), post, *post.poll, this);
		ui->verticalLayout->replaceWidget(poll.get(), newPoll.get());
		poll = std::move(newPoll);
	}
}

AttachmentService& PostWidget::attachmentService() const
{
    return _account->attachments();
}

Storage& PostWidget::storage() const
{
    return *_account->storage();
}

EmojiRegistry& PostWidget::emojiRegistry() const
{
    return _account->emojiRegistry();
}

QString PostWidget::mentionTeamId() const
{
    if (!parentChatArea || parentChatArea->channel.id != post.channel_id)
        return {};
    return mentionTeamFor(parentChatArea->channel, parentChatArea->teamContextId());
}

void PostWidget::refreshMentionLinks()
{
    if (!presentationActive()) return;
    if (!messageContent || post.poll || post.isDeleted) {
        return;
    }
    messageContent->setMessage(displayMessage(post, post.message));
}

void PostWidget::bindMessageContent(MessageContentWidget* content)
{
    if (!presentationActive()) return;
    if (content != messageContent) {
        structuredContent_.removeAll(QPointer<MessageContentWidget>());
        structuredContent_.append(content);
    }
    content->setEmojiRegistry(&emojiRegistry());
    connect(content, &MessageContentWidget::dimensionsChanged, this, &PostWidget::dimensionsChanged);
    connect(content, &MessageContentWidget::contentRebuilt, this, [this, content] {
        connectMessageLinks(content);
        refreshMessageInk();
        refreshEmbeddedSelection(content);
        updateBubbleWidth();
    });
	connect(content, &MessageContentWidget::linkHovered,
	        this, [this](const QString& link) {
		qDebug() << "Link hovered:" << link;
		hoveredLink = link;
	});
    connect(content, &MessageContentWidget::linkDragRequested,
            this, [content](const QString& link) {
        const QUrl url(link);
        if (!url.isValid() || url.isEmpty()) {
            return;
        }

        // text/uri-list is the interoperable payload browsers expect when a
        // hyperlink is dragged from a page; text/plain keeps address-bar and
        // text drop targets useful as well.
        auto* mimeData = new QMimeData;
        mimeData->setUrls({url});
        mimeData->setText(url.toString());

        QDrag drag(content);
        drag.setMimeData(mimeData);
        drag.exec(Qt::CopyAction);
    });
}

void PostWidget::connectMessageLinks(MessageContentWidget* content)
{
    if (!presentationActive()) return;
    QHash<QString, QString> groupMentionIds;
    const QString teamId = mentionTeamId();
    if (session() && !teamId.isEmpty()) {
        groupMentionIds = MentionGroupService::instance(*session()).mentionIds(teamId);
    }

	const auto browsers = content->findChildren<QTextBrowser*>();
	for (QTextBrowser* browser : browsers) {
		if (!browser) {
			continue;
		}

        const BackendChannel* sourceChannel = storage().getChannelById(post.channel_id);
        const BackendTeam* team = sourceChannel ? sourceChannel->team : nullptr;
        if (!team && parentChatArea)
            team = storage().getTeamById(parentChatArea->teamContextId());
        const QString teamName = team ? team->name : QString();
        UserMentionLinkifier::linkify(
            *browser->document(), groupMentionIds, teamName);

        // Both post bodies and channel topics use the same async display-name
        // resolution. Anchors keep their original team+slug destinations.
        QPointer<PostWidget> owner(this);
        if (_account) UserMentionLinkifier::resolveUserDisplayNames(
            *browser->document(), *_account, this, [owner] {
                if (owner && owner->presentationActive()) {
                    owner->updateBubbleWidth();
                    emit owner->dimensionsChanged();
                }
            });
        if (session()) UserMentionLinkifier::resolveChannelDisplayNames(
            *browser->document(), *session(), teamName, this, [owner] {
                if (owner && owner->presentationActive()) {
                    emit owner->dimensionsChanged();
                }
            });

		browser->setOpenLinks(false);
		browser->setOpenExternalLinks(false);
        browser->setContextMenuPolicy(Qt::CustomContextMenu);
        browser->viewport()->installEventFilter(this);
        QObject::disconnect(browser, nullptr, this, nullptr);
		connect(browser, &QTextBrowser::anchorClicked, this,
		        [this](const QUrl& url) {
            if (url.scheme() == QStringLiteral("mattermost-user")) {
                const QString username = internalLinkValue(url);
                if (!username.isEmpty()) {
                    openUserProfile(username);
                }
                return;
            }
            if (url.scheme() == QStringLiteral("mattermost-group")) {
                const QString groupId = internalLinkValue(url);
                if (!groupId.isEmpty()) {
                    openGroupMention(groupId);
                }
                return;
            }
			if (_account) _account->navigation().openUrl(url);
		});

	}

    const auto codeEditors = content->findChildren<QPlainTextEdit*>();
    for (QPlainTextEdit* editor : codeEditors) {
        if (!editor) {
            continue;
        }
        editor->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::disconnect(editor, nullptr, this, nullptr);
        connect(editor, &QWidget::customContextMenuRequested, this,
                [this, editor](const QPoint& pos) {
            showPostContextMenu(editor->viewport()->mapToGlobal(pos));
        });
    }
}

void PostWidget::openUserProfile(const QString& username)
{
    if (!session()) return;
    QPointer<PostWidget> guard(this);
    const QPointer<Backend> requestSession(session());
    UserProfileService::instance(*session()).ensureUserByUsername(
        username, [guard, requestSession](const BackendUser* user) {
            if (!guard || !guard->presentationActive() || !user || !requestSession
                || guard->session() != requestSession.data()) {
                return;
            }
            UserProfileDialog::showTransient(*guard->_account, *user, guard);
        });
}

void PostWidget::applyChatFont(const QString& serializedFont,
                               bool notifyGeometry)
{
    QFont nextFont;
    if (serializedFont.isEmpty() || !nextFont.fromString(serializedFont)) {
        nextFont = QApplication::font();
    }

    chatFont_ = nextFont;
    if (dayBoundaryLabel_)
        dayBoundaryLabel_->setFont(chatFont_);
    if (unreadBoundaryLabel_)
        unreadBoundaryLabel_->setFont(chatFont_);
    if (forwardedInfoLabel_) {
        QFont forwardedFont = chatFont_;
        forwardedFont.setItalic(true);
        if (forwardedFont.pointSizeF() > 0) {
            forwardedFont.setPointSizeF(
                std::max(1.0, forwardedFont.pointSizeF() * 0.90));
        }
        forwardedInfoLabel_->setFont(forwardedFont);
    }

    // The designer's legacy 8 pt / 16 px author label truncated larger chat
    // fonts. The nickname uses the same body size, only with bold weight.
    QFont authorFont = chatFont_;
    authorFont.setBold(true);
    ui->authorName->setMaximumHeight(QWIDGETSIZE_MAX);
    ui->authorName->setFont(authorFont);
    updateAuthorStatusEmoji();

    // Timestamp belongs to author chrome, not message-body typography.
    // Both the normal post time and continuation hover time use the same
    // compact font relative to the author header.
    QFont headerTimeFont = ui->authorName->font();
    headerTimeFont.setBold(false);
    if (headerTimeFont.pointSizeF() > 0) {
        headerTimeFont.setPointSizeF(
            std::max(1.0, headerTimeFont.pointSizeF() * 0.90));
    }
    ui->time->setMaximumHeight(QWIDGETSIZE_MAX);
    ui->time->setFont(headerTimeFont);
    ui->horizontalLayout->setSpacing(
        qMax(2, qRound(QFontMetrics(ui->authorName->font()).height() * 0.30)));

    if (continuationTime_) {
        continuationTime_->setFont(ui->time->font());
    }
    updateTimestampPresentation();
    updateTimestampPalette();

    if (threadSummary) {
        threadSummary->setFont(chatFont_);
    }
    if (reactions) {
        reactions->setFont(chatFont_);
    }
    if (attachments) {
        attachments->setFont(chatFont_);
    }
    updateEngagementRowMetrics();
    updateBubbleWidth();

    if (notifyGeometry) {
        QTimer::singleShot(0, this, [this] {
            updateGeometry();
            emit dimensionsChanged();
        });
    }
}

void PostWidget::openGroupMention(const QString& groupId)
{
    const QString teamId = mentionTeamId();
    if (teamId.isEmpty() || !session()) {
        return;
    }

    auto& service = MentionGroupService::instance(*session());
    const MentionGroup* group = service.groupById(teamId, groupId);
    if (!group) return;
    const QString title = !group->displayName.isEmpty()
        ? group->displayName : QStringLiteral("@") + group->name;

    QPointer<PostWidget> guard(this);
    service.retrieveMembers(groupId,
        [guard, title, teamId, transport = QPointer<Backend>(session())](QVector<MentionGroupMember> members) {
            if (!guard || !guard->presentationActive() || !transport
                || guard->session() != transport.data() || guard->mentionTeamId() != teamId) {
                return;
            }

            auto* menu = new QMenu(guard);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            if (!title.isEmpty()) {
                QAction* titleAction = menu->addAction(title);
                titleAction->setEnabled(false);
                menu->addSeparator();
            }

            if (members.isEmpty()) {
                QAction* emptyAction = menu->addAction(guard->tr("No members"));
                emptyAction->setEnabled(false);
            } else {
                for (const MentionGroupMember& member : members) {
                    auto* action = menu->addAction(QString());
                    const auto refresh = [guard, action, member] {
                        if (!guard || !guard->presentationActive()) return;
                        auto label = guard->storage().directoryName(member.id, member.username);
                        if (label.isEmpty()) label = member.displayName;
                        if (!member.username.isEmpty()
                            && label.compare(member.username, Qt::CaseInsensitive) != 0)
                            label += QStringLiteral(" (@") + member.username + QLatin1Char(')');
                        action->setText(label.replace("&", "&&"));
                    };
                    refresh();
#ifdef MATTERLEAST_HAS_DIRECTORY
                    if (auto* directory = ActiveDirectory::forSession(guard->session()))
                        QObject::connect(directory, &ActiveDirectory::changed, action, refresh);
#endif
                    const QString username = member.username;
                    QObject::connect(action, &QAction::triggered, guard,
                                     [guard, username] {
                        if (guard && !username.isEmpty()) {
                            guard->openUserProfile(username);
                        }
                    });
                }
            }
            menu->popup(QCursor::pos());
        });
}

void PostWidget::ensureEngagementRow()
{
    if (engagementRow_) {
        return;
    }

    engagementRow_ = new QWidget(this);
    engagementRow_->setObjectName(QStringLiteral("postEngagementRow"));
    engagementRow_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    engagementLayout_ = new EngagementLayout(engagementRow_);
    engagementRow_->installEventFilter(this);
    engagementLayout_->setContentsMargins(0, 0, 0, 0);
    engagementLayout_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    updateEngagementRowMetrics();

    ui->verticalLayout->addWidget(engagementRow_);
}

int PostWidget::inlineEngagementGap() const
{
    return qMax(1, qRound(QFontMetrics(chatFont_).height() * 1.5));
}

int PostWidget::inlineEngagementWidth() const
{
    return threadSummary->sizeHint().width() + inlineEngagementGap() + reactions->sizeHint().width();
}

void PostWidget::updateEngagementRowMetrics()
{
    if (!engagementLayout_)
        return;

    const bool stacked = MLOptions::instance()->value<bool>(CHAT_STACK_REACTIONS, false)
        || (threadSummary && reactions && engagementRow_->isVisible()
            && inlineEngagementWidth() > engagementRow_->width());
    const auto direction = stacked ? QBoxLayout::BottomToTop : QBoxLayout::LeftToRight;
    if (engagementLayout_->direction() != direction)
        engagementLayout_->setDirection(direction);
    const int spacing = stacked ? 4 : inlineEngagementGap();
    if (engagementLayout_->spacing() != spacing)
        engagementLayout_->setSpacing(spacing);
    if (threadSummary)
        threadSummary->setReplyChipFirst(stacked);
}

void PostWidget::updateEngagementRow()
{
    if (!engagementRow_) {
        return;
    }

    const bool hasThread = threadSummary != nullptr;
    const bool hasReactions = reactions != nullptr;
    engagementRow_->setVisible(hasThread || hasReactions);
    // Thread summaries and reaction chips share the same engagement row.
    // Keep a 6px gap above either affordance, including thread-only posts.
    engagementLayout_->setContentsMargins(
        0, (hasThread || hasReactions) ? 6 : 0, 0, 0);

    updateEngagementRowMetrics();
    engagementLayout_->invalidate();
    ui->verticalLayout->invalidate();
    updateGeometry();
}

void PostWidget::createReactionList()
{
    if (!presentationActive()) return;
    if (post.isDeleted || post.reactions.empty()) {
        return;
    }

    reactions = std::make_unique<PostReactionList>(storage(), emojiRegistry(), this);
    if (!chatFont_.family().isEmpty()) {
        reactions->setFont(chatFont_);
    }

    auto* profiles = session() ? &UserProfileService::instance(*session()) : nullptr;
    for (const auto& [emojiName, users] : post.reactions) {
        const auto presentation = emojiRegistry().resolveByName(emojiName);
        if (!presentation) {
            // Keep the exact wire identity visible while CustomEmojiService
            // resolves only its presentation. resolveByName() above schedules
            // that lazy lookup for valid custom names.
            reactions->addReaction(
                emojiName,
                QStringLiteral(":") + emojiName + QLatin1Char(':'),
                users, profiles);
            continue;
        }

        reactions->addReaction(
            emojiName, presentation->unicodeString, users, profiles);
    }

    connectReactionActions();
    ensureEngagementRow();
    // ThreadSummaryWidget, when present, is always the first item. A reaction
    // rebuild only appends/replaces the second item.
    engagementLayout_->addWidget(reactions.get(), 0, Qt::AlignVCenter);
    updateEngagementRow();
}

void PostWidget::updateReactions()
{
    if (!presentationActive()) return;
	if (reactions) {
        if (engagementLayout_) {
            engagementLayout_->removeWidget(reactions.get());
        }
		reactions.reset();
	}

	createReactionList();
    updateEngagementRow();

    // PostReactionList computes its own metrics while chips are added, before it
    // is connected to this widget and before it joins the parent layout. Commit
    // the parent layout only after the row has actually been inserted/removed,
    // then notify LongListWidget on the next event-loop turn using the settled
    // PostWidget sizeHint. This applies equally to Unicode and custom/GIF emoji.
    ui->verticalLayout->invalidate();
    ui->verticalLayout->activate();
    updateGeometry();

    QPointer<PostWidget> guard(this);
    QTimer::singleShot(0, this, [guard] {
        if (!guard || !guard->presentationActive()) {
            return;
        }
        guard->ui->verticalLayout->invalidate();
        guard->ui->verticalLayout->activate();
        guard->updateGeometry();

        // PostWidget owns presentation/size hints, not its top-level rect.
        // LongListWidget is the single owner of physical row geometry and will
        // commit the settled sizeHint atomically when this signal is delivered.
        emit guard->dimensionsChanged();
    });
}

void PostWidget::connectReactionActions()
{
	if (!reactions) {
		return;
	}

	connect(reactions.get(), &PostReactionList::reactionClicked,
	        this, [this](const QString& emojiName) {
            if (session()) {
                session()->reactToPost(post, emojiName, Backend::ReactionAction::Toggle);
            }
	});
    connect(reactions.get(), &PostReactionList::dimensionsChanged,
            this, &PostWidget::dimensionsChanged);
}

void PostWidget::addThreadButton()
{
    if (!presentationActive()) return;
    if (parentChatArea && parentChatArea->inlineThreads()) update();
    // The floating toolbar is the action entry point even before the first
    // reply. The persistent summary represents existing thread state only.
    if (!parentChatArea || parentChatArea->isThread
        || !post.root_id.isEmpty()
        || post.isDeleted || post.reply_count <= 0) {
        if (threadSummary) {
            if (engagementLayout_) {
                engagementLayout_->removeWidget(threadSummary);
            }
            threadSummary->retirePresentation();
            threadSummary->deleteLater();
            threadSummary = nullptr;
            updateEngagementRow();
            emit dimensionsChanged();
        }
        return;
    }

    if (!threadSummary) {
        threadSummary = new ThreadSummaryWidget(
            session(), parentChatArea->getChannel(), post, this, _account.data());
        const auto updateEmphasis = [this, summary = threadSummary] {
            if (!presentationActive()) return;
            // The unread projection is available even when the bell is hidden.
            const auto* entry = _account->following().findEntry(post.channel_id, post.id);
            summary->setUnreadEmphasis(entry && !entry->synthetic
                && (entry->unreadReplies > 0 || entry->unreadMentions > 0));
        };
        if (_account) {
            connect(&_account->following(), &FollowingModel::changed, threadSummary,
                    [this, updateEmphasis](const QString& id) {
                if (presentationActive() && (id.isEmpty() || id == post.channel_id)) updateEmphasis();
            });
        }
        updateEmphasis();
        connect(threadSummary, &ThreadSummaryWidget::subscriptionVisible, this, [this] {
            const auto team = postThreadFollowTeam();
            if (!team.isEmpty())
                ThreadFollowService::instance(*session()).queryFollowing(team, post.id, {});
        });
        if (!chatFont_.family().isEmpty()) {
            threadSummary->setFont(chatFont_);
        }
        connect(threadSummary, &ThreadSummaryWidget::middleClicked,
                this, &PostWidget::handleThreadMiddleClick);
        connect(threadSummary, &ThreadSummaryWidget::clicked,
                this, &PostWidget::openThreadWindow);

        ensureEngagementRow();

        // Thread state is deliberately first; reactions follow after one
        // font-scaled gap. Rebuild the two-item order explicitly because either
        // side may have appeared first due to live updates.
        if (reactions) {
            engagementLayout_->removeWidget(reactions.get());
        }
        engagementLayout_->addWidget(threadSummary, 0, Qt::AlignVCenter);
        if (reactions) {
            engagementLayout_->addWidget(reactions.get(), 0, Qt::AlignVCenter);
        }
        updateEngagementRow();
        emit dimensionsChanged();
        return;
    }

    threadSummary->refresh();
    updateEngagementRow();
}

bool PostWidget::containsDefaultClick(const QPoint& position) const
{
    return bubbleTheme_ ? ui->postBody->geometry().contains(position)
                        : rect().contains(position) && position.y() >= presentationHeaderHeight();
}

bool PostWidget::handleAuthorClick(const QWidget* receiver)
{
    if (receiver != ui->authorName || !parentChatArea || collection_ != Collection::None
        || presentationMode_ != PresentationMode::Interactive)
        return false;

    // Keep a selected name available for copying and never activate the row.
    if (!presentationActive() || post.isDeleted || wholeMessageSelectionMode_
        || ui->authorName->hasSelectedText() || !boundAuthor_ || boundAuthor_->username.isEmpty())
        return true;

    auto* editor = parentChatArea->composer();
    if (!editor || !editor->isVisible() || !editor->isEnabled() || editor->isReadOnly())
        return true;

    auto cursor = editor->textCursor();
    const auto* document = cursor.document();
    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();
    QString mention = QLatin1Char('@') + boundAuthor_->username;
    if (start > 0 && document->characterAt(start - 1) == QLatin1Char('@'))
        mention.remove(0, 1);
    else if (start > 0 && !document->characterAt(start - 1).isSpace())
        mention.prepend(QLatin1Char(' '));
    const bool reuseSpace = document->characterAt(end) == QLatin1Char(' ');
    if (end == document->characterCount() - 1 || !document->characterAt(end).isSpace())
        mention.append(QLatin1Char(' '));
    cursor.beginEditBlock();
    cursor.insertText(mention);
    cursor.endEditBlock();
    if (reuseSpace) cursor.movePosition(QTextCursor::NextCharacter);
    editor->setTextCursor(cursor);
    editor->focusForTyping();
    return true;
}

void PostWidget::activateDefault()
{
    if (post.id.isEmpty() || post.isDeleted || wholeMessageSelectionMode_
        || presentationMode_ == PresentationMode::Pending) {
        return;
    }
    if (!parentChatArea) {
        emit defaultActivated();
        return;
    }
    if (!parentChatArea->isThread && presentationMode_ == PresentationMode::Interactive
        && ThreadNavigation::messageClick())
        openThreadWindow();
}

QWidget* PostWidget::headerHintAnchor(const QList<QTextBrowser*>& browsers) const
{
    if (ui->authorName->isVisible() && !ui->authorName->visibleRegion().isEmpty())
        return ui->authorName;
    for (auto* browser : browsers) {
        if (!messageContent->isAncestorOf(browser)) continue;
        auto* view = browser->viewport();
        if (view->isVisible() && !view->visibleRegion().isEmpty())
            return view;
    }
    return menuHintAnchor();
}

QWidget* PostWidget::menuHintAnchor() const
{
    if (post.id.isEmpty() || post.isDeleted || !presentationActive() || wholeMessageSelectionMode_
        || (collection_ == Collection::None && (!parentChatArea || presentationMode_ != PresentationMode::Interactive)))
        return nullptr;
    return ui->postBody;
}

QWidget* PostWidget::threadHintAnchor() const
{
    if (!parentChatArea || !menuHintAnchor() || parentChatArea->isThread) return nullptr;

    if (inlineThreadButton_ && inlineThreadButton_->isEnabled() && inlineThreadButton_->isVisible()
        && !inlineThreadButton_->visibleRegion().isEmpty()) return inlineThreadButton_;

    // The keyboard shortcut can target the body even when mouse clicks
    // on messages are disabled.
    if (threadSummary) {
        auto* chip = threadSummary->openThreadControl();
        if (chip->isVisible() && !chip->visibleRegion().isEmpty()) return chip;
    }
    return ui->postBody;
}

void PostWidget::handleThreadMiddleClick()
{
    if (ThreadNavigation::middleClick()) openThreadInNewTab();
}

void PostWidget::openThreadInNewTab()
{
    if (!_account || !threadHintAnchor()) return;
    _account->navigation().openThreadInTab(parentChatArea->getChannel().id,
        post.root_id.isEmpty() ? post.id : post.root_id);
}

void PostWidget::openThreadWindow()
{
    if (!parentChatArea || parentChatArea->isThread || post.id.isEmpty()
        || post.isDeleted || !presentationActive()
        || presentationMode_ != PresentationMode::Interactive) {
        return;
    }

    emit parentChatArea->threadToggleRequested(
        post.root_id.isEmpty() ? post.id : post.root_id);
}

void PostWidget::markAsDeleted()
{
	post.isDeleted = true;
    setThreadFollowed(false);
    refreshInlineThreadButton();
    updateEditedIndicator();
    updatePriorityIndicator();
    updateReceiptIndicator();
    refreshForwardedInfo();
    // A deleted post no longer admits local ephemeral invite actions. An
    // in-flight permission reply must not recreate a button for its tombstone.
    ephemeralMentionId_.clear();
    ephemeralInviteCandidates_.clear();
    if (ephemeralMentionRow_) {
        ephemeralMentionRow_->hide();
    }
    animateHoverActions(false);
    setAuthorRunContinuation(false);
    if (threadSummary) {
        if (engagementLayout_) {
            engagementLayout_->removeWidget(threadSummary);
        }
        threadSummary->retirePresentation();
        threadSummary->deleteLater();
        threadSummary = nullptr;
    }
    if (reactions && engagementLayout_) {
        engagementLayout_->removeWidget(reactions.get());
    }
    updateEngagementRow();
	quotedReplyPreview.reset();
	permalinkPreviews.clear();
	attachments.reset();
	reactions.reset();
    updateEngagementRow();
    ktalkMeeting_.reset();
	if (poll) {
		ui->verticalLayout->removeWidget(poll.get());
		poll.reset();
		messageContent->setMessage(QStringLiteral("(Poll deleted)"));
	} else {
		messageContent->setMessage(QStringLiteral("(Message deleted)"));
	}
	emit dimensionsChanged();
}

QString PostWidget::getSelectedText()
{
	return messageContent->selectedText();
}

QString PostWidget::getMessageTimeString(uint64_t timestamp) const
{
    return PostTimestampPresentation::fullTimestamp(
        static_cast<qint64>(timestamp), QLocale::system());
}

QString PostWidget::formatForClipboardSelection(FormatType formatType) const
{
	const QString visibleMessage = displayMessage(post, post.message);
	if (formatType == messageOnly) {
		return visibleMessage;
	}

	QString ret(post.getDisplayAuthorName() + "\t[" +
                getMessageTimeString(post.create_at) + "]\n");
	ret += " " + visibleMessage + "\n\n";
	return ret;
}

void PostWidget::clearMessageText()
{
	messageContent->clear();
}

} /* namespace Mattermost */
