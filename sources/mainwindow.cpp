/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "ui/FocusColor.h"
#include "ui/ShortcutBindings.h"
#include "mainwindow.h"
#include "ui/HeaderMetrics.h"

#include <algorithm>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QShowEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QDateTime>
#include <QDesktopServices>
#include <QKeySequence>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QPointer>
#include <QDialog>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include "ui/SidebarTabWidget.h"
#include "ui/FirstRun.h"
#include <QTimer>
#include <QKeyEvent>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include "./ui_mainwindow.h"
#include "Settings.h"
#include "SettingsWindow.h"
#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
#include "update/DesktopUpdateController.h"
#include "update/UpdateTrustPolicy.h"
#include "ui/SidebarUpdateBanner.h"
#endif
#include "backend/Backend.h"
#include "backend/CustomStatusValidation.h"
#include "backend/PendingPostService.h"
#include "backend/FollowingModel.h"
#include "navigation/NavigationUiController.h"
#include "navigation/ChannelPageHost.h"
#include "navigation/AppNavigationService.h"
#include "backend/AccountManager.h"
#include "backend/Account.h"
#include "ui/ServersSidebarPage.h"
#include "navigation/ConversationReference.h"
#include "backend/ConversationsManager.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "build-config.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/SidebarUnreadPolicy.h"
#include "channel-tree-dialogs/FilterListDialog.h"
#include "channel-tree-dialogs/TeamChannelsListDialog.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "channel-tree-dialogs/UserGroupsDialog.h"
#include "chat-area/ChatArea.h"
#include "log.h"
#include "notifications/NotificationManager.h"
#include "options/MLOptions.h"
#include "post-collection/PostCollectionView.h"
#include "plugins/PluginManagerDesktop.h"
#include "ui/ApplicationAppearance.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"
#include "ui/EmojiPresentation.h"
#include "reactions/ReactionUsageTracker.h"
#include "ui/TeamSelectorLabel.h"
#include "ui/ThinSplitter.h"
#include "ui/WindowCorners.h"

namespace Mattermost {

namespace {
class SidebarFilterEdit final : public QLineEdit
{
public:
    explicit SidebarFilterEdit(QWidget* parent) : QLineEdit(parent)
    {
        setFrame(false);
        setAttribute(Qt::WA_MacShowFocusRect, false);
        setClearButtonEnabled(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
        updateInsets();
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QLineEdit::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::LayoutDirectionChange)
            updateInsets();
    }

    void paintEvent(QPaintEvent* event) override
    {
        const auto colors = parentWidget()->palette();
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            auto fill = colors.color(QPalette::WindowText);
            fill.setAlpha(15);
            painter.setBrush(fill);
            painter.setPen(hasFocus() ? QPen(colors.color(QPalette::Highlight), 1) : QPen(Qt::NoPen));
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);

            const int side = iconExtent();
            const int x = isRightToLeft() ? width() - side - 8 : 8;
            painter.drawPixmap(x, (height() - side) / 2, IconUtils::tintedSymbolicPixmap(
                QStringLiteral(":/icons/search"), colors.color(QPalette::PlaceholderText),
                QSize(side, side), devicePixelRatioF()));
        }
        QLineEdit::paintEvent(event);
    }

private:
    int iconExtent() const { return qMax(12, fontMetrics().height() - 3); }

    void updateInsets()
    {
        const int leading = 8 + iconExtent() + 4;
        setTextMargins(isRightToLeft() ? 6 : leading, 0, isRightToLeft() ? leading : 6, 0);
    }
};
} // namespace

MainWindow::MainWindow(QWidget* parent, QSystemTrayIcon& trayIcon)
    : QMainWindow(parent)
    , ui(std::make_unique<Ui::MainWindow>())
    , trayIcon(trayIcon)
    , notificationManager(&NotificationManager::instance(trayIcon))
{
	LOG_DEBUG("MainWindow create start");

	ui->setupUi(this);
    ui->statusLabel->hide();
    setupChannelTabs();
    ui->lefttop_frame->installEventFilter(this);
    refreshSidebarHeaderIcons();
    connect(ui->searchButton, &QToolButton::clicked,
            this, &MainWindow::openMessageSearch);
    connect(ui->channelList, &ChannelTree::virtualDestinationRequestedForAccount,
            this, [this](const QString& accountId, int destination, const QString& teamId) {
        auto* account = navigationAccount(accountId);
        if (!account) return;
        if (auto* source = navigationBackend(accountId); source && backendOrNull() != source)
            emit serverOpenRequested(accountId);
        openAccountDestination(*account, destination, teamId);
    });
    connect(ui->channelList, &ChannelTree::savedSearchRequested,
            this, [this](const QString& accountId, const QString& searchId) {
        auto* account = navigationAccount(accountId);
        if (!account || !NavigationUiController::instance(*this).canPresentAccount(*account))
            return;
        for (const auto& search : account->savedSearches()) {
            if (search.id != searchId)
                continue;
            if (!search.teamId.isEmpty() && !account->storage()->getTeamById(search.teamId))
                return;
            if (auto* source = navigationBackend(accountId); source && backendOrNull() != source)
                emit serverOpenRequested(accountId);
            auto* page = searchPageForAccount(*account);
            showCollectionPage(page);
            page->activateSearch(search.teamId, search.terms, true, true);
            return;
        }
    });
    if (auto* delegate = qobject_cast<ChannelItemDelegate*>(
            ui->channelList->itemDelegate())) {
        connect(delegate, &ChannelItemDelegate::categoryActionRequested,
                this, [this](const QString& accountId, const QString& teamId,
                             const QString& categoryId) {
            auto* owner = ui->channelList->backendForAccount(accountId);
            auto* account = navigationAccount(accountId);
            if (!owner || !account) return;
            const SidebarTeamState* state = account->conversations().teamState(teamId);
            const SidebarCategory* category = state ? state->category(categoryId) : nullptr;
            if (!category) {
                return;
            }
            if (category->type == QStringLiteral("direct_messages")) {
                UserSearchDialog::showConversationPicker(*account, this);
            } else if (category->type == QStringLiteral("channels")) {
                if (BackendTeam* team = owner->getStorage().getTeamById(teamId)) {
                    TeamChannelsListDialog::showForTeam(*account, *team, ui->channelList);
                }
            }
        });
    }

	ui->channelList->setChatAreaStackedWidget(ui->chatAreaStackedWidget);
	ui->channelList->setFocus();

	createMenu();

	connect(ui->channelList, &ChannelTree::currentItemChanged, this,
	        [this](SidebarTreeNode* current, SidebarTreeNode*) {
        if (current
            && current->data(SidebarItem::KindRole).toInt() == SidebarItem::AccountRoot) {
            emit serverOpenRequested(current->data(SidebarItem::AccountIdRole).toString());
            return;
        }
		if (!current
			|| current->data(ChannelTree::ItemKindRole).toInt()
				!= ChannelTree::ChannelItemKind) {
			return;
		}

		const QString channelId = current->data(ChannelTree::ItemIdRole).toString();
		if (channelId.isEmpty()) {
			return;
		}

		const bool channelsTabVisible = channelTabs && channelsPage
			&& channelTabs->currentWidget() == channelsPage;
		if (channelsTabVisible && unreadFilterButton && unreadFilterButton->isChecked()) {
			retainedUnreadFilterChannelId = channelId;
            retainedUnreadFilterAccountId = current->data(SidebarItem::AccountIdRole).toString();
			QTimer::singleShot(0, this, &MainWindow::refreshChannelUnreadFilter);
		} else if (channelsTabVisible) {
			retainedUnreadFilterChannelId.clear();
		}
	});

    // These widgets belong to the window and are created even when every
    // account is offline. Session attachment only enables their actions.
    ui->usericon_label->clear();
    ui->usericon_label->setEnabled(false);
    DesktopPlugins::attachProfileAvatar(*ui->usericon_label, *ui->profileAvatarLayout);
    connect(ui->usericon_label, &PresenceAvatarLabel::reconnectRequested, this, [this] {
        if (_profileBackend) _profileBackend->retryWebSocketConnectionNow();
    });
    ui->searchButton->setEnabled(false);
    if (auto* action = mainMenu->findChild<QAction*>(QStringLiteral("sidebarUserGroupsAction")))
        action->setEnabled(false);

    if (sidebarSplitter) {
        sidebarSplitter->setSizes({280, std::max(360, width() - 280)});
        sidebarSplitter->setHandleWidth(0);
        connect(sidebarSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
            if (!sidebarSplitter->isVisible()) return;
            const auto sizes = sidebarSplitter->sizes();
            if (sizes.size() == 2 && sizes[0] > 0 && sizes[1] > 1)
                MLOptions::instance()->setValue(QStringLiteral("sidebar_splitter_state"),
                                                 sidebarSplitter->saveState());
        });
    }
    connect(qApp, &QApplication::aboutToQuit, this, &MainWindow::saveState);
    // Construct the permanent navigation surface before the first show.
    NavigationUiController::instance(*this);

    auto* header = ui->lefttop_frame;
    auto* back = header->findChild<QAbstractButton*>("navigationBackButton");
    auto* forward = header->findChild<QAbstractButton*>("navigationForwardButton");
    auto* placement = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
    const QList<QAbstractButton*> buttons{back, forward, ui->searchButton, ui->toolButton};
    auto* avatarSize = MLOptions::instance()->optionObject<int>(PROFILE_AVATAR_SIZE, 48);
    const auto configure = [this, header, buttons, placement, avatarSize] {
        const bool compact = placement->value().toBool();
        const auto font = QApplication::font();
        header->setFont(font);
        const int extent = navigationRowHeight(font) - 4;
        const int action = extent + (compact ? 0 : 4);
        const int icon = action - (compact ? 10 : 12);
        for (auto* button : buttons) {
            button->setFixedSize(action, action);
            button->setIconSize(QSize(icon, icon));
        }
        const int avatar = qBound(24, avatarSize->value().toInt(), compact ? qMin(48, extent) : 48);
        header->setMinimumHeight(compact ? 0 : qMax(avatar + 20, QFontMetrics(font).height() * 2 + 8));
        header->setMaximumHeight(compact ? QWIDGETSIZE_MAX : header->minimumHeight());
        auto* status = ui->statusLabel;
        // The empty sidebar status still separates the avatar from the actions.
        QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        policy.setRetainSizeWhenHidden(!compact);
        status->setSizePolicy(policy);
        status->setMinimumSize(compact ? QSize(extent, extent) : QSize(0, 0));
        status->setMaximumSize(compact ? QSize(extent, extent) : QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
        status->setAlignment(compact ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter);
        ui->usericon_label->setFixedSize(avatar, avatar);
        if (_profileBackend) refreshProfileHeader();
        header->update();
    };
    const auto arrange = [this, placement, back, forward, buttons, configure] {
        auto* layout = ui->horizontalLayout;
        for (auto* item : buttons)
            layout->removeWidget(item);
        layout->removeWidget(ui->statusLabel);
        if (placement->value().toBool()) {
            layout->insertWidget(0, ui->searchButton);
            layout->insertWidget(1, back);
            layout->insertWidget(2, forward);
            layout->insertWidget(3, ui->toolButton);
            layout->insertWidget(4, ui->statusLabel);
        } else {
            layout->addWidget(ui->statusLabel, 1);
            for (auto* button : buttons) layout->addWidget(button);
        }
        configure();
    };
    arrange();
    connect(placement, &MLOptionObject::changed, header, arrange);
    connect(avatarSize, &MLOptionObject::changed, header, configure);
    followInterfaceFont(header, [configure](const QFont&) { configure(); });
}

Backend* MainWindow::backendOrNull() const
{
    return _backend.data();
}

Backend& MainWindow::backendInstance() const
{
    Q_ASSERT(_backend);
    return *_backend.data();
}

Account* MainWindow::navigationAccount(const QString& accountId) const
{
    // Presentation ownership is independent of the sidebar's registered rows
    // and of its temporarily selected account/team root.
    if (accountId.isEmpty())
        return _accountPresentations.size() == 1 ? _accountPresentations.constBegin().key() : nullptr;
    for (auto it = _accountPresentations.cbegin(); it != _accountPresentations.cend(); ++it)
        if (it.key()->id() == accountId)
            return it.key();
    return nullptr;
}

Account* MainWindow::navigationAccountForBackend(const Backend& source) const
{
    for (auto it = _accountPresentations.cbegin(); it != _accountPresentations.cend(); ++it)
        if (it->session == &source && it.key()->backend() == &source)
            return it.key();
    return nullptr;
}

Backend* MainWindow::navigationBackend(const QString& accountId) const
{
    auto* account = navigationAccount(accountId);
    return account ? account->backend() : nullptr;
}

QList<Account*> MainWindow::navigationAccounts() const
{
    return _accountPresentations.keys();
}

bool MainWindow::admitsNavigationBackend(const Backend& source) const
{
    return navigationAccountForBackend(source) != nullptr;
}

void MainWindow::observeAccount(Account& account)
{
    if (_accountPresentations.contains(&account))
        return;

    auto* context = new QObject(this);
    _accountPresentations.insert(&account, {context, {}, nullptr});
    ui->channelList->registerAccount(account);
    connect(&account, &QObject::destroyed, context, [this, key = &account] {
        delete _accountPresentations.take(key).subscriptions;
    });
    auto& navigation = NavigationUiController::instance(*this);
    navigation.observeAccount(account, *context);
    auto& service = account.navigation();
    const QPointer<Account> owner(&account);
    service.bindPresentation(*context,
        [this, owner](const QString& channelId, const QString& rootId, bool restoreBookmark) {
            return owner && NavigationUiController::instance(*this).activateExistingTab(
                *owner, channelId, rootId, restoreBookmark);
        },
        [this, owner](const BackendChannel& channel, const QString& postId, const QString& rootId) {
            return owner && NavigationUiController::instance(*this).needsUnreadChannelContext(
                *owner, channel, postId, rootId);
        });
    connect(&service, &AppNavigationService::navigationStarted, context,
            [this, owner] {
        if (!owner || !NavigationUiController::instance(*this).canPresentAccount(*owner))
            return;
        if (owner->backend())
            beginSemanticNavigationFrom(owner->backend());
        else {
            // Cancel other accounts' pending requests without invalidating
            // the offline account's own semantic navigation generation.
            for (auto* other : navigationAccounts())
                if (other != owner.data())
                    other->navigation().cancelPendingNavigation();
            if (++semanticNavigationGeneration == 0)
                ++semanticNavigationGeneration;
        }
    });
    connect(&service, &AppNavigationService::conversationSelectionRequested, context,
            [this, owner](const QString& channelId) {
        if (!owner || !NavigationUiController::instance(*this).canPresentAccount(*owner))
            return;
        owner->navigation().beginNavigation();
        if (owner)
            ui->channelList->openStoredChannelForAccount(channelId, owner->id());
    }, Qt::QueuedConnection);
    connect(&service, &AppNavigationService::channelRequested, context,
            [this, owner](const QString& channelId, const QString& postId,
                           const QString& rootId, const QStringList& contextPostIds,
                           bool reachedOldest, bool reachedNewest, bool preserveIfOpen,
                           bool revealRootInParent, bool unreadTarget) {
        auto* session = owner ? owner->backend() : nullptr;
        if (session && admitsNavigationBackend(*session))
            openChannelPostForBackend(*session, channelId, postId, rootId,
                contextPostIds, reachedOldest, reachedNewest, preserveIfOpen, revealRootInParent, unreadTarget);
        else if (owner && !session)
            NavigationUiController::instance(*this).openCachedConversation(
                *owner, channelId, rootId, postId);
    });
    connect(&service, &AppNavigationService::tabRequested, context,
            [this, owner](const QString& channelId, const QString& rootId,
                           const QString& postId, const QStringList& contextPostIds,
                           bool reachedOldest, bool reachedNewest) {
        auto* session = owner ? owner->backend() : nullptr;
        if (owner && (!session || admitsNavigationBackend(*session)))
            NavigationUiController::instance(*this).openInTab(
                *owner, channelId, rootId, postId, contextPostIds,
                reachedOldest, reachedNewest);
    });
    connect(&service, &AppNavigationService::requestScheduledEdit, context,
            [this, owner](const QJsonObject& post) {
        if (owner)
            NavigationUiController::instance(*this).editScheduledPost(*owner, post);
    });
    connect(&service, &AppNavigationService::hashtagSearchRequested, context,
            [this, owner](const QString& term) {
        if (auto* session = owner ? owner->backend() : nullptr)
            openMessageSearchForBackend(*session, {}, term);
    });
    connect(&service, &AppNavigationService::externalUrlRequested, context,
            [](const QUrl& url) { QDesktopServices::openUrl(url); });

    auto& sidebar = account.conversations();
    connect(&sidebar, &ConversationsManager::channelActivityChanged, context,
            [this, id = account.id()](const QString& channelId) {
        applyChannelUnreadFilter(id, channelId);
    });
    connect(&sidebar, &ConversationsManager::channelActivityReset, context,
            [this] { refreshSidebarViews(); });
    connect(&sidebar, &ConversationsManager::categoriesChanged, context,
            [this, owner] {
        refreshSidebarViews();
        auto* session = owner ? owner->backend() : nullptr;
        if (session && admitsNavigationBackend(*session))
            NavigationUiController::instance(*this).refreshAttachedDestination(*session);
    });
}

bool MainWindow::synchronizeAccountSession(Account& account)
{
    observeAccount(account);
    auto& presentation = _accountPresentations[&account];
    auto* session = account.backend();
    if (!session || !account.storage()->loginUser)
        return false;
    if (presentation.session == session)
        return true;
    // AccountManager retires the old session before publishing a replacement.
    if (presentation.session || presentation.sessionSubscriptions)
        return false;
    if (!ui->channelList->registerAccountBackend(account.id(), *session))
        return false;
    presentation.session = session;
    // Only an admitted graphical presentation needs this reaction working set.
    for (const QString& name : ReactionUsageTracker::instance(session->networkSession().host()).topNames(10))
        (void)account.emojiRegistry().resolveByName(name);
    auto* context = new QObject(presentation.subscriptions);
    presentation.sessionSubscriptions = context;
    Backend& source = *session;
    const QString accountId = account.id();
    connect(&source, &Backend::ownTeamDiscovered, context,
            [this, &source](BackendTeam& team) { ui->channelList->addTeam(source, team); });
    connect(&source, &Backend::onAddedToTeam, context,
            [this, &source](BackendTeam& team) { ui->channelList->addTeam(source, team); });
    connect(&source, &Backend::onAllTeamChannelsPopulated, context,
            [this, &source, accountId] {
        ui->channelList->synchronizeAccountSidebar(accountId);
        NavigationUiController::instance(*this).refreshAttachedDestination(source);
    });
    installRealtimeUiSync(source, context);
    ui->channelList->synchronizeAccountSidebar(accountId);
    // The active View may have restored its tabs before this session was
    // admitted. Its cached catalog may already be complete, so no further
    // categoriesChanged or onAllTeamChannelsPopulated signal is guaranteed.
    NavigationUiController::instance(*this).refreshAttachedDestination(source);
    refreshQueueAccounts();
    return true;
}

void MainWindow::releaseSessionViews(Account& account, Backend& source, bool retainAccountData)
{
    auto binding = _accountPresentations.find(&account);
    if (binding == _accountPresentations.end() || binding->session != &source)
        return;
    beginSemanticNavigation();
    delete binding->sessionSubscriptions;
    binding->sessionSubscriptions = nullptr;
    if (_profileBackend == &source) setProfileBackend(nullptr);
    NavigationUiController::instance(*this).releaseSessionViews(account, retainAccountData);
    binding->session.clear();
    ui->channelList->unregisterAccountBackend(account.id(), &source, retainAccountData);
    if (_backend == &source)
        selectPresentationBackend(nullptr);
    refreshQueueAccounts();
    refreshSidebarViews();
}

void MainWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    restoreSidebarState();
}

void MainWindow::restoreSidebarState()
{
    if (_sidebarStateRestored || !sidebarSplitter)
        return;
    _sidebarStateRestored = true;
    // QSplitter::sizes() reflects widget geometry, not the saved size hints.
    // Restore only after the first layout has assigned the actual pane sizes.
    const QByteArray state = MLOptions::instance()->value<QByteArray>(
        QStringLiteral("sidebar_splitter_state"));
    const bool restored = !state.isEmpty() && sidebarSplitter->restoreState(state);
    sidebarSplitter->setChildrenCollapsible(false);
    sidebarSplitter->setHandleWidth(0);
    const auto sizes = sidebarSplitter->sizes();
    if (!restored || sizes.size() != 2 || sizes[0] <= 0 || sizes[1] <= 1)
        sidebarSplitter->setSizes({280, std::max(360, sidebarSplitter->width() - 280)});
}

void MainWindow::selectPresentationBackend(Backend* source)
{
    if (source && !admitsNavigationBackend(*source)) return;
    _backend = source;
    refreshDestinationBar();
    if (_profileBackend != source) setProfileBackend(source);
    ui->searchButton->setEnabled(source);
    if (auto* action = mainMenu->findChild<QAction*>(QStringLiteral("sidebarUserGroupsAction")))
        action->setEnabled(source);
}

void MainWindow::setVisibleAccounts(const QStringList& ids,
                                    const QHash<QString, QString>& labels,
                                    const QString& sorting)
{
    if (ui->channelList->visibleAccountRoots() != ids)
        ui->channelList->setRootIndex(QModelIndex());
    ui->channelList->setVisibleAccountRoots(ids, labels);
    ui->channelList->setMergedConversationSorting(sorting);
    ui->teamSelectorLabel->refreshPresentation();
    refreshDestinationBar();
    applySidebarSearch();
}

void MainWindow::showStartupError(const QString& message)
{
    showServersSidebar();
    auto* dialog = new QMessageBox(QMessageBox::Warning, tr("Account settings"),
                                   message, QMessageBox::Ok, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

MainWindow::~MainWindow()
{
    // Editors can flush drafts while the child widgets are being destroyed.
    disconnect(ui->channelList->model(), nullptr, this, nullptr);
    // QObject destroys child widgets only after this destructor body returns.
    // Finalize navigation now while every thread stack and ChatArea is valid;
    // otherwise ChatArea::destroyed synchronously triggers session updates
    // against partially destroyed QStackedWidgets (startup/exit SIGSEGV).
    if (auto* navigation = findChild<NavigationUiController*>(
            QStringLiteral("navigationUiController"), Qt::FindDirectChildrenOnly))
        navigation->beginShutdown();
    for (const auto& presentation : std::as_const(_accountPresentations))
        delete presentation.subscriptions;
    _accountPresentations.clear();
}

void MainWindow::bindViewNavigation(ViewNavigationSession* session)
{
    NavigationUiController::instance(*this).bindViewSession(session);
    refreshQueueAccounts();
}

void MainWindow::unbindViewNavigation()
{
    NavigationUiController::instance(*this).unbindViewSession();
    refreshQueueAccounts();
}

void MainWindow::refreshQueueAccounts()
{
    SidebarQueueSources::Accounts sources;
    auto& navigation = NavigationUiController::instance(*this);
    for (auto* account : navigationAccounts())
        if (navigation.canPresentAccount(*account))
            sources.insert(account->id(), account);
    recentChannels->setAccounts(sources);
    applySidebarTextFilter(recentChannels);
}

void MainWindow::showFirstLogin(AccountManager& manager)
{
    showServersSidebar();
    showFirstRun(*ui->chatAreaStackedWidget, manager);
}

void MainWindow::installServersSidebar(AccountManager& manager)
{
    ui->channelList->setAccountManager(manager);
    if (!channelTabs || serversPage) return;
    const auto synchronizeCatalog = [this, &manager] {
        for (auto* account : manager.allAccounts()) {
            observeAccount(*account);
            if (account->backend() && !manager.isRetiring(account->backend()))
                synchronizeAccountSession(*account);
        }
        QStringList ids;
        QHash<QString, QString> labels;
        QString sorting = QStringLiteral("recent");
        for (const auto& view : manager.layout().views) {
            if (view.id != manager.activeViewId()) continue;
            ids = view.accountIds;
            sorting = view.directMessagesSorting;
            break;
        }
        for (const QString& id : ids) {
            const auto* record = manager.layout().account(id);
            labels.insert(id, record ? record->name : id);
        }
        auto* selected = manager.activeBackend();
        if (selected && (manager.isRetiring(selected) || !admitsNavigationBackend(*selected)))
            selected = nullptr;
        selectPresentationBackend(selected);
        setVisibleAccounts(ids, labels, sorting);
        if (auto* view = manager.viewSession(manager.activeViewId()))
            bindViewNavigation(view);
        else
            unbindViewNavigation();
    };
    connect(&manager, &AccountManager::layoutChanged, this, synchronizeCatalog);
    connect(&manager, &AccountManager::accountConnected, this, synchronizeCatalog);
    connect(&manager, &AccountManager::activeBackendChanged, this, synchronizeCatalog);
    connect(&manager, &AccountManager::activeViewChanged, this, [synchronizeCatalog, &manager] {
        synchronizeCatalog();
        manager.persistViewSessions();
    });
    synchronizeCatalog();
    serversPage = new ServersSidebarPage(manager, channelTabs);
    windowCorners->setToolbar(serversPage, serversPage->toolbar());
    refreshSidebarBackground();
    // One icon, no caption, immediately before Channels. The server manager
    // is a navigation surface, not another button in the avatar header.
    const int index = channelTabs->insertTab(0, serversPage,
        style()->standardIcon(QStyle::SP_ComputerIcon), QString());
    channelTabs->setTabToolTip(index, tr("Servers and views"));
    channelTabs->setTabWhatsThis(index, tr("Edit server settings and workspace layout"));
    connect(serversPage, &ServersSidebarPage::viewOpenRequested,
            this, &MainWindow::viewOpenRequested);
    connect(serversPage, &ServersSidebarPage::addServerRequested,
            this, &MainWindow::addServerRequested);
    connect(serversPage, &ServersSidebarPage::serverSettingsRequested,
            this, &MainWindow::serverSettingsRequested);
    connect(serversPage, &ServersSidebarPage::disconnectRequested,
            this, &MainWindow::serverDisconnectRequested);
    connect(serversPage, &ServersSidebarPage::retryRequested,
            this, &MainWindow::serverConnectRequested);
    connect(channelTabs, &QTabWidget::currentChanged, this, [this] {
        if (sidebarFilterRow)
            sidebarFilterRow->setEnabled(channelTabs->currentWidget() != serversPage);
    });
}

void MainWindow::showServersSidebar()
{
    if (channelTabs && serversPage)
        channelTabs->setCurrentWidget(serversPage);
}

void MainWindow::showChannelsSidebar()
{
    if (channelTabs && channelsPage)
        channelTabs->setCurrentWidget(channelsPage);
}

static QString infoText()
{
    QString description = QString("MatterLeast " PROJECT_VER "<br/>"
                                 "An unofficial native Mattermost client using the Qt framework.<br/>") +
R"(
<br/>
MatterLeast development and maintenance:<br/>
<a href='https://github.com/Ri0n'>Sergei Ilinykh (Ri0n)</a><br/>
<br/>
Based on Mattermost-QT by Lyubomir Filipov, Copyright 2021, 2022.<br/>
Further development of the predecessor fork by Maksim Turok.<br/>
<br/>
More information:<br/>
<a href='https://github.com/Ri0n/matterleast'>https://github.com/Ri0n/matterleast</a>
<br/>
<br/>
This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU Lesser General Public License for more details.<br/>
<br/>
You should have received a copy of the GNU Lesser General Public License
along with MatterLeast. If not, see <a href='https://www.gnu.org/licenses/'>https://www.gnu.org/licenses/</a>.<br/>
)";
    const QString buildId = qApp->property("matterleast-build-id").toString();
    if (!buildId.isEmpty()) {
        description.insert(description.indexOf(QStringLiteral("<br/>")),
                           QStringLiteral("<br/><b>Build:</b> %1")
                               .arg(buildId.toHtmlEscaped()));
    }
    return description;
}

void MainWindow::setupChannelTabs()
{
	ui->gridLayout_2->removeWidget(ui->lefttop_frame);
	ui->gridLayout_2->removeWidget(ui->channelList);
	ui->gridLayout_2->removeWidget(ui->chatAreaStackedWidget);

	channelTabs = new SidebarTabWidget(ui->centralwidget);
    setButtonZone(channelTabs, ButtonZone::Sidebar);
    setButtonZone(ui->lefttop_frame, ButtonZone::Sidebar);
	channelTabs->setObjectName(QStringLiteral("sidebarTabs"));
    followInterfaceFont(channelTabs, [this](const QFont& font) {
        channelTabs->setFont(font);
        const int extent = qMax(16, QFontMetrics(font).height() - 4);
        channelTabs->setIconSize(QSize(extent, extent));
    });
	channelTabs->setDocumentMode(true);
	channelTabs->setSizePolicy(ui->channelList->sizePolicy());

	channelsPage = new QWidget(channelTabs);
	auto* channelsLayout = new QVBoxLayout(channelsPage);
	channelsLayout->setContentsMargins(0, 0, 0, 0);
	channelsLayout->setSpacing(0);
	// The selector watches the team strip. Keep it on the Channels page
    // and destroy it before the strip, independent of profile placement.
    ui->teamSelectorLabel->setParent(channelsPage);
    ui->teamSelectorLabel->hide();
    connect(ui->channelList, &ChannelTree::teamSelectionChanged,
            this, &MainWindow::refreshChannelUnreadFilter);
	unreadFilterButton = new ThemeToolButton(channelsPage);
	unreadFilterButton->setObjectName(QStringLiteral("channelsUnreadFilterButton"));
	unreadFilterButton->setCheckable(true);
	unreadFilterButton->setAutoRaise(true);
	unreadFilterButton->setProperty(ThemeIconToolbarProperty, true);
    sizeInterfaceAction(unreadFilterButton, 20, {28, 28});
	unreadFilterButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
	unreadFilterButton->setToolTip(tr("Show unread only"));
	unreadFilterButton->setAccessibleName(tr("Show unread only"));
	unreadFilterButton->installEventFilter(this);
	refreshUnreadFilterIcon();
	QWidget* teamToolbar =
        ui->teamSelectorLabel->createTeamToolbar(channelsPage, unreadFilterButton);
    threadModeButton = new ThemeIconButton(teamToolbar);
    threadModeButton->setObjectName(QStringLiteral("channelsThreadModeButton"));
    threadModeButton->setCheckable(true);
    threadModeButton->setProperty(ThemeIconToolbarProperty, true);
    sizeInterfaceAction(threadModeButton, 20, {28, 28});
    static_cast<QHBoxLayout*>(teamToolbar->layout())->insertWidget(1, threadModeButton);
    auto* modeOption = MLOptions::instance()->optionObject<int>(CHANNEL_TREE_MODE, 0);
    connect(threadModeButton, &QPushButton::clicked, this, [modeOption] {
        modeOption->setValue((modeOption->value().toInt() + 1) % 3);
    });
    connect(modeOption, &MLOptionObject::changed, this, [this] {
        refreshThreadMode();
        if (!threadModeButton->isChecked()) ui->channelList->setThreadFilter(0, false);
        refreshChannelUnreadFilter();
    });
    connect(ui->channelList, &ChannelTree::threadRowsChanged, this, &MainWindow::applyChannelUnreadFilter);
    connect(ui->channelList, &ChannelTree::threadHistoryFailed, this, [this](bool failed) {
        if (failed)
            threadModeButton->setToolTip(tr("Thread history incomplete. Switch back to all threads to retry."));
        else
            refreshThreadMode();
    });
    refreshThreadMode();
    // The toolbar itself receives palette updates even when a button's
    // stylesheet prevents it from inheriting the new palette correctly.
    teamToolbar->setAutoFillBackground(true);
    teamToolbar->installEventFilter(this);
    channelsLayout->addWidget(teamToolbar);
    ui->channelList->setFrameShape(QFrame::NoFrame);
    channelsLayout->addWidget(ui->channelList, 1);

    // Reuse the existing Following projection inside the Activity tab. The
    // filters remain local view preferences, not new unread state.
    _unreadPage = new QWidget(channelTabs);
    _unreadPage->setObjectName(QStringLiteral("unreadSidebarPage"));
    auto* unreadLayout = new QVBoxLayout(_unreadPage);
    unreadLayout->setContentsMargins(0, 0, 0, 0);
    unreadLayout->setSpacing(0);
    auto* unreadFilterRow = new QWidget(_unreadPage);
    unreadFilterRow->setObjectName(QStringLiteral("activityFilterToolbar"));
    unreadFilterRow->setAutoFillBackground(true);
    auto* unreadFilterLayout = new QHBoxLayout(unreadFilterRow);
    unreadFilterLayout->setContentsMargins(4, 2, 3, 2);
    unreadFilterLayout->setSpacing(4);
    const auto makeActivityFilter = [unreadFilterRow](const QString& name, const QIcon& icon,
                                                     const QString& title, const QString& tooltip) {
        auto* button = new ThemeIconButton(unreadFilterRow);
        button->setObjectName(name);
        button->setIcon(icon);
        button->setProperty(ThemeIconToolbarProperty, true);
        sizeInterfaceAction(button, 20, {28, 28});
        button->setCheckable(true);
        button->setAccessibleName(title);
        button->setToolTip(title + QLatin1Char('\n') + tooltip);
        return button;
    };
    _unreadFollowingButton = makeActivityFilter(
        QStringLiteral("unreadFollowingFilter"), QIcon(),
        tr("Following"), tr("Mentions and followed threads, including read threads"));
    _unreadFollowingButton->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/message-balloon"));
    auto* directButton = makeActivityFilter(
        QStringLiteral("unreadDirectFilter"), ChannelIcons::member(),
        tr("Direct messages"), tr("Show read direct and group messages. Unread messages stay visible."));
    _unreadChannelsButton = makeActivityFilter(
        QStringLiteral("unreadChannelsFilter"), ChannelIcons::conversation(BackendChannel::publicChannel),
        tr("Channels"), tr("Unread public and private channels"));
    auto* favoritesButton = makeActivityFilter(
        QStringLiteral("unreadFavoritesFilter"), QIcon(), tr("Favorites"),
        tr("Show read and unread favorite conversations"));
    favoritesButton->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/heart-filled"));
    _unreadMutedButton = makeActivityFilter(
        QStringLiteral("unreadMutedFilter"), IconUtils::mutedIcon(*unreadFilterRow->style()),
        tr("Muted"), tr("Include muted channels"));
    auto* markActivityRead = new ThemeIconButton(unreadFilterRow);
    markActivityRead->setObjectName(QStringLiteral("markActivityReadButton"));
    markActivityRead->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/mark-all-read"));
    markActivityRead->setProperty(ThemeIconToolbarProperty, true);
    sizeInterfaceAction(markActivityRead, 20, {28, 28});
    markActivityRead->setToolTip(tr("Mark all as read"));
    markActivityRead->setAccessibleName(tr("Mark all as read"));
    markActivityRead->setEnabled(false);
    unreadFilterLayout->addWidget(markActivityRead);
    unreadFilterLayout->addSpacing(4);
    unreadFilterLayout->addWidget(_unreadFollowingButton);
    unreadFilterLayout->addWidget(directButton);
    unreadFilterLayout->addWidget(_unreadChannelsButton);
    unreadFilterLayout->addWidget(favoritesButton);
    unreadFilterLayout->addWidget(_unreadMutedButton);
    unreadFilterLayout->addStretch(1);
    unreadLayout->addWidget(unreadFilterRow);

    auto savedFilters = SidebarQueueSources::loadUnreadFilters();
    savedFilters.direct = MLOptions::instance()->value<bool>(UNREAD_VIEW_DIRECT, savedFilters.following);
    savedFilters.favorites = MLOptions::instance()->value<bool>(UNREAD_VIEW_FAVORITES, false);
    favoritesButton->setChecked(savedFilters.favorites);
    directButton->setChecked(savedFilters.showDirect());
    _unreadFollowingButton->setChecked(savedFilters.following);
    _unreadChannelsButton->setChecked(savedFilters.channels);
    _unreadMutedButton->setChecked(savedFilters.muted);

    recentChannels = new ChannelQuickList(_unreadPage);
    recentChannels->setRowsActive(false);
    recentChannels->setFrameShape(QFrame::NoFrame);
    recentChannels->setObjectName(QStringLiteral("unreadSidebarList"));
    unreadLayout->addWidget(recentChannels, 1);
    connect(recentChannels, &ChannelQuickList::unreadCountChanged, markActivityRead,
            [markActivityRead](uint32_t count) {
        markActivityRead->setEnabled(count > 0 && !markActivityRead->property(ThemeIconBusyProperty).toBool());
    });
    connect(markActivityRead, &QPushButton::clicked, this, [this, markActivityRead] {
        if (QMessageBox::question(this, tr("Mark all as read"),
                tr("Mark all unread entries in Activity for this View as read?"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        markActivityRead->setEnabled(false);
        markActivityRead->setProperty(ThemeIconBusyProperty, true);
        recentChannels->markAllRead([guard = QPointer<MainWindow>(this),
                                     button = QPointer<ThemeIconButton>(markActivityRead)](bool success) {
            if (!guard || !button) return;
            button->setProperty(ThemeIconBusyProperty, false);
            button->setEnabled(guard->recentChannels->unreadCount() > 0);
            if (!success)
                QMessageBox::warning(guard.data(), guard->tr("Mark all as read"),
                                      guard->tr("Some Activity entries could not be marked as read."));
        });
    });
    recentChannels->setUnreadFilters(savedFilters);
    applySidebarTextFilter(recentChannels);
    const auto applyUnreadFilters = [this, directButton, favoritesButton] {
        const UnreadViewFilters filters{_unreadFollowingButton->isChecked(),
                                        _unreadChannelsButton->isChecked(),
                                        _unreadMutedButton->isChecked(),
                                        directButton->isChecked(), favoritesButton->isChecked()};
        auto* options = MLOptions::instance();
        if (options->value<bool>(UNREAD_VIEW_DIRECT, filters.following) != filters.showDirect())
            options->setValue(UNREAD_VIEW_DIRECT, filters.showDirect());
        if (options->value<bool>(UNREAD_VIEW_FAVORITES, false) != filters.favorites)
            options->setValue(UNREAD_VIEW_FAVORITES, filters.favorites);
        SidebarQueueSources::saveUnreadFilters(filters);
        recentChannels->setUnreadFilters(filters);
        // Changing a source must not briefly reveal rows excluded by an
        // already-active sidebar text filter.
        applySidebarTextFilter(recentChannels);
    };
    connect(favoritesButton, &QPushButton::toggled, this, applyUnreadFilters);
    connect(directButton, &QPushButton::toggled, this, applyUnreadFilters);
    connect(_unreadFollowingButton, &QPushButton::toggled, this, applyUnreadFilters);
    connect(_unreadChannelsButton, &QPushButton::toggled, this, applyUnreadFilters);
    connect(_unreadMutedButton, &QPushButton::toggled, this, applyUnreadFilters);

    auto& pageHost = ChannelPageHost::instance(*ui->chatAreaStackedWidget);
    recentChannels->setPageHost(pageHost);

	channelTabs->addTab(channelsPage, tr("Channels"));
	channelTabs->addTab(_unreadPage, tr("Activity"));
    channelTabs->setTabToolTip(channelTabs->indexOf(_unreadPage),
                              tr("Priority activity, unread conversations and recent read conversations"));

	auto* leftSidebar = new QWidget(ui->centralwidget);
    setButtonZone(leftSidebar, ButtonZone::Sidebar);
	auto* leftLayout = new QVBoxLayout(leftSidebar);
	leftLayout->setContentsMargins(0, 0, 0, 0);
	leftLayout->setSpacing(0);

    sidebarFilterRow = new QWidget(leftSidebar);
    auto* sidebarFilterLayout = new QHBoxLayout(sidebarFilterRow);
    sidebarFilterLayout->setContentsMargins(8, 1, 8, 5);
    sidebarFilterEdit = new SidebarFilterEdit(sidebarFilterRow);
    sidebarFilterEdit->setObjectName(QStringLiteral("sidebarChannelFilter"));
    sidebarFilterEdit->setPlaceholderText(tr("Filter…"));
    sidebarFilterEdit->setAccessibleName(tr("Filter channels or contacts"));
    sidebarFilterEdit->setToolTip(sidebarFilterEdit->accessibleName());
    sidebarFilterLayout->addWidget(sidebarFilterEdit, 1);
    sidebarFilterRow->setAutoFillBackground(true);
    const auto placeFilter = [this, channelsLayout, unreadLayout] {
        auto* page = channelTabs->currentWidget();
        if (page == channelsPage || page == _unreadPage) {
            auto* layout = page == channelsPage ? channelsLayout : unreadLayout;
            if (sidebarFilterRow->parentWidget() != page) {
                layout->insertWidget(1, sidebarFilterRow);
                sidebarFilterRow->show();
            }
        }
    };
    placeFilter();
    connect(channelTabs, &QTabWidget::currentChanged, this, placeFilter);
    followInterfaceFont(sidebarFilterRow, [this, unreadFilterRow, teamToolbar](const QFont& font) {
        teamToolbar->setFixedHeight(headerToolbarHeight(font));
        sidebarFilterEdit->setFont(font);
        unreadFilterRow->setFixedHeight(headerToolbarHeight(font));
        sidebarFilterRow->setFixedHeight(conversationHeaderHeight(font) - headerToolbarHeight(font));
    });
	leftLayout->addWidget(channelTabs, 1);

#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
    // One persistent footer shared by Channels and Unread.
    // The updater belongs to the application and can discover updates before
    // the main window exists; initialize from its current state as well.
    if (auto* updater = qApp->findChild<DesktopUpdateController*>()) {
        _updateBanner = new SidebarUpdateBanner(leftSidebar);
        leftLayout->addWidget(_updateBanner);

        const auto refreshBanner = [this, updater] {
            if (!_updateBanner) return;
            using State = DesktopUpdateController::State;
            using Phase = SidebarUpdateBanner::Phase;
            const State state = updater->state();

            switch (state) {
            case State::Downloading: {
                _updateOfferVisible = true;
                const qint64 total = updater->downloadTotalBytes();
                const int percentage = total > 0
                    ? int(100 * updater->downloadedBytes() / total) : -1;
                _updateBanner->showUpdate(Phase::Downloading,
                    updater->availableVersion(), percentage, _updateRestartRequested);
                break;
            }
            case State::Preparing:
                _updateOfferVisible = true;
                _updateBanner->showUpdate(Phase::Preparing,
                    updater->availableVersion(), -1, _updateRestartRequested);
                break;
            case State::Ready:
                _updateOfferVisible = true;
                _updateBanner->showUpdate(Phase::Ready,
                    updater->availableVersion());
                if (_updateRestartRequested) {
                    _updateRestartRequested = false;
                    // Do not destroy the running app from a stateChanged()
                    // callback; wait until preparation has finished emitting.
                    QTimer::singleShot(0, updater, [updater] {
                        if (updater->canApply())
                            updater->startUpdateAndRestart();
                    });
                }
                break;
            case State::Failed:
                _updateRestartRequested = false;
                if (_updateOfferVisible) {
                    _updateBanner->showUpdate(Phase::Failed,
                        updater->availableVersion(), -1, false, updater->lastError());
                } else {
                    _updateBanner->clearUpdate();
                }
                break;
            case State::Unavailable:
            case State::Idle:
            case State::Checking:
                _updateOfferVisible = false;
                _updateRestartRequested = false;
                _updateBanner->clearUpdate();
                break;
            }
        };

        connect(_updateBanner, &SidebarUpdateBanner::activated, this,
                [this, updater, refreshBanner] {
            using State = DesktopUpdateController::State;
            if (updater->canApply()) {
                updater->startUpdateAndRestart();
            } else if (updater->state() == State::Downloading
                       || updater->state() == State::Preparing) {
                _updateRestartRequested = true;
                refreshBanner();
            } else if (updater->state() == State::Failed) {
                updater->checkNow();
            }
        });
        connect(updater, &DesktopUpdateController::stateChanged, this,
                [refreshBanner](DesktopUpdateController::State) { refreshBanner(); });
        connect(updater, &DesktopUpdateController::progressChanged, this,
                [refreshBanner](qint64, qint64) { refreshBanner(); });
        refreshBanner();
    }
#endif

    auto* destinationBar = createDestinationBar(leftSidebar);
    leftLayout->addWidget(destinationBar);
    followApplicationAppearance(this, [this] { refreshSidebarBackground(); refreshUnreadFilterIcon(); });

	sidebarSplitter = new ThinSplitter(Qt::Horizontal, ui->centralwidget);
	sidebarSplitter->setChildrenCollapsible(false);
	sidebarSplitter->setOpaqueResize(true);
	sidebarSplitter->addWidget(leftSidebar);
	sidebarSplitter->addWidget(ui->chatAreaStackedWidget);
	sidebarSplitter->setStretchFactor(0, 0);
	sidebarSplitter->setStretchFactor(1, 1);
	ui->gridLayout_2->addWidget(sidebarSplitter, 0, 0, 2, 2);
    windowCorners = WindowCorners::create(sidebarSplitter, channelTabs, ui->channelList->viewport(), destinationBar);
    windowCorners->setToolbar(channelsPage, teamToolbar);
    windowCorners->setToolbar(_unreadPage, unreadFilterRow);
	ui->gridLayout_2->setRowStretch(0, 1);
	ui->gridLayout_2->setRowStretch(1, 0);
	ui->gridLayout_2->setColumnStretch(0, 1);

	filterDelay = new QTimer(this);
    filterDelay->setSingleShot(true);
    filterDelay->setInterval(100);
    connect(sidebarFilterEdit, &QLineEdit::textChanged, this, [this] {
        filterDelay->start();
    });
    connect(filterDelay, &QTimer::timeout, this, &MainWindow::applySidebarSearch);
    connect(Shortcuts::bind(this, Shortcuts::Switch), &QShortcut::activated, this, [this] {
        focusSidebarSearch(true);
    });
    connect(Shortcuts::bind(this, Shortcuts::Direct), &QShortcut::activated,
            this, &MainWindow::openDirectMessageSearch);
    for (auto command : {Shortcuts::Previous, Shortcuts::Next, Shortcuts::PreviousUnread, Shortcuts::NextUnread}) {
        connect(Shortcuts::bind(this, command), &QShortcut::activated, this, [this, command] {
            showChannelsSidebar();
            const bool previous = command == Shortcuts::Previous || command == Shortcuts::PreviousUnread;
            ui->channelList->stepConversation(previous ? -1 : 1,
                command == Shortcuts::PreviousUnread || command == Shortcuts::NextUnread);
        });
    }
	connect(unreadFilterButton, &QToolButton::toggled, this, [this] {
		refreshUnreadFilterIcon();
		refreshChannelUnreadFilter();
	});

    auto* ignoreFilteringOption = MLOptions::instance()->optionObject<bool>(
        UNREAD_MODE_IGNORE_WHILE_FILTERING,
        UNREAD_MODE_IGNORE_WHILE_FILTERING_DEFAULT);
    connect(ui->channelList, &ChannelTree::categoryPresentationChanged, this, &MainWindow::refreshChannelUnreadFilter);
    connect(ignoreFilteringOption, &MLOptionObject::changed, this,
            [this](const QVariant&) { refreshChannelUnreadFilter(); });

    connect(recentChannels, &ChannelQuickList::conversationAttentionReactivated,
            this, [this](const QString& channelId, Backend* owner) {
        ChatArea* active = ui->channelList->getCurrentPage();
        if (active && !active->isThread && active->session() == owner
            && active->getChannel().id == channelId)
            active->flashVisibleAttention();
    });
    connect(recentChannels, &ChannelQuickList::unreadCountChanged, this,
            [this](uint32_t count) {
        const int index = channelTabs->indexOf(_unreadPage);
        if (index < 0) return;
        channelTabs->setTabText(index, count == 0 ? tr("Activity")
            : tr("Activity") + QStringLiteral(" (%1)").arg(count));
        channelTabs->setTabToolTip(index, count == 0
            ? tr("Priority activity, unread conversations and recent read conversations")
            : tr("%1 unread conversation(s) or thread(s)").arg(count));
    });
    connect(recentChannels, &ChannelQuickList::attentionCountChanged, this,
            [this](uint32_t count) { setNotificationsCountVisualization(count); });

	connect(channelTabs, &QTabWidget::currentChanged, this, [this](int index) {
		QWidget* currentPage = channelTabs->widget(index);
        if (currentPage != channelsPage && ui->channelList->threadTreesEnabled())
            ui->channelList->pauseHistory();
        if (recentChannels) recentChannels->setRowsActive(currentPage == _unreadPage);
        if (recentChannels && currentPage != _unreadPage) {
            recentChannels->resetHistory();
            recentChannels->releaseSelectionRetention();
        }
		if (currentPage != channelsPage && !retainedUnreadFilterChannelId.isEmpty()) {
			retainedUnreadFilterChannelId.clear();
			refreshChannelUnreadFilter();
		}
		applySidebarSearch();
	});
}

void MainWindow::focusSidebarSearch(bool channels)
{
    if (channels) showChannelsSidebar();
    if (!sidebarFilterEdit || !sidebarFilterEdit->isEnabled()) return;
    sidebarFilterEdit->setFocus(Qt::ShortcutFocusReason);
    sidebarFilterEdit->selectAll();
}

void MainWindow::clearSidebarSearch()
{
    if (!sidebarFilterEdit || sidebarFilterEdit->text().isEmpty()) return;
    sidebarFilterEdit->clear();
    filterDelay->stop();
    applySidebarSearch();
}

void MainWindow::openSidebarResult(SidebarTreeView* tree, const QModelIndex& index, bool newTab)
{
    if (tree == ui->channelList && SidebarItem::isCategory(index.data(SidebarItem::KindRole).toInt())) {
        ui->channelList->toggleBranch(index);
        return;
    }
    auto* item = tree->itemFromIndex(index);
    if (!item) return;
    const QPersistentModelIndex target(index);
    const bool opened = tree == recentChannels
        ? (newTab ? recentChannels->openItemInTab(item) : recentChannels->activateItem(item))
        : tree == ui->channelList && (newTab ? ui->channelList->openItemInTab(item)
                                             : ui->channelList->activateChannelItem(item));
    if (!opened) return;
    // Update unread retention before clearing the filter can hide the row.
    if (!newTab && target.isValid()) {
        auto* row = tree->itemFromIndex(target);
        if (tree == recentChannels)
            tree->setCurrentItem(row);
        else
            ui->channelList->projectSelection(row);
    }
    tree->clearHighlight();
    clearSidebarSearch();
    if (!newTab && tree == ui->channelList && !target.isValid())
        ui->channelList->projectOpenConversation();
}

bool MainWindow::handleSidebarSearchKey(QWidget* target, QKeyEvent* key)
{
    const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
    if (!sidebarFilterEdit || !target
        || (key->modifiers() != Qt::NoModifier && !(enter && key->modifiers() == Qt::KeypadModifier))
        || (target != sidebarFilterEdit && target != ui->channelList && target != recentChannels))
        return false;
    SidebarTreeView* tree = channelTabs->currentWidget() == channelsPage
        ? static_cast<SidebarTreeView*>(ui->channelList) : recentChannels;
    if (!tree || !tree->isVisible()) return false;
    const bool editing = target == sidebarFilterEdit;
    const bool escape = key->key() == Qt::Key_Escape;
    const bool up = key->key() == Qt::Key_Up;
    if (!escape && !up && !enter && key->key() != Qt::Key_Down) return false;
    if (!editing && target != tree) return false;
    const bool openHighlight = !editing && (enter || escape) && tree->highlightedIndex().isValid();
    if (sidebarFilterEdit->text().isEmpty() && !openHighlight && !(editing && escape)) return false;
    if (key->type() == QEvent::ShortcutOverride || (escape && key->isAutoRepeat())) return true;
    if (!editing && escape) {
        if (sidebarFilterEdit->text().isEmpty()) tree->clearHighlight();
        else clearSidebarSearch();
        return true;
    }
    if (filterDelay->isActive()) {
        filterDelay->stop();
        applySidebarSearch();
    }
    if (escape) {
        tree->setFocus(Qt::ShortcutFocusReason);
    } else if (enter) {
        if (key->isAutoRepeat()) return true;
        const auto index = tree->highlightedIndex();
        if (index.isValid()) openSidebarResult(tree, index, false);
        else if (editing && tree == ui->channelList && !sidebarFilterEdit->text().trimmed().isEmpty()
                 && ui->channelList->stepConversation(1, false, true))
            clearSidebarSearch();
    } else {
        tree->moveHighlight(up ? -1 : 1);
    }
    return true;
}

void MainWindow::applySidebarSearch()
{
    ui->channelList->clearHighlight();
    if (recentChannels) recentChannels->clearHighlight();
    // A text filter never changes the Activity catalog. Only the visible
    // Channels tab needs to search the complete cached conversation directory.
    applySidebarTextFilter(recentChannels);
    if (channelTabs && channelTabs->currentWidget() == channelsPage) {
        ui->channelList->setConversationSearchTerm(sidebarFilterEdit->text());
        refreshChannelUnreadFilter();
    }
    if (!sidebarFilterEdit->text().trimmed().isEmpty()) {
        if (channelTabs->currentWidget() == channelsPage)
            ui->channelList->moveHighlight();
        else if (channelTabs->currentWidget() == _unreadPage)
            recentChannels->moveHighlight();
    }
}

void MainWindow::refreshSidebarViews()
{
    // Activity owns its subscriptions to account/queue changes.
    applySidebarTextFilter(recentChannels);
    refreshChannelUnreadFilter();
}

void MainWindow::applySidebarTextFilter(SidebarTreeView* tree) const
{
	if (!tree) {
		return;
	}

	const QString term = sidebarFilterEdit ? sidebarFilterEdit->text().trimmed() : QString();
	tree->setFlatTextFilter(term);
}

void MainWindow::refreshThreadMode()
{
    const int mode = MLOptions::instance()->value<int>(CHANNEL_TREE_MODE, 0);
    threadModeButton->setChecked(mode != 0);
    threadModeButton->setProperty(ThemeIconResourceProperty, mode == 2
        ? QStringLiteral(":/icons/message-balloon-unread") : QStringLiteral(":/icons/message-balloon"));
    const auto label = mode == 0 ? tr("Threads hidden. Show all threads")
        : mode == 1 ? tr("All threads. Show unread threads") : tr("Unread threads. Hide threads");
    threadModeButton->setToolTip(label);
    threadModeButton->setAccessibleName(label);
    threadModeButton->update();
}

void MainWindow::refreshChannelUnreadFilter()
{
    applyChannelUnreadFilter({}, {});
}

void MainWindow::applyChannelUnreadFilter(const QString& changedAccount, const QString& changedChannel)
{
    if (!ui || !ui->channelList || !unreadFilterButton) return;
    if (channelTabs && channelsPage && channelTabs->currentWidget() != channelsPage)
        return; // Apply the latest filter once when Channels becomes visible.

    const bool unreadOnly = unreadFilterButton->isChecked();
    auto* options = MLOptions::instance();
    const QString filterText = sidebarFilterEdit ? sidebarFilterEdit->text().trimmed() : QString();
    const bool textFilterActive = !filterText.isEmpty();
    const bool ignoreWhileFiltering = options->value<bool>(
        UNREAD_MODE_IGNORE_WHILE_FILTERING, UNREAD_MODE_IGNORE_WHILE_FILTERING_DEFAULT);
    const bool unreadGateActive = SidebarUnreadPolicy::unreadGateActive(
        unreadOnly, textFilterActive, ignoreWhileFiltering);
    if (changedChannel.isEmpty() && threadModeButton && threadModeButton->isChecked())
        ui->channelList->setThreadFilter(options->value<int>(CHANNEL_TREE_MODE, 0), unreadGateActive);
    const bool anyFilterActive = SidebarUnreadPolicy::anyFilterActive(
        unreadOnly, textFilterActive, ignoreWhileFiltering);

    if (!unreadOnly) {
        retainedUnreadFilterChannelId.clear();
        retainedUnreadFilterAccountId.clear();
    }
    const bool channelsTabVisible = channelTabs && channelsPage
        && channelTabs->currentWidget() == channelsPage;
    auto* tree = ui->channelList;
    struct FilterContext {
        Storage* storage = nullptr;
        ConversationsManager* conversations = nullptr;
    };
    const auto resolve = [tree](const QString& id) -> FilterContext {
        if (auto* account = tree->accountForId(id))
            return {account->storage(), &account->conversations()};
        return {};
    };
    const bool showThreads = tree->threadTreesEnabled();
    const auto filterChannel = [&](SidebarTreeNode* row, const FilterContext& context,
                                   bool directMessages) {
        const QString channelId = row->data(SidebarItem::IdRole).toString();
        const QString accountId = row->data(SidebarItem::AccountIdRole).toString();
        const auto* channel = context.storage->getChannelById(channelId);
        auto& sidebar = *context.conversations;
        bool matchesText = !textFilterActive
            || row->text().contains(filterText, Qt::CaseInsensitive);
        if (channel && channel->type == BackendChannel::directChannel && textFilterActive) {
            if (const auto* user = context.storage->getUserById(channel->name)) {
                matchesText = matchesText
                    || user->getDisplayName(false).contains(filterText, Qt::CaseInsensitive)
                    || user->username.contains(filterText, Qt::CaseInsensitive)
                    || user->email.contains(filterText, Qt::CaseInsensitive);
            }
        }
        const bool retained = channelsTabVisible && channelId == retainedUnreadFilterChannelId
            && accountId == retainedUnreadFilterAccountId;
        const bool threadParent = showThreads && (tree->hasUnreadThread(accountId, channelId)
            || tree->retainedThreadParent(accountId, channelId));
        const bool matchesUnread = !unreadGateActive || threadParent || (channel
            && !sidebar.isChannelMuted(*channel)
            && (sidebar.isChannelUnread(*channel) || retained));
        const bool excluded = directMessages && textFilterActive
            && row->data(SidebarItem::ConversationSearchExcludedRole).toBool();
        const auto* category = row->parentNode();
        const bool collapsedGate = !textFilterActive && tree->categoryShowsUnread(category)
            && tree->categoryIsCollapsed(category);
        const bool visible = matchesText && matchesUnread && !excluded
            && (!collapsedGate || threadParent || (channel && sidebar.isChannelUnread(*channel)));
        tree->setNodeHidden(row, !visible);
        return visible;
    };

    const auto filterShared = [&](SidebarTreeNode* root) {
        bool visible = false;
        for (int j = 0; j < root->childCount(); ++j) {
            auto* row = root->childNode(j);
            const auto context = resolve(row->data(SidebarItem::AccountIdRole).toString());
            if (context.storage && context.conversations)
                visible = filterChannel(row, context, true) || visible;
            else
                tree->setNodeHidden(row, true);
        }
        tree->setNodeHidden(root, anyFilterActive && !visible);
    };

    if (!changedChannel.isEmpty()) {
        // Activity updates already patch unread roles by account and channel.
        // Only visibility gates can require additional work in the view.
        if (!tree->accountVisible(changedAccount)
            || (!anyFilterActive && !options->value<bool>(SHOW_UNREAD_IN_COLLAPSED, false)))
            return;
        const auto context = resolve(changedAccount);
        if (!context.storage || !context.conversations)
            return;
        const auto rows = tree->sidebarModel()->channelRows().value({changedAccount, changedChannel});
        for (auto* row : rows) {
            auto* parent = row->parentNode();
            if (!parent || parent->data(SidebarItem::KindRole).toInt() == SidebarItem::SharedConversations)
                continue;
            const bool direct = parent->data(SidebarItem::CategoryTypeRole).toString()
                == QLatin1String("direct_messages");
            const bool wasVisible = !tree->isNodeHidden(row);
            const bool visible = filterChannel(row, context, direct);
            if (!anyFilterActive || wasVisible == visible)
                continue;
            // Stop as soon as an ancestor keeps its visibility. Siblings
            // retain their filter results, including virtual destinations.
            for (; parent; parent = parent->parentNode()) {
                if (parent->data(SidebarItem::KindRole).toInt() == SidebarItem::Team
                    && !tree->teamRootVisible(changedAccount, parent->data(SidebarItem::TeamIdRole).toString()))
                    break;
                const auto parentIndex = tree->indexFromItem(parent);
                bool hide = !visible;
                for (int i = 0; hide && i < parent->childCount(); ++i)
                    hide = tree->isRowHidden(i, parentIndex);
                if (tree->isNodeHidden(parent) == hide)
                    break;
                tree->setNodeHidden(parent, hide);
            }
        }
        // A DM can displace another row at the merged directory limit.
        const auto* channel = context.storage->getChannelById(changedChannel);
        if (anyFilterActive && tree->visibleAccountRoots().size() > 1 && channel
            && (channel->type == BackendChannel::directChannel || channel->type == BackendChannel::groupChannel)) {
            for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                auto* root = tree->topLevelItem(i);
                if (root->data(SidebarItem::KindRole).toInt() == SidebarItem::SharedConversations)
                    filterShared(root);
            }
        }
        return;
    }

    const auto filterTeam = [&](SidebarTreeNode* team) {
        const QString accountId = team->data(SidebarItem::AccountIdRole).toString();
        const auto context = resolve(accountId);
        if (!context.storage || !context.conversations || !tree->accountVisible(accountId)) {
            tree->setNodeHidden(team, true);
            return false;
        }
        auto& sidebar = *context.conversations;
        bool hasVisibleRows = false;
        for (int i = 0; i < team->childCount(); ++i) {
            auto* row = team->childNode(i);
            const int kind = row->data(SidebarItem::KindRole).toInt();
            if (kind == SidebarItem::VirtualDestination) {
                // Direct team destinations have permanent buttons outside the filter.
                tree->setNodeHidden(row, true);
                continue;
            }
            if (kind != SidebarItem::Category) continue;
            const auto* state = sidebar.teamState(row->data(SidebarItem::TeamIdRole).toString());
            const auto* category = state
                ? state->category(row->data(SidebarItem::IdRole).toString()) : nullptr;
            const bool direct = category && category->type == QStringLiteral("direct_messages");
            const bool channels = category && category->type == QStringLiteral("channels");
            row->setData(SidebarItem::CategoryActionRole, direct || channels);
            row->setData(Qt::ToolTipRole, direct ? tr("Start conversation")
                : (channels ? tr("Browse public channels") : QString()));
            bool visibleChannels = false;
            for (int j = 0; j < row->childCount(); ++j) {
                auto* child = row->childNode(j);
                if (child->data(SidebarItem::KindRole).toInt() == SidebarItem::VirtualDestination) {
                    const bool visible = SidebarUnreadPolicy::virtualDestinationVisible(
                        textFilterActive, child->text().contains(filterText, Qt::CaseInsensitive));
                    tree->setNodeHidden(child, !visible);
                    visibleChannels = visibleChannels || visible;
                } else {
                    visibleChannels = filterChannel(child, context, direct) || visibleChannels;
                }
            }
            tree->setNodeHidden(row, anyFilterActive && !visibleChannels);
            hasVisibleRows = hasVisibleRows || visibleChannels;
        }
        const bool selected = tree->teamRootVisible(accountId, team->data(SidebarItem::TeamIdRole).toString());
        tree->setNodeHidden(team, !selected || (anyFilterActive && !hasVisibleRows));
        return selected && hasVisibleRows;
    };

    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto* root = tree->topLevelItem(i);
        const int kind = root->data(SidebarItem::KindRole).toInt();
        if (kind == SidebarItem::Team) {
            filterTeam(root);
        } else if (kind == SidebarItem::AccountRoot) {
            bool visible = false;
            for (int j = 0; j < root->childCount(); ++j)
                visible = filterTeam(root->childNode(j)) || visible;
            tree->setNodeHidden(root, anyFilterActive && !visible);
        } else if (kind == SidebarItem::SharedConversations) {
            filterShared(root);
        }
    }
}

void MainWindow::showCollectionPage(PostCollectionView* page)
{
    if (!page || !ui || !ui->chatAreaStackedWidget) {
        return;
    }
    if (ChatArea* current = ui->channelList->getCurrentPage()) {
        current->onDeactivate();
    }
    if (ui->chatAreaStackedWidget->indexOf(page) < 0) {
        ui->chatAreaStackedWidget->addWidget(page);
    }
    NavigationUiController::instance(*this).presentCollection(page);
}

void MainWindow::openMessageSearch()
{
    openMessageSearchInChannel(QString());
}

void MainWindow::openMessageSearchInChannel(const QString& channelId)
{
    if (!backendOrNull()) return;
    openMessageSearchForBackend(backendInstance(), channelId);
}

PostCollectionView* MainWindow::searchPageForAccount(Account& account)
{
    if (!searchMessagesPage || searchMessagesPage->account() != &account) {
        searchMessagesPage = nullptr;
        for (auto* page : ui->chatAreaStackedWidget->findChildren<PostCollectionView*>(
                QString(), Qt::FindDirectChildrenOnly)) {
            if (page->account() == &account
                && page->viewMode() == PostCollectionView::Mode::Search) {
                searchMessagesPage = page;
                break;
            }
        }
    }
    if (!searchMessagesPage) {
        searchMessagesPage = new PostCollectionView(
            account, PostCollectionView::Mode::Search, ui->chatAreaStackedWidget);
    }
    return searchMessagesPage;
}

void MainWindow::openMessageSearchForBackend(Backend& source, const QString& channelId,
                                            const QString& hashtag)
{
    auto* account = navigationAccount(ui->channelList->accountIdForBackend(&source));
    if (!account || !NavigationUiController::instance(*this).canPresentBackend(source)) return;
    searchPageForAccount(*account);

    const bool scopedSearch = !channelId.isEmpty();
    auto* active = ui->channelList->getCurrentPage();
    BackendChannel* channel = scopedSearch
        ? source.getStorage().getChannelById(channelId)
        : active && active->account()->storage() == &source.getStorage()
            ? &active->getChannel() : nullptr;

    QString preferredTeamId;
    QString presetTerms;
    if (channel) {
        preferredTeamId = ui->channelList->teamContextFor(*channel);
        if (scopedSearch) {
            presetTerms = ConversationReference::searchTerms(*channel);
        }
    }

    // Search is a transient destination, not the selected sidebar channel. Clear
    // currentItem so clicking the previously active channel will always navigate
    // back even though its tree row did not otherwise change.
    ui->channelList->setCurrentItem(nullptr);
    showCollectionPage(searchMessagesPage);
    searchMessagesPage->activateSearch(preferredTeamId,
        hashtag.isEmpty() ? presetTerms : hashtag, !hashtag.isEmpty());
}

void MainWindow::openDirectMessageSearch()
{
    if (auto* source = backendOrNull())
        if (auto* account = navigationAccountForBackend(*source))
            UserSearchDialog::showConversationPicker(*account, this);
}

void MainWindow::createMenu()
{
    mainMenu = new QMenu(ui->toolButton);
    mainMenu->setObjectName(QStringLiteral("sidebarMainMenu"));

    QAction* groupsAction = mainMenu->addAction(tr("User groups…"), [this] {
        auto* session = backendOrNull();
        auto* account = session ? navigationAccountForBackend(*session) : nullptr;
        if (!account) return;
        auto* dialog = new UserGroupsDialog(*account, this);
        dialog->show();
    });
    groupsAction->setObjectName(QStringLiteral("sidebarUserGroupsAction"));
    IconUtils::setMenuActionIcon(*groupsAction,
                                 QStringLiteral(":/icons/members"));

    QAction* settingsAction = mainMenu->addAction(tr("Settings"), [this] {
        auto* settingsWindow = new SettingsWindow(this,
            notificationManager && notificationManager->supportsMessageSoundControl(), navigationAccounts());
		settingsWindow->setAttribute(Qt::WA_DeleteOnClose);
		connect(settingsWindow, &QDialog::accepted, settingsWindow,
		        [settingsWindow] { settingsWindow->applyNewSettings(); });
        settingsWindow->show();
    });
    connect(Shortcuts::bind(this, Shortcuts::Preferences), &QShortcut::activated,
            settingsAction, &QAction::trigger);
    settingsAction->setObjectName(QStringLiteral("sidebarSettingsAction"));
    IconUtils::setMenuActionIcon(*settingsAction,
                                 QStringLiteral(":/icons/menu-settings"));

    QMenu* helpMenu = mainMenu->addMenu(tr("Help"));
    helpMenu->setObjectName(QStringLiteral("sidebarHelpMenu"));
    IconUtils::setMenuActionIcon(*helpMenu->menuAction(),
                                 QStringLiteral(":/icons/menu-help"));
    auto* keys = helpMenu->addAction(Shortcuts::title(Shortcuts::commands[Shortcuts::Help].title),
                                     [this] { Shortcuts::showHelp(this); });
    IconUtils::setMenuActionIcon(*keys, QStringLiteral(":/icons/menu-help"));
    connect(Shortcuts::bind(this, Shortcuts::Help), &QShortcut::activated, keys, &QAction::trigger);
#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
    if (auto* updater = qApp->findChild<DesktopUpdateController*>()) {
        QAction* restart = helpMenu->addAction(tr("Update and restart"),
            updater, &DesktopUpdateController::startUpdateAndRestart);
        restart->setEnabled(updater->canApply());
        restart->setObjectName(QStringLiteral("sidebarUpdateRestartAction"));
        IconUtils::setMenuActionIcon(*restart,
                                     QStringLiteral(":/icons/refresh"));

        // Opening Help -> Check for updates is a read-only view of the
        // existing controller. The automatic check never creates or shows a
        // window and opening this dialog never starts a second network request.
        auto* statusDialog = new QDialog(this);
        statusDialog->setWindowTitle(tr("MatterLeast updates"));
        statusDialog->setAttribute(Qt::WA_QuitOnClose, false);
        statusDialog->setWindowModality(Qt::NonModal);
        statusDialog->setMinimumWidth(400);

        auto* layout = new QVBoxLayout(statusDialog);
        auto* channelLabel = new QLabel(statusDialog);
        layout->addWidget(channelLabel);
        auto* sourceLabel = new QLabel(statusDialog);
        sourceLabel->setWordWrap(true);
        sourceLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(sourceLabel);
        auto* statusLabel = new QLabel(statusDialog);
        statusLabel->setWordWrap(true);
        layout->addWidget(statusLabel);
        auto* lastCheckedLabel = new QLabel(statusDialog);
        lastCheckedLabel->setWordWrap(true);
        layout->addWidget(lastCheckedLabel);
        auto* resultLabel = new QLabel(statusDialog);
        resultLabel->setWordWrap(true);
        layout->addWidget(resultLabel);

        auto* bar = new QProgressBar(statusDialog);
        bar->setTextVisible(true);
        layout->addWidget(bar);
        auto* buttons = new QHBoxLayout();
        layout->addLayout(buttons);
        auto* checkButton = new QPushButton(tr("Check now"), statusDialog);
        buttons->addWidget(checkButton);
        auto* applyButton = new QPushButton(tr("Update and restart"), statusDialog);
        buttons->addWidget(applyButton);
        buttons->addStretch();
        auto* closeButton = new QPushButton(tr("Close"), statusDialog);
        buttons->addWidget(closeButton);
        connect(closeButton, &QPushButton::clicked, statusDialog, &QDialog::hide);
        connect(checkButton, &QPushButton::clicked, updater,
                &DesktopUpdateController::checkNow);
        connect(applyButton, &QPushButton::clicked, updater,
                &DesktopUpdateController::startUpdateAndRestart);
        statusDialog->hide();

        const auto refresh = [this, updater, restart, channelLabel, sourceLabel,
                              statusLabel, lastCheckedLabel, resultLabel,
                              bar, checkButton, applyButton] {
            const auto state = updater->state();
            const bool busy = updater->isBusy();
            const bool available = state != DesktopUpdateController::State::Unavailable;
            const QString buildId = qApp->property("matterleast-build-id").toString();
            channelLabel->setText(
                tr("Installed: %1%2\nChannel: %3")
                    .arg(QCoreApplication::applicationVersion(),
                         buildId.isEmpty() ? QString()
                            : QStringLiteral(" (%1)").arg(buildId),
                         updater->checkChannel()));
            const auto activeChannel = updater->checkChannel() == QLatin1String("nightly")
                ? Mattermost::UpdateChannel::Nightly : Mattermost::UpdateChannel::Stable;
            sourceLabel->setText(tr("Manifest: %1").arg(
                Mattermost::updateManifestUrl(activeChannel)));

            QString status;
            switch (state) {
            case DesktopUpdateController::State::Unavailable:
                status = tr("Updates are unavailable for this installation.");
                break;
            case DesktopUpdateController::State::Idle:
                status = tr("Not checking for updates.");
                break;
            case DesktopUpdateController::State::Checking:
                status = tr("Checking for updates...");
                break;
            case DesktopUpdateController::State::Downloading:
                status = tr("Downloading update %1...").arg(updater->availableVersion());
                break;
            case DesktopUpdateController::State::Preparing:
                status = tr("Verifying and preparing %1...").arg(updater->availableVersion());
                break;
            case DesktopUpdateController::State::Ready:
                status = tr("Version %1 is ready to install.").arg(updater->availableVersion());
                break;
            case DesktopUpdateController::State::Failed:
                status = tr("The previous update operation failed.");
                break;
            }
            statusLabel->setText(status);

            const QDateTime checked = updater->lastCheckTime();
            lastCheckedLabel->setText(checked.isValid()
                ? tr("Last checked: %1").arg(QLocale().toString(
                    checked.toLocalTime(), QLocale::ShortFormat))
                : tr("Last checked: never"));
            const QString result = updater->lastCheckResult();
            resultLabel->setText(result.isEmpty()
                ? tr("No previous check result.") : result);

            bar->setVisible(busy);
            if (state == DesktopUpdateController::State::Downloading
                && updater->downloadTotalBytes() > 0) {
                bar->setRange(0, 100);
                bar->setValue(int(100 * updater->downloadedBytes()
                                   / updater->downloadTotalBytes()));
                bar->setFormat(tr("%p% (%1 / %2 MB)")
                    .arg(updater->downloadedBytes() / (1024 * 1024))
                    .arg(updater->downloadTotalBytes() / (1024 * 1024)));
            } else if (busy) {
                bar->setRange(0, 0);
            }
            checkButton->setEnabled(available && !busy);
            applyButton->setVisible(updater->canApply());
            applyButton->setEnabled(updater->canApply());
            restart->setEnabled(updater->canApply());
        };

        QAction* checkUpdatesAction = helpMenu->addAction(
            tr("Check for updates"), this, [statusDialog, refresh] {
                refresh(); // Snapshot of any background work already underway.
                statusDialog->show();
                statusDialog->raise();
                statusDialog->activateWindow();
            });
        checkUpdatesAction->setObjectName(
            QStringLiteral("sidebarCheckUpdatesAction"));
        IconUtils::setMenuActionIcon(*checkUpdatesAction,
                                     QStringLiteral(":/icons/refresh"));
        connect(updater, &DesktopUpdateController::stateChanged, this,
            [refresh](DesktopUpdateController::State) { refresh(); });
        connect(updater, &DesktopUpdateController::progressChanged, this,
            [refresh](qint64, qint64) { refresh(); });
        connect(updater, &DesktopUpdateController::checkHistoryChanged, this,
            refresh);
        connect(MLOptions::instance()->optionObject(
                    QStringLiteral("updates/channel"), QStringLiteral("stable")),
                &MLOptionObject::changed, this,
                [refresh](const QVariant&) { refresh(); });
    }
#endif
    QAction* aboutMatterLeastAction = helpMenu->addAction(tr("About MatterLeast"), [this] {
		auto* msgBox = new QMessageBox(QMessageBox::Information,
		                               tr("About MatterLeast"), infoText());
		msgBox->setIconPixmap(windowIcon().pixmap(QSize(64, 64)));
		msgBox->setTextFormat(Qt::RichText);
		msgBox->setStandardButtons(QMessageBox::Ok);
		msgBox->setDefaultButton(QMessageBox::Ok);
        msgBox->open();
    });
    aboutMatterLeastAction->setObjectName(
        QStringLiteral("sidebarAboutMatterLeastAction"));
    IconUtils::setMenuActionIcon(*aboutMatterLeastAction,
                                 QStringLiteral(":/icons/menu-info"));

    QAction* aboutQtAction = helpMenu->addAction(tr("About Qt"), [this] {
        QMessageBox::aboutQt(this, tr("About Qt"));
    });
    aboutQtAction->setObjectName(QStringLiteral("sidebarAboutQtAction"));
    IconUtils::setMenuActionIcon(*aboutQtAction,
                                 QStringLiteral(":/icons/menu-info"));

    auto* quitSeparator = mainMenu->addSeparator();
    DesktopPlugins::installHeaderMenu(*mainMenu, {
        {QStringLiteral("location"), QStringLiteral("sidebar")}
    }, quitSeparator);
    QAction* quitAction = mainMenu->addAction(tr("Quit"), qApp, &QApplication::quit);
    quitAction->setObjectName(QStringLiteral("sidebarQuitAction"));
    IconUtils::setMenuActionIcon(*quitAction,
                                 QStringLiteral(":/icons/menu-power"));
    const auto updateQuit = [quitAction] { quitAction->setShortcut(Shortcuts::sequence(Shortcuts::Quit)); };
    updateQuit();
    connect(Shortcuts::option(Shortcuts::Quit), &MLOptionObject::changed, quitAction, updateQuit);
    quitAction->setShortcutContext(Qt::ApplicationShortcut);
    quitAction->setMenuRole(QAction::QuitRole);
    addAction(quitAction);

    ui->toolButton->setMenu(mainMenu);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == ui->lefttop_frame && event->type() == QEvent::Paint && !ui->statusLabel->isHidden()
        && MLOptions::instance()->value<bool>(TOP_RIGHT_TOOLBAR, false)) {
        const auto group = ui->statusLabel->geometry().united(ui->usericon_label->geometry());
        QPainter painter(ui->lefttop_frame);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui->lefttop_frame->palette().brush(QPalette::Base));
        painter.drawRoundedRect(group.adjusted(-2, -1, 2, 1), 9, 9);
    }
    if (event && (event->type() == QEvent::PaletteChange
                  || event->type() == QEvent::ApplicationPaletteChange
                  || event->type() == QEvent::StyleChange)) {
        if (watched == ui->lefttop_frame) {
            refreshSidebarHeaderIcons();
        } else if (unreadFilterButton
                   && (watched == unreadFilterButton
                       || watched == unreadFilterButton->parentWidget())) {
            // Follow the same toolbar palette event that updates the plus icon
            // buttons; the filter's own stylesheet may keep stale colors.
            QTimer::singleShot(0, this, [this] { refreshUnreadFilterIcon(); });
        }
	}
	return QMainWindow::eventFilter(watched, event);
}

void MainWindow::refreshSidebarHeaderIcons()
{
    const QColor tint = ui->lefttop_frame->palette().color(QPalette::ButtonText);
    ui->toolButton->setIcon(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/burger"), tint));
    ui->searchButton->setIcon(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/search"), tint));
}

void MainWindow::refreshUnreadFilterIcon()
{
	if (!unreadFilterButton) {
		return;
	}

    // Compass icon-filter-variant (F0236), the same glyph as the official
    // Mattermost client. Never depend on theme icons or private-use fonts:
    // Windows has neither and used to fall back to an information icon.
    // Use the same toolbar palette as the adjacent team actions.
    const QWidget* toolbar = unreadFilterButton->parentWidget();
    const QPalette palette = toolbar ? toolbar->palette()
                                     : QApplication::palette();
    // Match the explicit checked background instead of relying on native
    // styles to choose a contrasting foreground for a pre-tinted icon.
    const QColor color = unreadFilterButton->isChecked()
        ? (selectionColors().sidebarButtons.activeText.isValid() ? selectionColors().sidebarButtons.activeText : palette.color(QPalette::HighlightedText))
        : palette.color(QPalette::ButtonText);
    unreadFilterButton->setIcon(IconUtils::tintedSymbolicIcon(
        QStringLiteral(":/icons/filter-variant"), color));
	unreadFilterButton->setToolTip(unreadFilterButton->isChecked()
		? tr("Show all channels")
		: tr("Show unread only"));
}

void MainWindow::moveEvent(QMoveEvent*)
{
	ChatArea* currentPage = ui->channelList->getCurrentPage();
	if (currentPage) {
		currentPage->onMove(pos());
	}
}

void MainWindow::dragMoveEvent(QDragMoveEvent*)
{
	qDebug() << "dragMove" << mapToGlobal(pos());
}

void MainWindow::changeEvent(QEvent* event)
{
	QWidget::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange
                  || event->type() == QEvent::ApplicationPaletteChange
                  || event->type() == QEvent::StyleChange)) {
        // Refresh after Qt finishes propagating the new palette to child
        // buttons. IconUtils produces tinted QPixmaps, not live SVG icons.
        QTimer::singleShot(0, this, [this] {
            refreshSidebarHeaderIcons();
            refreshSidebarBackground();
            refreshUnreadFilterIcon();
            // The mute glyph is supplied by the current Qt style, just like
            // the sidebar row indicator. Re-resolve it on style changes.
            if (_unreadMutedButton)
                _unreadMutedButton->setIcon(
                    IconUtils::mutedIcon(*_unreadMutedButton->style()));
        });
    }
	if (event->type() == QEvent::ActivationChange) {
		if (isActiveWindow()) {
            // A docked thread and the central chat may both have visible
            // timelines. Hidden tabs and detached windows do not belong to
            // this activation and must not be materialized or touched.
            for (ChatArea* area : findChildren<ChatArea*>()) {
                if (area && area->window() == this && area->isVisible()) {
                    area->onMainWindowActivate();
                }
            }
		}
	} else {
		qDebug() << event->type();
	}
}

void MainWindow::closeEvent(QCloseEvent* event)
{
	qDebug() << "closeEvent";

	if (trayIcon.isVisible()) {
		hide();
		event->ignore();
	}
}

void MainWindow::setNotificationsCountVisualization(uint32_t notificationsCount)
{
    const QString productName = qApp->applicationDisplayName();
    setWindowTitle(notificationsCount == 0
        ? productName
        : QStringLiteral("(%1) %2").arg(notificationsCount).arg(productName));
}

void MainWindow::saveState()
{
	NavigationUiController::instance(*this).saveSession();
	LOG_DEBUG("MainWindow saveState");
	auto* options = MLOptions::instance();
    options->setValue(QStringLiteral("geometry"), saveGeometry());
    if (sidebarSplitter && sidebarSplitter->isVisible()) {
        const auto sizes = sidebarSplitter->sizes();
        if (sizes.size() == 2 && sizes[0] > 0 && sizes[1] > 1)
            options->setValue(QStringLiteral("sidebar_splitter_state"), sidebarSplitter->saveState());
    }
}

} /* namespace Mattermost */
