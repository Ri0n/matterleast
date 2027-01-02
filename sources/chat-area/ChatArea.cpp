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

#include "backend/ConversationAliasService.h"
#include "channel-tree/FollowingPresentation.h"
#include "ChatArea.h"
#include "ui/HeaderMetrics.h"
#include "ui/ContextMenus.h"
#include "InlineThreadExcerpt.h"
#include "ui/ApplicationAppearance.h"
#include "ui/FocusColor.h"
#include "QuotedReplyController.h"
#include <QToolButton>
#include <QPushButton>
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "BookmarkBar.h"
#include "backend/ActiveDirectory.h"

#include <memory>

#include <QAction>
#include "navigation/VimOptions.h"
#include <QApplication>
#include <QClipboard>
#include <QIcon>
#include <QMenu>
#include <QLocale>
#include <QMargins>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QKeyEvent>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTimer>

#include "AbstractPostSource.h"
#include "ChatLogWidget.h"
#ifdef MATTERLEAST_ENABLE_AI
#include "ai/AgentThreadChatDialog.h"
#include "ai/AiThreadMcpServer.h"
#endif
#include "Settings.h"
#include "options/MLOptions.h"
#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/PostCreateService.h"
#include "backend/ReadReceiptService.h"
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "channel-tree-dialogs/ViewChannelMembersListDialog.h"
#include "log.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ConversationReference.h"
#include "post-collection/PostCollectionView.h"
#include "ui/ConversationActionsMenu.h"
#include "plugins/PluginManager.h"
#include "plugins/PluginManagerDesktop.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"
#include "ui_ChatArea.h"

namespace Mattermost {

namespace {

constexpr int HeaderActionIconExtent = 16;

QString conversationTeamName(const BackendChannel& channel, const QString& teamContextId)
{
    if (channel.team) {
        return channel.team->name;
    }
    if (const BackendTeam* team = channel.storage.getTeamById(teamContextId)) {
        return team->name;
    }
    return {};
}

} // namespace

Account* ChatArea::account() const
{
    return &account_;
}

AppNavigationService& ChatArea::navigation() const
{
    return account_.navigation();
}

EmojiRegistry& ChatArea::emojiRegistry() const
{
    return account_.emojiRegistry();
}

QWidget* ChatArea::composerPanel() const
{
    return ui->composerPanel;
}

QRect ChatArea::composerFocusBounds() const
{
    // The panel is a direct child. Its layout uses panel-local coordinates.
    return ui->composerPanel->geometry();
}

ChatArea::ChatArea(Account* account, BackendChannel& channel, QString teamContextId, bool initialize)
    : QWidget(nullptr)
    , parentArea(nullptr)
    , sidebarTeamId(std::move(teamContextId))
    , account_(*account)
    , ui(new Ui::ChatArea)
    , channel(channel)
    , isThread(false)
    , initialized(false)
{
    setAcceptDrops(true);
    ui->setupUi(this);
    {
        const QMargins outerMargins = ui->verticalLayout->contentsMargins();
        defaultOuterLeftMargin = outerMargins.left();
        defaultOuterRightMargin = outerMargins.right();
    }
    // Keep the timeline flush with the sidebar.
    setSplitterEdgeGutters(true, false);
    ui->listWidget->configure(account_, *this);
    bookmarks_ = new BookmarkBar(account_, *ui->statusLabel, this);
    ui->verticalLayout->insertWidget(1, bookmarks_);
    setupHeaderUi();
    setupComposerUi();
    displayMode = account_.threadMode(channel.id);
    connect(&account_, &Account::threadModeChanged, this, [this](const QString& id) {
        if (!id.isEmpty() && id != this->channel.id) return;
        const auto mode = account_.threadMode(this->channel.id);
        if (mode == displayMode) return;
        displayMode = mode;
        account_.posts().setChannelUpdatesRequested(*this, this->channel, session() && isVisible(), historyMode());
        replyInline({});
        if (!postSource) return;
        auto* list = ui->listWidget;
        const bool active = list->source() == postSource;
        QString anchor;
        if (active && !list->isAtEnd()) {
            const int row = list->visibleRange().first;
            if (row >= 0 && row < postSource->itemCount()) {
                if (const auto* post = postSource->postAt(row))
                    anchor = !inlineThreads() && !post->root_id.isEmpty() ? post->root_id : post->id;
            }
        }
        if (active) list->setSource(nullptr);
        delete postSource;
        postSource = nullptr;
        if (active) {
            setupPostSource(nullptr);
            if (!anchor.isEmpty() && !ensurePostVisible(anchor)) {
                account_.posts().loadChannelAround(this->channel, anchor,
                    [this, source = QPointer<AbstractPostSource>(postSource), anchor,
                     generation = viewportNavigationGeneration](const PostRepository::Context& context) {
                        if (source && generation == viewportNavigationGeneration && context.success && source == postSource
                            && ensurePinnedPostVisible(anchor, context.postIds,
                                                       context.reachedOldest, context.reachedNewest))
                            ensurePostVisible(anchor);
                    }, true, 0, this->channel.postIdToPost.contains(anchor), historyMode());
            }
        }
    });
    connect(ui->outgoingPostCreator, &OutgoingPostCreator::inlineReplySent, this,
            [this](const QString& root) { if (ui->outgoingPostCreator->inlineReplyRoot() == root) replyInline({}); });
    connect(ui->outgoingPostCreator, &OutgoingPostCreator::scheduledEditChanged, this, [this] {
        const auto time = ui->outgoingPostCreator->scheduledEditTime();
        ui->scheduledEditTime->setText(time.isValid()
            ? QLocale().toString(time, QLocale::ShortFormat) : QString());
        ui->scheduledEditTime->setVisible(time.isValid());
    });
    connect(ui->scheduledIndicator, &QPushButton::clicked, this, [this] {
        if (auto* transport = session(); transport && transport->postCreator().scheduledPostsAvailable())
            PostCollectionView::showScheduled(account_, this, this->channel.id, root_id);
    });
    setupTypingOverlay();

    ui->outgoingPostCreator->init(account_, channel, *ui->listWidget,
                                  ui->footerLayout, *ui->composerStatusLabel,
                                  *ui->attachButton, *ui->addEmojiButton,
                                  *ui->sendButton);
    ui->outgoingPostCreator->restorePersistentDraft();

    ui->titleLabel->setTextFormat(Qt::PlainText);
    refreshHeaderTitle();
    ui->statusLabel->setPresenceRoutingEnabled(false);
    ui->statusLabel->setText(channel.getChannelDescription());

    ui->userAvatar->hide();
    if (channel.type == BackendChannel::directChannel) {
        // The peer can arrive after the first layout.
        auto policy = ui->userAvatar->sizePolicy();
        policy.setRetainSizeWhenHidden(true);
        ui->userAvatar->setSizePolicy(policy);
        bindDirectPeer();
    }
    connect(&account_, &Account::sessionChanged, this, &ChatArea::bindSession);
    bindSession(account_.backend());

    if (initialize) {
        init();
    }
}

ChatArea::ChatArea(Account* account, BackendChannel& channel, QString rootId, ChatArea* parentArea,
                   QString teamContextId)
    : QWidget(nullptr)
    , parentArea(parentArea)
    , sidebarTeamId(parentArea && &parentArea->getChannel() == &channel
          && !parentArea->teamContextId().isEmpty()
          ? parentArea->teamContextId() : std::move(teamContextId))
    , parentPostId(rootId)
    , account_(*account)
    , ui(new Ui::ChatArea)
    , channel(channel)
    , isThread(true)
    , initialized(false)
    , root_id(std::move(rootId))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAcceptDrops(true);
    ui->setupUi(this);
    {
        const QMargins outerMargins = ui->verticalLayout->contentsMargins();
        defaultOuterLeftMargin = outerMargins.left();
        defaultOuterRightMargin = outerMargins.right();
    }
    ui->listWidget->configure(account_, *this);
    setupHeaderUi();
    setupComposerUi();
    connect(ui->outgoingPostCreator, &OutgoingPostCreator::scheduledEditChanged, this, [this] {
        const auto time = ui->outgoingPostCreator->scheduledEditTime();
        ui->scheduledEditTime->setText(time.isValid()
            ? QLocale().toString(time, QLocale::ShortFormat) : QString());
        ui->scheduledEditTime->setVisible(time.isValid());
    });
    connect(ui->scheduledIndicator, &QPushButton::clicked, this, [this] {
        if (auto* transport = session(); transport && transport->postCreator().scheduledPostsAvailable())
            PostCollectionView::showScheduled(account_, this, this->channel.id, root_id);
    });
    setupTypingOverlay();

    ui->outgoingPostCreator->init(account_, channel, *ui->listWidget,
                                  ui->footerLayout, *ui->composerStatusLabel,
                                  *ui->attachButton, *ui->addEmojiButton,
                                  *ui->sendButton);
    ui->outgoingPostCreator->setRootId(root_id);
    ui->outgoingPostCreator->restorePersistentDraft();

    // Match the web client: a thread keeps the parent chat name in its header,
    // but the name links back to the root message that anchors this thread in
    // the parent timeline.
    ui->titleLabel->setTextFormat(Qt::RichText);
    ui->titleLabel->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
    refreshHeaderAppearance();
    ui->titleLabel->installEventFilter(this);
    connect(ui->titleLabel, &QLabel::linkHovered, this, [this](const QString& href) {
        refreshHeaderTitle(!href.isEmpty(), false);
    });
    connect(ui->titleLabel, &QLabel::linkActivated, this,
            [this](const QString&) {
        navigation().openThreadRootInChannel(this->channel.id, this->root_id, false);
    });

    // The parent channel topic/header is useful on the channel itself, but
    // repeating it in every thread wastes vertical space and is not thread state.
    ui->statusLabel->hide();
    ui->userAvatar->hide();

    init();

    // Thread follow state is a per-user Mattermost resource. DM/GM threads do
    // not intrinsically belong to a team, but Mattermost's thread endpoint is
    // team-scoped; use the active team context for those conversations, matching
    // the service's direct-thread query semantics and the official client.
    const QString teamId = ThreadFollowModel::teamFor(account_, channel, root_id, this->teamContextId());

    if (!root_id.isEmpty() && !teamId.isEmpty()) {
        threadFollowButton = new ThemeIconButton(ui->headerPanel);
        threadFollowButton->setProperty(ThemeIconToolbarProperty, true);
        threadFollowButton->setObjectName(QStringLiteral("threadFollowButton"));
        sizeInterfaceAction(threadFollowButton, HeaderActionIconExtent, {24, 24});
        threadFollowButton->setProperty(ThemeIconResourceProperty,
                                        QStringLiteral(":/icons/bell"));
        threadFollowButton->setEnabled(false);
        threadFollowButton->setToolTip(tr("Follow thread"));
        threadFollowButton->setAccessibleName(tr("Follow thread"));
        const int actionsIndex = chatActionsButton
            ? ui->propertieslLayout->indexOf(chatActionsButton) : -1;
        if (actionsIndex >= 0) {
            ui->propertieslLayout->insertWidget(actionsIndex, threadFollowButton,
                                                0, Qt::AlignVCenter);
        } else {
            ui->propertieslLayout->addWidget(threadFollowButton,
                                             0, Qt::AlignVCenter);
        }
        refreshHeaderActionIcons();

        connect(threadFollowButton, &QPushButton::clicked, &_threadFollow, &ThreadFollowModel::toggle);
        connect(&_threadFollow, &ThreadFollowModel::changed, this, &ChatArea::refreshThreadFollowButton);
    }

    connect(&account_, &Account::sessionChanged, this, &ChatArea::bindSession);
    bindSession(account_.backend());

    // Embedded and detached threads both refer to the canonical channel.
    // Membership loss destroys that channel immediately after onLeave.
    // WA_DeleteOnClose alone would leave the thread with a dangling reference.
    connect(&channel, &BackendChannel::onLeave, this, [this] { delete this; });
}

bool ChatArea::cancelMessageSelection()
{
    if (!ui->listWidget->isMessageSelectionMode())
        return false;
    ui->listWidget->cancelMessageSelection();
    return true;
}

bool ChatArea::eventFilter(QObject* watched, QEvent* event)
{
    if (ui && watched == ui->headerPanel && event && !topicPlacementPending
        && (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize
            || event->type() == QEvent::Show)) {
        topicPlacementPending = true;
        QTimer::singleShot(0, this, &ChatArea::updateTopicPlacement);
    }
    if (ui && event && (watched == ui->listWidget || watched == pinnedPostsView)) {
        // The divider belongs to the parent, one pixel outside the moving child.
        // Qt's exposed child region alone can leave the previous line behind.
        if (event->type() == QEvent::Move) {
            const auto* move = static_cast<QMoveEvent*>(event);
            const int from = move->oldPos().y();
            const int to = move->pos().y();
            if (from != to)
                update(0, qMin(from, to) - 1, width(), qAbs(to - from) + 1);
        } else if (event->type() == QEvent::Show) {
            update(0, 0, width(), static_cast<QWidget*>(watched)->y());
        }
    }
    if (ui && watched == ui->listWidget && event) {
        if (event->type() == QEvent::Show) {
            // The editor itself stays hidden while the channel is read-only.
            ui->outgoingPostCreator->checkPostingPermission();
        } else if (event->type() == QEvent::FocusOut) {
            focusComposerOnReturnRelease_ = false;
        } else if (event->type() == QEvent::KeyPress
                   || event->type() == QEvent::KeyRelease) {
            auto* key = static_cast<QKeyEvent*>(event);
            const bool plainReturn = (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
                && !(key->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier
                                         | Qt::AltModifier | Qt::MetaModifier));
            if (plainReturn && ui->listWidget->hasFocus()
                && !ui->listWidget->isMessageSelectionMode()) {
                // Move focus on release, not press. A held Return must never
                // auto-repeat into the editor and send an existing draft.
                if (!key->isAutoRepeat()) {
                    if (event->type() == QEvent::KeyPress) {
                        focusComposerOnReturnRelease_ = true;
                    } else if (focusComposerOnReturnRelease_) {
                        focusComposerOnReturnRelease_ = false;
                        focusComposer();
                    }
                }
                key->accept();
                return true;
            }
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
                focusComposerOnReturnRelease_ = false;
        }
    }
    if (ui && ui->listWidget && event
        && watched == ui->listWidget->viewport()) {
        if (event->type() == QEvent::Resize) {
            positionTypingOverlay();
        } else if (event->type() == QEvent::Show) {
            updateTypingOverlay();
        } else if (event->type() == QEvent::Hide) {
            setTypingOverlayVisible(false, true);
        }
    }
    if (isThread && ui && watched == ui->titleLabel && event) {
        const auto type = event->type();
        if (type == QEvent::Leave) refreshHeaderTitle(false, false);
        if (type == QEvent::MouseButtonPress
            || type == QEvent::MouseButtonRelease
            || type == QEvent::MouseButtonDblClick) {
            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            if (mouseEvent->button() == Qt::MiddleButton) {
                // The thread title is one semantic link: the parent chat name
                // points to this thread's root post in the channel timeline.
                // Consume the complete middle-click gesture so QLabel's rich
                // text interaction cannot partially handle it as a left-link
                // activation or leave selection/focus state behind.
                if (type == QEvent::MouseButtonRelease && !root_id.isEmpty()) {
                    navigation().openThreadRootInChannel(channel.id, root_id, true);
                }
                event->accept();
                return true;
            }
        }
    }

    return QWidget::eventFilter(watched, event);
}

ChatArea::~ChatArea()
{
    // The Ui wrapper and derived members die before QWidget deletes its
    // children. Stop child-to-page callbacks and viewport events explicitly,
    // while both endpoints are still alive.
    auto* list = ui->listWidget;
    disconnect(list, nullptr, this, nullptr);
    disconnect(list->verticalScrollBar(), nullptr, this, nullptr);
    ui->headerPanel->removeEventFilter(this);
    list->removeEventFilter(this);
    list->viewport()->removeEventFilter(this);
    if (postSource)
        disconnect(postSource->authoritativeSource(), nullptr, this, nullptr);
    setTypingOverlayVisible(false, true);
    // Release live data demand before deleting ui/viewport children.
    setSessionViewVisible(session(), false);
    delete sessionConnections_;
    sessionConnections_ = nullptr;
    deinit();
    retireThreadSource();
    if (isThread && parentArea) {
        parentArea->threadsAreas.remove(this);
    }
    delete ui;
    ui = nullptr;
}

void ChatArea::retireThreadSource()
{
    destroyThreadFind();
    if (!isThread || !postSource)
        return;
    // Invalidate queued positioning and disconnect the old presentation
    // before detaching its list. A closed dock must not issue more range
    // requests during hide/layout or while waiting for DeferredDelete.
    ++viewportNavigationGeneration;
    auto* source = postSource;
    disconnect(source, nullptr, this, nullptr);
    disconnect(source->authoritativeSource(), nullptr, this, nullptr);
    setSessionViewVisible(session(), false);
    ui->listWidget->setSource(nullptr);
    postSource = nullptr;
    account_.retainThreadPostSource(channel, *source);
}

void ChatArea::updateHeaderTitleFont()
{
    // Start from the interface font on each preview, including rollback.
    QFont title = font();
    title.setBold(true);
    if (title.pointSizeF() > 0)
        title.setPointSizeF(title.pointSizeF() + 2.0);
    else if (title.pixelSize() > 0)
        title.setPixelSize(title.pixelSize() + 3);
    ui->titleLabel->setFont(title);
    if (isThread) {
        auto small = title;
        if (small.pointSizeF() > 0) small.setPointSizeF(small.pointSizeF() * 0.9);
        else small.setPixelSize(qRound(small.pixelSize() * 0.9));
        small.setBold(false);
        threadIn->setFont(small);
        threadIn->setForegroundRole(QPalette::PlaceholderText);
        threadAlias->setFont(title);
        refreshThreadTitleIcon();
    }
}

void ChatArea::refreshThreadTitleIcon()
{
    const int extent = ui->titleLabel->fontMetrics().height();
        threadTitleIcon->setPixmap(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/message-balloon"),
            headerPalette().color(QPalette::WindowText)).pixmap(extent, extent));
}

void ChatArea::paintEvent(QPaintEvent* event)
{
    QWidget::paintEvent(event);
    const int contentTop = pinnedPostsView && !pinnedPostsView->isHidden()
        ? pinnedPostsView->y() : ui->listWidget->y();
    QPainter painter(this);
    const auto chat = ui->listWidget->chatBackgroundColor();
    const auto& divider = selectionColors().chatDivider;
    const QColor rule = divider.isValid() ? divider : palette().color(QPalette::Mid);
    // Keep the layout spacing used by Vim focus borders, but extend the
    // composer surface through the gap below the timeline.
    if (!ui->composerPanel->isHidden()) {
        const int top = ui->listWidget->geometry().bottom() + 1;
        const int gap = ui->composerPanel->y() - top;
        if (gap > 0) {
            const auto composer = ui->composerPanel->palette().brush(QPalette::Window);
            painter.fillRect(0, top, width(), gap, composer);
            if (composer.color() == chat)
                painter.fillRect(0, top, width(), 1, rule);
        }
    }
    if (contentTop <= 0 || event->rect().top() >= contentTop)
        return;

    const auto header = headerPalette().brush(QPalette::Window);
    painter.fillRect(0, 0, width(), contentTop, header);
    if (header.color() == chat)
        painter.fillRect(0, contentTop - 1, width(), 1, rule);
}

void ChatArea::setupHeaderUi()
{
    setButtonZone(this, ButtonZone::Chat);
    setButtonZone(ui->headerPanel, ButtonZone::Header);
    followApplicationAppearance(this, [this] { refreshThreadColors(); update(); });
    defaultHeaderMargins = ui->headerLayout->contentsMargins();
    if (isThread) {
        connect(&channel, &BackendChannel::onPostEdited, this, [this](const BackendPost& post) {
            if (post.id == root_id) updateThreadWindowTitle();
        });
        connect(&channel, &BackendChannel::onPostDeleted, this, [this](const QString& id) {
            if (id != root_id) return;
            // Local deletion emits before the backend marks the post deleted.
            const auto* root = channel.postIdToPost.value(id);
            if (root && !root->isDeleted)
                QTimer::singleShot(0, this, &ChatArea::updateThreadWindowTitle);
            else
                updateThreadWindowTitle();
        });
        threadTitleIcon = new QLabel(ui->headerPanel);
        threadTitleIcon->setObjectName(QStringLiteral("threadTitleIcon"));
        threadAlias = new AliasLabel(ui->headerPanel);
        threadAlias->setObjectName(QStringLiteral("threadAlias"));
        threadAlias->setTextFormat(Qt::PlainText);
        threadIn = new QLabel(QStringLiteral(" %1 ").arg(tr("in")), ui->headerPanel);
        threadIn->setObjectName(QStringLiteral("threadIn"));
        ui->titlelLayout->insertWidget(0, threadTitleIcon, 0, Qt::AlignVCenter);
        ui->titlelLayout->insertWidget(1, threadAlias, 0, Qt::AlignBaseline);
        ui->titlelLayout->insertWidget(2, threadIn, 0, Qt::AlignBaseline);
        ui->titlelLayout->setAlignment(ui->titleLabel, Qt::AlignBaseline);
    }
    if (!isThread && channel.type != BackendChannel::directChannel) {
        topicSeparator = new QLabel(QStringLiteral("·"), ui->headerPanel);
        topicSeparator->setAlignment(Qt::AlignCenter);
        topicSeparator->setObjectName(QStringLiteral("topicSeparator"));
        topicSeparator->hide();
        ui->titlelLayout->insertWidget(1, topicSeparator, 0, Qt::AlignVCenter);
        ui->horizontalSpacer->changeSize(0, 20, QSizePolicy::Expanding, QSizePolicy::Minimum);
        ui->headerPanel->installEventFilter(this);
    }
    const auto refreshAlias = [this] { refreshHeaderTitle(false, false); };
    Aliases::observe(this, isThread ? Aliases::thread : Aliases::header, refreshAlias);
    connect(&account_.aliases(), &ConversationAliasService::changed, this,
            [this, refreshAlias](const QString& id, const QString& root) {
        if (channel.id == id && (root.isEmpty() || root_id == root)) refreshAlias();
    });
    ui->headerPanel->setPalette(documentHeaderPalette(palette()));
    if (bookmarks_) bookmarks_->setPalette(headerPalette());
    // Topics and post bodies share the same team-scoped ~channel routing.
    ui->statusLabel->setLinkTeamName(conversationTeamName(channel, teamContextId()));

    for (auto* button : {ui->usersButton, ui->pinnedPostsButton}) {
        button->hide();
        sizeInterfaceAction(button, HeaderActionIconExtent);
        button->setCursor(Qt::PointingHandCursor);
    }

    // The Calls module is optional. Reserve no header space for unavailable
    // capabilities, and never offer a call button in threads or channels yet.
    if (!isThread && (channel.type == BackendChannel::directChannel
                      || channel.type == BackendChannel::groupChannel)
        && PluginManager::instance()) {
        auto& calls = *PluginManager::instance();
        chatCallButton = new ThemeToolButton(ui->headerPanel);
        chatCallButton->setObjectName(QStringLiteral("chatCallButton"));
        chatCallButton->setAutoRaise(true);
        chatCallButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        sizeInterfaceAction(chatCallButton, HeaderActionIconExtent);
        chatCallButton->setCursor(Qt::PointingHandCursor);
        ui->propertieslLayout->addWidget(chatCallButton, 0, Qt::AlignVCenter);
        connect(chatCallButton, &QToolButton::clicked, this, [this, &calls] {
            if (!calls.callsAvailable()) return;
            const auto state = calls.callsSnapshot();
            const QString accountId = account_.id();
            if (state.state == MatterLeast::PluginApi::CallsState::Idle && session()
                && session()->callsSupported()) {
                calls.startCall(accountId, channel.id);
            } else if (state.accountId == accountId && state.channelId == channel.id
                       && state.state != MatterLeast::PluginApi::CallsState::Leaving) {
                calls.leaveCall(accountId);
            }
        });
        connect(&calls, &PluginManager::callsAvailabilityChanged,
                this, [this] { refreshCallButton(); });
        connect(&calls, &PluginManager::callsSnapshotChanged,
                this, [this] { refreshCallButton(); });
        refreshCallButton();
    }

    chatActionsButton = new ThemeToolButton(ui->headerPanel);
    chatActionsButton->setObjectName(QStringLiteral("chatActionsButton"));
    chatActionsButton->setAutoRaise(true);
    chatActionsButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    sizeInterfaceAction(chatActionsButton, HeaderActionIconExtent);
    chatActionsButton->setCursor(Qt::PointingHandCursor);
    chatActionsButton->setPopupMode(QToolButton::InstantPopup);
    chatActionsButton->setMenu(chatActionsMenu);
    chatActionsButton->setToolTip(tr("Conversation actions"));
    chatActionsButton->setAccessibleName(tr("Conversation actions"));
    ui->propertieslLayout->addWidget(chatActionsButton, 0, Qt::AlignVCenter);

    // Preserve the existing quick right-click affordance on the title as well;
    // the visible header menu is now the discoverable home for the same action.
    ui->titleLabel->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->titleLabel, &QWidget::customContextMenuRequested,
            this, [this](const QPoint& pos) {
        QMenu menu(this);
        if (chatActionsMenu) {
            if (auto* alias = chatActionsMenu->findChild<QAction*>(QStringLiteral("conversationAlias")))
                menu.addAction(alias);
        }
        QAction* copyLinkAction = menu.addAction(
            IconUtils::menuIcon(QStringLiteral(":/icons/link")),
            isThread ? tr("Copy link to thread") : tr("Copy link to chat"));
        const QString link = session() ? ConversationReference::destinationWebUrl(
            *session(), channel, teamContextId(), root_id) : QString();
        copyLinkAction->setEnabled(!link.isEmpty());
        if (menu.exec(ui->titleLabel->mapToGlobal(pos)) == copyLinkAction
            && !link.isEmpty()) {
            QApplication::clipboard()->setText(link);
        }
    });

    refreshHeaderActionIcons();
    followInterfaceFont(this, [this](const QFont& font) {
        setFont(font);
        ui->statusLabel->setFont(font);
        updateHeaderTitleFont();
        updateHeaderActionHeight();
        updateHeaderHeight();
    });
}

void ChatArea::updateHeaderHeight()
{
    const auto font = ui->statusLabel->font();
    if (topicSeparator) {
        const auto title = ui->titleLabel->fontMetrics();
        const auto topic = ui->statusLabel->fontMetrics();
        // For vertically centered text the baseline is (ascent - descent) / 2
        // below center. Top padding moves that center by half its size.
        const int offset = title.ascent() - title.descent() - topic.ascent() + topic.descent();
        const int inset = 1;
        ui->statusLabel->setContentsMargins(inset, compactHeader ? qMax(0, offset) : 0,
                                           0, compactHeader ? qMax(0, -offset) : 3);
        const int gap = qMax(4, topic.height() / 2);
        topicSeparator->setContentsMargins(gap + inset, 0, gap, 0);
    }
    // Match the sidebar toolbar and filter rows, including the outer
    // layout's padding and the gap following each visible row.
    const int toolbar = headerToolbarHeight(font);
    const int full = conversationHeaderHeight(font);
    const int spacing = ui->verticalLayout->spacing();
    const int top = ui->verticalLayout->contentsMargins().top();
    const auto& margins = defaultHeaderMargins;
    ui->headerLayout->setContentsMargins(compactHeader
        ? QMargins(margins.left(), 0, margins.right(), 0) : margins);
    ui->headerPanel->setFixedHeight((compactHeader ? toolbar : full) - top - spacing);
    if (bookmarks_)
        bookmarks_->setFixedHeight(full - toolbar - spacing);
}

void ChatArea::updateTopicPlacement()
{
    topicPlacementPending = false;
    auto* topic = ui->statusLabel;
    auto* row = ui->titlelLayout;
    // Use natural widths independent of the current placement so resizing
    // across the fit threshold cannot oscillate or squeeze the title.
    const int available = row->contentsRect().width() - ui->titleLabel->sizeHint().width()
        - ui->propertieslLayout->sizeHint().width() - topicSeparator->sizeHint().width()
        - 3 * qMax(0, row->spacing());
    const int required = topic->previewWidth();
    const bool fits = !topic->isHidden() && required > 0 && required <= available;
    // Only the visible preview should respond to hover, not the blank
    // space between the text and the action buttons.
    topic->setMaximumWidth(fits ? required : QWIDGETSIZE_MAX);
    const bool wasInline = !topicSeparator->isHidden();
    if (fits != wasInline) {
        topicSeparator->setVisible(fits);
        if (fits) {
            ui->topicLayout->removeWidget(topic);
            row->insertWidget(2, topic, 1, Qt::AlignVCenter);
        } else {
            row->removeWidget(topic);
            ui->topicLayout->addWidget(topic);
        }
        topic->setInlineTitle(fits ? ui->titleLabel : nullptr);
    }

    const bool compact = fits || topic->isHidden();
    if (compactHeader != compact) {
        compactHeader = compact;
        updateHeaderHeight();
        ui->verticalLayout->activate();
    }
}

void ChatArea::updateHeaderActionHeight()
{
    // Counts arrive independently. Reserve their height without reserving width.
    if (chatActionsButton && !isThread)
        chatActionsButton->setMinimumHeight(qMax(ui->usersButton->sizeHint().height(),
                                                 ui->pinnedPostsButton->sizeHint().height()));
}

Backend* ChatArea::session() const
{
    return session_.data();
}

void ChatArea::rebuildHeaderActions()
{
    if (chatActionsMenu) {
        chatActionsMenu->close();
        chatActionsMenu->deleteLater();
    }
    chatActionsMenu = new QMenu(this);
    chatActionsMenu->setObjectName(QStringLiteral("chatActionsMenu"));
    // Use the same actions as the sidebar, with the view's team context.
    // Only this menu is rebuilt when its transport changes.
    if (session()) {
        ConversationActionsMenu::populate(*chatActionsMenu, account_,
            channel.id, teamContextId(), this, root_id);
        if (bookmarks_) bookmarks_->installMenu(chatActionsMenu);
    }

    if (isThread) {
        auto* findAction = chatActionsMenu->addAction(tr("Find in thread"));
        findAction->setObjectName(QStringLiteral("searchConversationAction"));
        IconUtils::setMenuActionIcon(*findAction, QStringLiteral(":/icons/search"));
        connect(findAction, &QAction::triggered, this, &ChatArea::openFind);
    }

#ifdef MATTERLEAST_ENABLE_AI
    if (isThread && session()) {
        chatActionsMenu->addSeparator();
        QAction* aiAction = chatActionsMenu->addAction(tr("Open AI chat…"));
        aiAction->setObjectName(QStringLiteral("openAgentThreadChatAction"));
        IconUtils::setMenuActionIcon(
            *aiAction, QStringLiteral(":/icons/message-balloon"));
        const auto refreshAiAction = [aiAction] {
            aiAction->setVisible(MLOptions::instance()->value<bool>(
                AI_AGENT_ENABLED, AI_AGENT_ENABLED_DEFAULT));
        };
        connect(chatActionsMenu, &QMenu::aboutToShow,
                aiAction, refreshAiAction);
        refreshAiAction();
        connect(aiAction, &QAction::triggered, this, [this] {
            if (!MLOptions::instance()->value<bool>(
                    AI_AGENT_ENABLED, AI_AGENT_ENABLED_DEFAULT)) return;
            auto* transport = session();
            if (!transport) return;
            auto& server = AiThreadMcpServer::instance(*transport, account_.posts());
            auto* dialog = new AgentThreadChatDialog(
                server, channel.id, root_id, window());
            connect(transport, &Backend::sessionEnding, dialog, &QDialog::close);
            dialog->show();
            dialog->raise();
            dialog->activateWindow();
        });
    }
#endif

    DesktopPlugins::installHeaderMenu(*chatActionsMenu, {
        {QStringLiteral("location"), isThread ? QStringLiteral("thread") : QStringLiteral("chat")},
        {QStringLiteral("accountId"), account_.id()},
        {QStringLiteral("conversationId"), channel.id},
        {QStringLiteral("teamId"), teamContextId()},
        {QStringLiteral("threadRootId"), root_id}
    });
    if (isThread) ContextMenus::install(*chatActionsMenu, ContextMenus::Thread);
    chatActionsButton->setMenu(chatActionsMenu);
    chatActionsButton->setEnabled(session());
    refreshHeaderActionIcons();
    emit headerActionsChanged();
}

void ChatArea::refreshThreadFollowButton()
{
    if (!threadFollowButton) return;
    const QString label = _threadFollow.following() ? tr("Unfollow thread") : tr("Follow thread");
    threadFollowButton->setToolTip(label);
    threadFollowButton->setAccessibleName(label);
    threadFollowButton->setEnabled(_threadFollow.canToggle());
    refreshHeaderActionIcons();
}

void ChatArea::bindSession(Backend* transport)
{
    if (session_ == transport && chatActionsMenu && (transport || !sessionConnections_)) return;
    setSessionViewVisible(session_.data(), false);
    delete sessionConnections_;
    sessionConnections_ = nullptr;
    session_ = transport;
    if (bookmarks_) bookmarks_->bind(transport, channel.id);
    if (!transport && channel.type == BackendChannel::directChannel)
        refreshHeaderTitle();
    refreshScheduledIndicator();

    // Member management is session-bound. Pinned presentation keeps the
    // account-owned channel and cached rows while its actions are rebound.
    if (channelMembersDialog)
        delete channelMembersDialog.data();
    rebuildHeaderActions();
    _threadFollow.clear();
    if (composerKTalkAction_) composerKTalkAction_->setVisible(false);
    ui->usersButton->setEnabled(transport);
    ui->pinnedPostsButton->setEnabled(true);
    if (!transport) {
        setTypingOverlayVisible(false, true);
        refreshCallButton();
        return;
    }

    sessionConnections_ = new QObject(this);
    auto* context = sessionConnections_;
    connect(transport, &Backend::sessionEnding, context, [this] { bindSession(nullptr); });
    connect(transport, &QObject::destroyed, context, [this] { bindSession(nullptr); });
    if (chatCallButton)
        connect(transport, &Backend::callsSupportChanged, context, [this] { refreshCallButton(); });
    bindComposerSession(*context);
    connect(transport, &Backend::scheduledSummaryChanged, context, [this] { refreshScheduledIndicator(); });
    connect(transport, &Backend::onRealtimeRecovered, context, [this] {
        if (auto* current = session(); current && isVisible())
            current->readReceipts().refreshDirect(channel.id);
    }, Qt::QueuedConnection);
    connect(transport, &Backend::scheduledPostsAvailabilityChanged, context, [this] { refreshScheduledIndicator(); });
    if (isVisible()) setSessionViewVisible(transport, true);
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (channel.type == BackendChannel::directChannel || channel.type == BackendChannel::groupChannel) {
        if (auto* directory = ActiveDirectory::forSession(transport)) {
            connect(directory, &ActiveDirectory::changed, context, [this] {
                if (isVisible()) refreshHeaderTitle();
            });
        }
    }
#endif
    if (channel.type == BackendChannel::directChannel) {
        auto& profiles = UserProfileService::instance(*transport);
        connect(&profiles, &UserProfileService::profileResolved, context,
                [this](const QString& id) {
            if (id != channel.name) return;
            if (isThread) refreshHeaderTitle();
            else bindDirectPeer();
        });
        if (!isThread) {
            connect(transport, &Backend::onRealtimeRecovered, context, [this] {
                if (auto* current = session(); current && isVisible() && directPeer_)
                    UserProfileService::instance(*current).ensureStatuses({directPeer_->id});
            });
            bindDirectPeer();
            if (!directPeer_)
                profiles.ensureUser(channel.name);
            else if (transport->loggedIn())
                profiles.ensureStatuses({directPeer_->id});
        }
    } else if (!isThread) {
        requestChannelMemberCount();
    }
    if (!isThread)
        transport->retrieveChannelPinnedPosts(channel);
    if (threadFollowButton)
        _threadFollow.bind(transport, ThreadFollowModel::teamFor(account_, channel, root_id, teamContextId()), root_id);
    refreshCallButton();
    updateTypingOverlay();
}

void ChatArea::setupPinnedPostsView()
{
    pinnedPostsView = new PostCollectionView(account_, PostCollectionView::Mode::Pinned, this);
    pinnedPostsView->installEventFilter(this);
    ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->listWidget), pinnedPostsView, 1);
    connect(pinnedPostsView, &PostCollectionView::postActivated,
            this, [this](const QString& postId) {
        showPinnedPosts(false);
        navigation().openPost(postId);
    });
}

void ChatArea::showPinnedPosts(bool show)
{
    if (isThread) return;
    show = show && !channel.pinnedPosts.empty();
    if (show && !pinnedPostsView) setupPinnedPostsView();
    if (!pinnedPostsView) return;
    if (show) pinnedPostsView->activatePinned(channel);
    const bool restoreTimeline = !show && pinnedPostsView->isVisible()
        && pinnedPostsView->isAncestorOf(QApplication::focusWidget())
        && VimOptions::enabled()->value().toBool();
    ui->pinnedPostsButton->setChecked(show);
    ui->listWidget->setVisible(!show);
    pinnedPostsView->setVisible(show);
    if (!show) pinnedPostsView->clearPinned();
    if (restoreTimeline) ui->listWidget->setFocus(Qt::ShortcutFocusReason);
}

void ChatArea::refreshCallButton()
{
    if (!chatCallButton) return;

    auto* manager = PluginManager::instance();
    const bool available = manager && manager->callsAvailable();
    if (!available) {
        chatCallButton->hide();
        return;
    }

    const auto& calls = *manager;
    const auto state = calls.callsSnapshot();
    using MatterLeast::PluginApi::CallsState;
    const bool active = state.state != CallsState::Idle;
    const bool current = active && state.accountId == account_.id()
        && state.channelId == channel.id;
    const bool conversation = channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel;
    // A converted GM no longer offers new calls, but an existing call can
    // still be ended from its original header.
    auto* backend = session();
    if (conversation && !current && backend)
        backend->checkCallsSupport();
    const bool visible = current || (conversation && backend && backend->callsSupported());
    chatCallButton->setVisible(visible);
    if (!visible) return;
    const bool otherCall = active && !current;
    const bool leaving = state.state == CallsState::Leaving;
    const bool failed = state.state == CallsState::Failed;
    chatCallButton->setEnabled(!otherCall && !leaving && (session() || current));

    const QString hint = otherCall ? tr("A call is active in another conversation")
        : !active ? tr("Start audio call")
        : failed ? tr("Close failed call")
        : state.state == CallsState::Connecting ? tr("Cancel audio call")
        : tr("Leave audio call");
    chatCallButton->setToolTip(hint);
    chatCallButton->setAccessibleName(hint);
    const QString icon = current ? QStringLiteral(":/icons/call-end")
                                 : QStringLiteral(":/icons/call-start");
    chatCallButton->setIcon(IconUtils::tintedSymbolicIcon(icon, headerPalette().color(QPalette::ButtonText)));
}

void ChatArea::refreshHeaderTitle(bool hovered, bool requestDirectory)
{
    auto& aliases = account_.aliases();
    auto* label = ui->titleLabel;
    label->setAlias(aliases.resolve(channel.id, {}, isThread ? Aliases::thread : Aliases::header).name);
    QString title = aliases.originalName(channel, label->alias().isEmpty() && requestDirectory && session() && isVisible());
    label->setToolTip(label->alias().isEmpty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(title.toHtmlEscaped()));
    if (!label->alias().isEmpty()) title = label->alias();
    if (isThread) {
        const auto name = Aliases::active(Aliases::thread) ? aliases.exact(channel.id, root_id) : QString();
        threadAlias->setAlias(name);
        threadAlias->setText(name);
        threadAlias->setVisible(!name.isEmpty());
        const auto* root = name.isEmpty() ? nullptr : channel.postIdToPost.value(root_id);
        QString tip;
        if (!name.isEmpty()) {
            tip = root && !root->isDeleted
                ? QStringLiteral("<qt>%1</qt>").arg(followingMessageToolTip(root->message).toHtmlEscaped())
                : tr("Thread");
        }
        threadAlias->setToolTip(tip);
        const auto color = headerPalette().color(QPalette::Link).name();
        const auto decoration = hovered && label->alias().isEmpty() ? QStringLiteral("underline") : QStringLiteral("none");
        title = QStringLiteral("<a href=\"channel\" style=\"color:%1;text-decoration:%2\">%3</a>")
                    .arg(color, decoration, title.toHtmlEscaped());
    }
    ui->titleLabel->setText(title);
}

bool ChatArea::isHeaderWidget(const QWidget* widget) const
{
    return ui && widget && (widget == ui->headerPanel || ui->headerPanel->isAncestorOf(widget));
}

const QPalette& ChatArea::headerPalette() const
{
    return ui->headerPanel->palette();
}

void ChatArea::refreshHeaderAppearance()
{
    if (!ui)
        return;
    ui->headerPanel->setPalette(documentHeaderPalette(palette()));
    if (bookmarks_) bookmarks_->setPalette(headerPalette());
    if (isThread) {
        refreshThreadTitleIcon();
        refreshHeaderTitle();
    }
    ui->statusLabel->refreshPalette();
    refreshHeaderActionIcons();
    emit headerPaletteChanged();
}

void ChatArea::refreshHeaderActionIcons()
{
    if (!ui) {
        return;
    }

    const auto tint = headerPalette().color(QPalette::ButtonText);
    ui->usersButton->setIcon(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/members"), tint));
    ui->pinnedPostsButton->setIcon(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/pin"), tint));
    refreshCallButton();
    if (chatActionsButton)
        chatActionsButton->setIcon(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/burger"), tint));
    if (threadFollowButton) {
        threadFollowButton->setProperty(
            ThemeIconResourceProperty,
            _threadFollow.following() ? QStringLiteral(":/icons/bell-filled")
                      : QStringLiteral(":/icons/bell"));
        threadFollowButton->update();
    }
}

void ChatArea::requestChannelMemberCount()
{
    if (isThread || channel.type == BackendChannel::directChannel) {
        return;
    }

    auto* transport = session();
    if (!transport) return;
    QPointer<ChatArea> guard(this);
    const QPointer<Backend> requestSession(transport);
    UserProfileService::instance(*transport).queryChannelMemberCount(
        channel, [guard, requestSession](int count) {
            if (!guard || !requestSession || guard->session() != requestSession.data() || !guard->ui) {
                return;
            }
            guard->channelMemberCount = std::max(0, count);
            guard->updateUsersButton();
            guard->ui->usersButton->show();
        });
}

void ChatArea::updateUsersButton()
{
    if (!ui || !ui->usersButton || channelMemberCount < 0) {
        return;
    }

    const qulonglong memberCount = static_cast<qulonglong>(channelMemberCount);
    ui->usersButton->setText(QString::number(memberCount));
    const QString tooltip = memberCount == 1
        ? tr("1 member")
        : tr("%1 members").arg(memberCount);
    ui->usersButton->setToolTip(tooltip);
    ui->usersButton->setAccessibleName(tooltip);
}

void ChatArea::refreshThreadColors()
{
    if (!threadBar) return;
    const auto& inlineTarget = ui->outgoingPostCreator->inlineReplyRoot();
    const bool active = !inlineTarget.isEmpty();
    QPalette background;
    if (active) {
        // Parent palette changes arrive before the footer inherits the new brushes.
        auto base = palette();
        const auto& composer = selectionColors().composerBackground;
        if (composer.isValid()) base.setColor(QPalette::Window, composer);
        background.setColor(QPalette::Window, ThreadAppearance::instance().colors().composerBackground(inlineTarget, base));
        QPalette bar;
        bar.setColor(QPalette::Window, ThreadAppearance::instance().colors().accentFor(inlineTarget, palette()));
        threadBar->setPalette(bar);
    }
    ui->composerInputContainer->setPalette(background);
    ui->composerInputContainer->setAutoFillBackground(active);
    threadBar->setVisible(active);
}

void ChatArea::replyInline(const QString& root)
{
    auto* editor = ui->outgoingPostCreator;
    if (!root.isEmpty() && !editor->canReplyInline()) return;
    if (inlinePreview) {
        inlinePreview->hide();
        inlinePreview->deleteLater();
        inlinePreview = nullptr;
    }
    editor->setInlineRoot(root);
    if (!threadBar && !root.isEmpty()) {
        threadBar = new QWidget(this);
        connect(&ThreadAppearance::instance(), &ThreadAppearance::changed, this, &ChatArea::refreshThreadColors);
        threadBar->setObjectName(QStringLiteral("inlineThreadBar"));
        threadBar->setFixedWidth(3);
        threadBar->setAutoFillBackground(true);
        threadBar->setBackgroundRole(QPalette::Window);
        ui->composerLayout->insertWidget(ui->composerLayout->indexOf(ui->composerInputContainer), threadBar);
    }
    refreshThreadColors();
    QuotedReplyController::instance(*this).syncVisibility();
    if (root.isEmpty()) return;
    inlinePreview = new QWidget(ui->composerInputContainer);
    inlinePreview->setObjectName(QStringLiteral("inlineThreadPreview"));
    auto* layout = new QHBoxLayout(inlinePreview);
    layout->setContentsMargins(2, 2, 2, 1);
    layout->setSpacing(4);
    layout->addWidget(new InlineThreadExcerpt(account_, channel, root, ThreadExcerptMode::Composer, inlinePreview));
    auto* cancel = QuotedReplyController::addCloseButton(*layout);
    cancel->setAccessibleName(tr("Cancel thread reply"));
    cancel->setToolTip(cancel->accessibleName());
    cancel->setShortcut(QKeySequence(Qt::Key_Escape));
    connect(cancel, &QToolButton::clicked, this, [this] {
        replyInline({});
        ui->outgoingPostCreator->setFocus();
    });
    ui->composerInputLayout->insertWidget(0, inlinePreview);
    editor->focusForTyping();
}

void ChatArea::setupPostSource(const ChannelPostTarget* target)
{
    if (!postSource) {
        postSource = account_.createPostSource(channel, root_id, *this, historyMode(), latestResponse());
        if (!postSource)
            return;
        auto* source = postSource->authoritativeSource();
        connect(source, &AbstractPostSource::typingChanged,
                this, &ChatArea::updateTypingOverlay);
        source->setTypingRequested(session() && isVisible());
        source->setRecoveryDemand(session() && isVisible());
    }
    ui->listWidget->setSource(postSource);

    if (target) {
        // Establish a safe initial position before the queued range request.
        if (!positionChannelPost(*target))
            ui->listWidget->scrollToEnd();
        return;
    }

    // setSource()/setItemCount() queues LongList's first synchronize() for the
    // next event-loop turn. Establish this chat's semantic starting viewport
    // immediately, otherwise that queued sync observes the default scrollbar
    // value 0 and can start loading the oldest history before the later
    // newest/bookmark timer gets a chance to run.
    if (!isThread && !storedViewportPostId.isEmpty()) {
        if (!ui->listWidget->restoreViewportBookmark(storedViewportPostId)) {
            ui->listWidget->scrollToEnd();
        }
    } else {
        ui->listWidget->scrollToEnd();
    }
}

void ChatArea::scheduleNewestPosition()
{
    const std::uint64_t generation = viewportNavigationGeneration;
    if (isThread && postSource && !channel.postIdToPost.contains(root_id)) {
        // A cold thread initially exposes only its missing root. Retain this
        // newest intent through summary discovery, including explicit
        // goToNewest(). A later post navigation supersedes the weak position.
        auto connection = std::make_shared<QMetaObject::Connection>();
        *connection = connect(postSource, &AbstractPostSource::rangeAvailable,
                              this, [this, generation, connection](int first, int last) {
            if (first > 0 || last < 0) return;
            disconnect(*connection);
            if (generation == viewportNavigationGeneration) {
                ui->listWidget->scrollToEnd();
            }
        });
    }
    QPointer<ChatArea> guard(this);
    QTimer::singleShot(0, this, [guard, generation] {
        if (!guard || !guard->ui || !guard->ui->listWidget
            || generation != guard->viewportNavigationGeneration) {
            return;
        }
        guard->ui->listWidget->scrollToEnd();
    });
}

void ChatArea::scheduleStoredPosition()
{
    if (storedViewportPostId.isEmpty()) {
        scheduleNewestPosition();
        return;
    }

    const std::uint64_t generation = viewportNavigationGeneration;
    const QString postId = storedViewportPostId;
    QPointer<ChatArea> guard(this);
    QTimer::singleShot(0, this, [guard, generation, postId] {
        if (!guard || !guard->ui || !guard->ui->listWidget
            || generation != guard->viewportNavigationGeneration) {
            return;
        }

        if (!guard->ui->listWidget->restoreViewportBookmark(postId)) {
            guard->scheduleNewestPosition();
        }
    });
}

void ChatArea::init(const ChannelPostTarget* target)
{
    if (initialized) {
        if (target)
            positionChannelPost(*target);
        return;
    }

    if (!isThread && channel.member_count >= 0) {
        channelMemberCount = channel.member_count;
    }

    setupPostSource(target);

    // The semantic source object remains alive while a channel page is inactive,
    // but ChatLogWidget detaches from it so all concrete PostWidgets and their
    // repository residency leases can be released. Rebuild only orchestration
    // connections and the view attachment on activation.
    if (!isThread) {
        refreshHeaderTitle();
        ui->statusLabel->setText(channel.getChannelDescription());
        refreshCallButton();
        signalConnections.push_back(connect(&channel, &BackendChannel::onUpdated,
                                            this, [this] {
            refreshHeaderTitle();
            ui->statusLabel->setLinkTeamName(conversationTeamName(channel, teamContextId()));
            ui->statusLabel->setText(channel.getChannelDescription());
            refreshCallButton();
        }));

        signalConnections.push_back(connect(&channel,
                                            &BackendChannel::onPinnedPostsReceived,
                                            this, [this] {
            updatePinnedPostsButton();
        }));

        signalConnections.push_back(connect(&channel, &BackendChannel::onUserAdded,
                                            this, [this](const BackendUser&) {
            if (channel.member_count >= 0) {
                channelMemberCount = channel.member_count;
                updateUsersButton();
            } else {
                requestChannelMemberCount();
            }
        }));
        signalConnections.push_back(connect(&channel, &BackendChannel::onUserRemoved,
                                            this, [this](const BackendUser&) {
            if (channel.member_count >= 0) {
                channelMemberCount = channel.member_count;
                updateUsersButton();
            } else {
                requestChannelMemberCount();
            }
        }));

        signalConnections.push_back(connect(ui->usersButton, &QToolButton::clicked,
                                            this, [this] {
            auto* transport = session();
            if (!transport) return;
            if (!channelMembersDialog) {
                channelMembersDialog =
                    new ViewChannelMembersListDialog(account_, *transport, channel, this);
                channelMembersDialog->setObjectName(
                    QStringLiteral("channelMembersDialog"));
                // FilterListDialog uses WA_DeleteOnClose; the QPointer becomes
                // null when the dialog closes, so a later click can reopen it.
            }
            if (channelMembersDialog->isMinimized()) {
                channelMembersDialog->showNormal();
            } else {
                channelMembersDialog->show();
            }
            channelMembersDialog->raise();
            channelMembersDialog->activateWindow();
        }));

        signalConnections.push_back(connect(ui->pinnedPostsButton,
                                            &QToolButton::clicked,
                                            this, [this](bool checked) {
            showPinnedPosts(checked);
        }));
    }

    auto& composer = *ui->outgoingPostCreator;
    signalConnections.push_back(connect(ui->listWidget,
                                        &ChatLogWidget::postEditInitiated,
                                        &composer,
                                        &OutgoingPostCreator::postEditInitiated));
    signalConnections.push_back(connect(&composer,
                                        &OutgoingPostCreator::postEditFinished,
                                        ui->listWidget,
                                        &ChatLogWidget::postEditFinished));

    if (!isThread) {
        updatePinnedPostsButton();
        if (channel.type == BackendChannel::directChannel || channelMemberCount < 0) {
            ui->usersButton->hide();
        } else {
            updateUsersButton();
            ui->usersButton->show();
        }
    }

    initialized = true;
    if (target) return;
    if (!isThread && !storedViewportPostId.isEmpty()) {
        scheduleStoredPosition();
    } else {
        scheduleNewestPosition();
    }
}

void ChatArea::deinit()
{
    if (!initialized) {
        return;
    }

    for (const QMetaObject::Connection& connection : signalConnections) {
        disconnect(connection);
    }
    signalConnections.clear();
    initialized = false;
}

void ChatArea::bindDirectPeer()
{
    auto* user = account_.storage()->getUserById(channel.name);
    refreshHeaderTitle();
    if (!user || directPeer_ == user) {
        return;
    }
    directPeer_ = user;
    ui->userAvatar->setPixmap(QPixmap());
    connect(user, &BackendUser::onAvatarChanged, this, [this, user] {
        if (directPeer_ == user)
            setUserAvatar(*user);
    });
    connect(user, &BackendUser::onStatusChanged, this, &ChatArea::refreshPeerStatus);
    ui->userAvatar->show();
    setUserAvatar(*user);
    refreshPeerStatus();
    AvatarService::forAccount(account_)->ensureAvatar(*user);
    if (auto* transport = session(); transport && user->status.isEmpty() && transport->loggedIn()) {
        UserProfileService::instance(*transport).ensureStatuses({user->id});
    }
}

void ChatArea::refreshPeerStatus()
{
    if (directPeer_) {
        ui->userAvatar->setStatus(directPeer_->status);
    }
}

void ChatArea::setUserAvatar(const BackendUser& user)
{
    const QPixmap pixmap = avatarPixmap(user.avatar);
    if (!pixmap.isNull() || user.avatar.isNull())
        ui->userAvatar->setPixmap(pixmap);
}

BackendChannel& ChatArea::getChannel()
{
    return channel;
}

void ChatArea::setTeamContextId(const QString& teamId)
{
    if (channel.team || sidebarTeamId == teamId || !channel.storage.getTeamById(teamId))
        return;
    sidebarTeamId = teamId;
    if (threadFollowButton)
        _threadFollow.bind(session(), ThreadFollowModel::teamFor(account_, channel, root_id, teamContextId()), root_id);
    ui->statusLabel->setLinkTeamName(conversationTeamName(channel, teamId));
    rebuildHeaderActions();
    emit teamContextChanged(teamId);
}

QString ChatArea::teamContextId() const
{
    if (channel.team) {
        return channel.team->id;
    }
    if (!sidebarTeamId.isEmpty() && channel.storage.getTeamById(sidebarTeamId)) {
        return sidebarTeamId;
    }
    return parentArea && &parentArea->getChannel() == &channel
        ? parentArea->teamContextId() : QString();
}

void ChatArea::setSplitterEdgeGutters(bool suppressLeft, bool suppressRight)
{
    if (!ui || !ui->verticalLayout) {
        return;
    }

    QMargins margins = ui->verticalLayout->contentsMargins();
    margins.setLeft(suppressLeft ? 0 : defaultOuterLeftMargin);
    margins.setRight(suppressRight ? 0 : defaultOuterRightMargin);
    ui->verticalLayout->setContentsMargins(margins);
}

void ChatArea::updatePinnedPostsButton()
{
    if (isThread) {
        ui->pinnedPostsButton->hide();
        return;
    }

    if (channel.pinnedPosts.empty()) {
        showPinnedPosts(false);
        ui->pinnedPostsButton->hide();
        return;
    }

    if (pinnedPostsView && !pinnedPostsView->isHidden())
        pinnedPostsView->activatePinned(channel);

    const qulonglong pinnedPostCount =
        static_cast<qulonglong>(channel.pinnedPosts.size());
    ui->pinnedPostsButton->setText(QString::number(pinnedPostCount));
    const QString tooltip = pinnedPostCount == 1
        ? tr("1 pinned post")
        : tr("%1 pinned posts").arg(pinnedPostCount);
    ui->pinnedPostsButton->setToolTip(tooltip);
    ui->pinnedPostsButton->setAccessibleName(tooltip);
    ui->pinnedPostsButton->show();
}

bool ChatArea::editScheduledPost(const QJsonObject& post)
{
    return ui->outgoingPostCreator->beginScheduledEdit(post);
}

void ChatArea::refreshScheduledIndicator()
{
    auto* transport = session();
    const int count = transport ? transport->postCreator().scheduledCount(channel.id, root_id) : 0;
    auto* indicator = ui->scheduledIndicator;
    const bool increased = count > scheduledIndicatorCount_;
    if (count == scheduledIndicatorCount_ && indicator->isHidden() == (count == 0))
        return;
    scheduledIndicatorCount_ = count;
    indicator->setText(tr("%n scheduled message(s)", nullptr, count));
    indicator->setVisible(count > 0);
    if (!count) {
        indicator->setGraphicsEffect(nullptr);
        return;
    }
    if (!increased || !indicator->isVisible())
        return;

    // A single short pulse confirms an increase without another notification
    // or any geometry change. The count itself comes from the server summary.
    auto* effect = new QGraphicsOpacityEffect(indicator);
    indicator->setGraphicsEffect(effect);
    auto* animation = new QPropertyAnimation(effect, "opacity", effect);
    animation->setDuration(450);
    animation->setStartValue(1.0);
    animation->setKeyValueAt(0.3, 0.4);
    animation->setEndValue(1.0);
    connect(animation, &QPropertyAnimation::finished, effect, [effect] {
        effect->setEnabled(false);
    });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void ChatArea::setSessionViewVisible(Backend* transport, bool visible)
{
    if (transport && visible) {
        if (channel.type == BackendChannel::directChannel)
            refreshHeaderTitle();
        transport->postCreator().ensureScheduledSummary();
        transport->readReceipts().refreshDirect(channel.id);
    }
    if (postSource) {
        auto* source = postSource->authoritativeSource();
        source->setTypingRequested(transport && visible);
        source->setRecoveryDemand(transport && visible);
    }
    account_.posts().setChannelUpdatesRequested(*this, channel, transport && visible, historyMode());
}

void ChatArea::onActivate(const ChannelPostTarget* target)
{

    // Pinned is an inspection mode, not durable channel state. Entering a chat
    // always returns to the canonical conversation surface.
    if (!isThread) {
        showPinnedPosts(false);
    }

    init(target);
    if (isVisible()) {
        setSessionViewVisible(session(), true);
    }
    updateTypingOverlay();
}

void ChatArea::onDeactivate()
{
    // Notify navigation before sidebar selection detaches our measured view.
    setSessionViewVisible(session(), false);
    setTypingOverlayVisible(false, true);
    emit aboutToDeactivate();

    if (ui && ui->outgoingPostCreator) {
        ui->outgoingPostCreator->flushPersistentDraft();
    }

    if (!isThread && ui && ui->listWidget) {
        showPinnedPosts(false);

        // The live edge is a viewport state of its own. Reducing it to the
        // semantic center of the currently visible rows makes reopening a
        // channel restore that center with Alignment::Center and pulls the
        // viewport away from the newest post. An empty bookmark means
        // "reopen at newest", so also clear any older stored bookmark here.
        storedViewportPostId.clear();
        if (!ui->listWidget->isAtEnd()) {
            QString postId;
            if (ui->listWidget->captureViewportBookmark(postId)) {
                storedViewportPostId = postId;
            }
        }
    }

    deinit();

    if (!isThread && ui && ui->listWidget) {
        // Keep ChannelPostSource alive as the semantic timeline authority while
        // dropping the concrete view. setItemCount(0) inside setSource(nullptr)
        // destroys every materialized PostWidget and releases its residency lease.
        ui->listWidget->setSource(nullptr);
    }
}

void ChatArea::restoreDraftAndFocus(const QString& draftKey)
{
    goToNewest();
    if (ui && ui->outgoingPostCreator) {
        ui->outgoingPostCreator->restorePersistentDraft(draftKey);
        ui->outgoingPostCreator->focusForTyping();
    }
}

void ChatArea::flashVisibleAttention()
{
    if (isVisible() && isActiveWindow() && ui && ui->listWidget
        && ui->listWidget->isVisible()) {
        ui->listWidget->flashVisibleAttention();
    }
}

void ChatArea::onMainWindowActivate()
{
    // Wait for Qt's activation/layout transition to settle. This only checks
    // existing materialized messages and does not change the viewport.
    QPointer<ChatArea> guard(this);
    QTimer::singleShot(0, this, [guard] {
        if (!guard || !guard->isVisible() || !guard->isActiveWindow()
            || !guard->ui || !guard->ui->listWidget
            || !guard->ui->listWidget->isVisible()) {
            return;
        }
        guard->ui->listWidget->flashVisibleAttention();
    });
}

void ChatArea::onMove(QPoint)
{
    // Pinned messages are embedded in the ChatArea; no floating child follows
    // the main-window position anymore.
}

void ChatArea::resizeEvent(QResizeEvent* event)
{
    // ChatLogWidget/LongListWidget owns its own durable viewport anchor and
    // remeasures visible rows from its resizeEvent(). ChatArea must not mutate
    // the scrollbar as a side effect of outer layout changes.
    QWidget::resizeEvent(event);
}

void ChatArea::dragEnterEvent(QDragEnterEvent* event)
{
    ui->outgoingPostCreator->onDragEnterEvent(event);
}

void ChatArea::dragMoveEvent(QDragMoveEvent* event)
{
    ui->outgoingPostCreator->onDragMoveEvent(event);
}

void ChatArea::dropEvent(QDropEvent* event)
{
    ui->outgoingPostCreator->onDropEvent(event);
}

} /* namespace Mattermost */
