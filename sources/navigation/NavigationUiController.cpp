#include "navigation/ThreadNavigationOptions.h"
#include "ui/ShortcutBindings.h"
#include "ui/ThemeIconWidgets.h"
#include "ui/DocumentTabBar.h"
#include "ui/ApplicationAppearance.h"
#include "NavigationUiController.h"

#include <algorithm>
#include <utility>
#include <cmath>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QResizeEvent>
#include <QScreen>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QTabBar>
#include <QStyleOptionTab>
#include <QStyleOptionTabBarBase>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVariant>
#include <QVBoxLayout>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/Storage.h"
#include "backend/FollowingModel.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/ChannelTree.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/outgoing-post/OutgoingPostCreator.h"
#include "chat-area/post/PostWidget.h"
#include "mainwindow.h"
#include "options/MLOptions.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ChannelPageHost.h"
#include "navigation/ViewNavigationSession.h"
#include "navigation/ThreadPaneLayout.h"
#include "navigation/ThreadSidebarContextPolicy.h"
#include "Settings.h"
#include "post-collection/PostCollectionView.h"
#include "widgets/InteractiveTextEdit.h"
#include "ui/IconUtils.h"
#include "ui/ThinSplitter.h"

namespace Mattermost {
namespace {

ThemeToolButton* makeCloseButton(QWidget* parent, const QString& label)
{
    auto* button = new ThemeToolButton(parent);
    button->setText(QString::fromUtf8("×"));
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(label);
    button->setAccessibleName(label);
    return button;
}

class NavigationTabBar final : public DocumentTabBar
{
public:
    explicit NavigationTabBar(QWidget* parent) : DocumentTabBar(Area::Navigation, parent)
    {
        connect(this, &QTabBar::currentChanged, this, [this] { refreshCloseButtons(); });
    }

protected:
    void changeEvent(QEvent* event) override
    {
        // QTabBar measures its side widgets during the style/font refresh.
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
            for (int i = 0; i < count(); ++i) {
                if (auto* close = tabButton(i, QTabBar::RightSide))
                    sizeCloseButton(close);
            }
        }
        DocumentTabBar::changeEvent(event);
        if (event->type() == QEvent::PaletteChange)
            refreshCloseButtons();
    }

    void tabInserted(int tab) override
    {
        QTabBar::tabInserted(tab);
        auto* close = makeCloseButton(this, QCoreApplication::translate("Shortcuts", "Close tab"));
        close->setFocusPolicy(Qt::NoFocus);
        close->setProperty(ThemeTabCloseProperty, true);
        sizeCloseButton(close);
        setTabButton(tab, QTabBar::RightSide, close);
        if (tab == currentIndex())
            close->setPalette(documentHeaderPalette(palette()));
        connect(close, &QToolButton::clicked, this, [this, close] {
            // Tabs can move after the button is created.
            for (int i = 0; i < count(); ++i) {
                if (tabButton(i, QTabBar::RightSide) == close) {
                    tabCloseRequested(i);
                    return;
                }
            }
        });
    }

private:
    void refreshCloseButtons()
    {
        for (int i = 0; i < count(); ++i)
            if (auto* close = tabButton(i, QTabBar::RightSide))
                close->setPalette(i == currentIndex() ? documentHeaderPalette(palette()) : QPalette());
    }

    void sizeCloseButton(QWidget* close) const
    {
        // A tool button's size hint includes a second set of frame margins.
        const int extent = std::max({18, fontMetrics().height(),
            style()->pixelMetric(QStyle::PM_TabCloseIndicatorWidth, nullptr, this),
            style()->pixelMetric(QStyle::PM_TabCloseIndicatorHeight, nullptr, this)});
        close->setFont(font());
        close->setFixedSize(extent, extent);
    }
};

QIcon threadHeaderIcon(const QPalette& palette, bool detach)
{
    QIcon icon;
    for (int extent : {16, 24, 32, 48, 64, 96}) {
        QPixmap pixmap(extent, extent);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.scale(extent / 16.0, extent / 16.0);
        painter.setPen(palette.color(QPalette::ButtonText));
        if (detach) {
            // Native restore glyphs do not always depict overlapping windows.
            painter.drawRect(QRect(2, 5, 9, 8));
            painter.drawRect(QRect(5, 2, 9, 8));
        } else {
            painter.drawRect(QRect(2, 3, 12, 10));
            painter.drawLine(QPoint(5, 6), QPoint(11, 6));
            painter.drawLine(QPoint(8, 3), QPoint(8, 9));
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace

NavigationUiController& NavigationUiController::instance(MainWindow& window)
{
    if (auto* existing = window.findChild<NavigationUiController*>(
            QStringLiteral("navigationUiController"), Qt::FindDirectChildrenOnly)) {
        return *existing;
    }
    return *new NavigationUiController(window);
}

NavigationUiController::NavigationUiController(MainWindow& mainWindow)
    : QObject(&mainWindow)
    , window(mainWindow)
{
    setObjectName(QStringLiteral("navigationUiController"));
    // Own one transient history during initial window construction. As soon as
    // the account view is known, AccountManager's session takes over; neither
    // path maintains a second Back/Forward stack in Widgets.
    startupHistory = new ViewNavigationSession(QStringLiteral("startup"), this);
    sessionSaveTimer = new QTimer(this);
    sessionSaveTimer->setSingleShot(true);
    sessionSaveTimer->setInterval(500);
    connect(sessionSaveTimer, &QTimer::timeout, this, &NavigationUiController::saveSession);
    setupMainWindow();
    qApp->installEventFilter(this);
    setupVimNavigation();
}

NavigationUiController::~NavigationUiController()
{
    // MainWindow::beginShutdown() must run before QObject recursively destroys
    // the sidebar/thread stacks. Do not dereference Widget members here: they
    // may already have been deleted by QObjectPrivate::deleteChildren().
    if (qApp)
        qApp->removeEventFilter(this);
}

void NavigationUiController::beginShutdown()
{
    if (shuttingDown)
        return;
    // Saving navigation belongs to MainWindow::saveState, not QObject teardown. A detached ChatArea may have
    // closed after an explicit snapshot was saved; rewriting that snapshot
    // as its test fixture is destroyed would lose the user's last state.
    // Stop observing children before QWidget teardown.
    shuttingDown = true;
    if (sessionSaveTimer)
        sessionSaveTimer->stop();
    if (qApp)
        qApp->removeEventFilter(this);
}

void NavigationUiController::setupMainWindow()
{
    channelTree = window.findChild<ChannelTree*>(QStringLiteral("channelList"));
    mainStack = window.findChild<QStackedWidget*>(QStringLiteral("chatAreaStackedWidget"));

    setupSidebarHeader();
    setupThreadPane();
    const auto focusedChat = [this]() -> ChatArea* {
        for (auto* widget = QApplication::focusWidget(); widget; widget = widget->parentWidget()) {
            if (auto* area = qobject_cast<ChatArea*>(widget); area && area->window() == &window)
                return area;
        }
        return centralTabArea();
    };
    auto* find = Shortcuts::bind(&window, Shortcuts::Find);
    connect(find, &QShortcut::activated, this, [this, focusedChat] {
        if (auto* area = focusedChat())
            area->openFind();
        else
            window.openMessageSearchInChannel({});
    });
    connect(Shortcuts::bind(&window, Shortcuts::Attach), &QShortcut::activated, this, [focusedChat] {
        if (auto* area = focusedChat())
            area->attachFileFromKeyboard();
    });
    auto* hints = Shortcuts::bind(&window, Shortcuts::Hints);
    connect(hints, &QShortcut::activated, this, [focusedChat] {
        if (auto* area = focusedChat())
            area->openLinkHints();
    });

    auto* contextualOption = MLOptions::instance()->optionObject<bool>(
        THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
    connect(contextualOption, &MLOptionObject::changed, this,
            [this](const QVariant& value) {
        if (!value.toBool() || !mainStack || !navigationSurfaceStack) return;
        QWidget* current = navigationSurfaceStack->currentWidget();
        ChatArea* active = current == mainStack
            ? qobject_cast<ChatArea*>(mainStack->currentWidget())
            : qobject_cast<ChatArea*>(current);
        if (active) {
            closeThreadDockIfDifferent(active->account()->id(),
                                       active->getChannel().id);
        }
    });

    if (mainStack) {
        connect(mainStack, &QStackedWidget::currentChanged, this,
                [this](int index) {
            syncSplitterEdgeGutters();

            QWidget* page = mainStack->widget(index);
            const bool chatSurface = qobject_cast<ChatArea*>(page) != nullptr;
            if (!chatSurface) {
                presentCollection(qobject_cast<PostCollectionView*>(page));
                return;
            }

            refreshTabBarVisibility();
        });
    }

    if (mainStack) {
        auto& pages = ChannelPageHost::instance(*mainStack);
        connect(&pages, &ChannelPageHost::channelAboutToActivate, this,
                [this](const QString& accountId, const QString& channelId) {
            if (!switchingTabs)
                saveActiveTabLocation();
            closeThreadDockIfDifferent(accountId, channelId);
        });
        connect(&pages, &ChannelPageHost::channelActivated,
                this, [this] {
            if (switchingTabs || restoringSession) return;
            // A real channel activation can replace a visible thread. Never let
            // delayed work take over a different page or a newer thread tab.
            const QPointer<ChatArea> page = currentChannelPage();
            const QPointer<QWidget> surface = navigationSurfaceStack
                ? navigationSurfaceStack->currentWidget() : nullptr;
            QTimer::singleShot(0, this, [this, page, surface] {
                if (page && currentChannelPage() == page
                    && (!navigationSurfaceStack || (surface && navigationSurfaceStack->currentWidget() == surface)))
                    recordArea(page);
            });
        });
        recordArea(currentChannelPage());
    }

    connect(qApp, &QApplication::aboutToQuit, this, [this] {
        saveSession();
    });

    updateHistoryButtons();
}

void NavigationUiController::setupSidebarHeader()
{
    auto* header = window.findChild<QWidget*>(QStringLiteral("lefttop_frame"));
    const auto historyButton = [header](const QString& name, const QString& icon,
                                                       const QString& label) {
        auto* button = new ThemeIconButton(header);
        button->setObjectName(name);
        button->setProperty(ThemeIconToolbarProperty, true);
        button->setProperty(ThemeIconResourceProperty, icon);
        button->setToolTip(label);
        button->setAccessibleName(label);
        return button;
    };
    const auto back = QStringLiteral(":/icons/history-back");
    const auto forward = QStringLiteral(":/icons/history-forward");
    const bool rtl = header->isRightToLeft();
    backButton = historyButton(QStringLiteral("navigationBackButton"), rtl ? forward : back, tr("Back"));
    //: History navigation, not forwarding a message.
    forwardButton = historyButton(QStringLiteral("navigationForwardButton"), rtl ? back : forward, tr("Forward"));

    connect(backButton, &QAbstractButton::clicked, this, &NavigationUiController::goBack);
    connect(forwardButton, &QAbstractButton::clicked, this, &NavigationUiController::goForward);

    auto* backShortcut = new QShortcut(QKeySequence(QKeySequence::Back), &window);
    auto* forwardShortcut = new QShortcut(QKeySequence(QKeySequence::Forward), &window);
    connect(backShortcut, &QShortcut::activated, this, &NavigationUiController::goBack);
    connect(forwardShortcut, &QShortcut::activated, this, &NavigationUiController::goForward);
}

void NavigationUiController::setupThreadPane()
{
    if (!mainStack) {
        return;
    }

    const auto splitters = window.findChildren<QSplitter*>();
    for (QSplitter* candidate : splitters) {
        if (candidate && candidate->indexOf(mainStack) >= 0) {
            sidebarSplitter = candidate;
            break;
        }
    }
    if (!sidebarSplitter) {
        return;
    }
    sidebarSplitter->setObjectName(QStringLiteral("sidebarSplitter"));

    const int oldIndex = sidebarSplitter->indexOf(mainStack);
    const QList<int> outerSizes = sidebarSplitter->sizes();

    // Construct the replacement pane parentless, then establish its final
    // splitter ownership once. This happens during MainWindow construction.
    contentHost = new QWidget;
    contentHost->setObjectName(QStringLiteral("navigationContentHost"));
    // The backendless window starts with an empty stack. Its zero size hint
    // must not make the permanent conversation pane collapsible.
    contentHost->setMinimumWidth(1);
    auto* hostLayout = new QVBoxLayout(contentHost);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);

    navigationTabs = new NavigationTabBar(contentHost);
    navigationTabs->setObjectName(QStringLiteral("navigationTabs"));
    navigationTabs->setDocumentMode(true);
    followInterfaceFont(navigationTabs, [bar = navigationTabs](const QFont& font) {
        bar->setFont(font);
    });
    navigationTabs->setMovable(true);
    navigationTabs->setExpanding(false);
    navigationTabs->setUsesScrollButtons(true);
    navigationTabs->setElideMode(Qt::ElideRight);
    navigationTabs->installEventFilter(this);
    navigationTabs->hide();
    // Keep the action group outside the scrollable tab strip.
    class NavigationRow final : public QWidget {
    public:
        NavigationRow(QWidget* host, QTabBar* bar, QSplitter* splitter, QWidget* stack)
            : QWidget(host), tabs(bar), panes(splitter)
        {
            stack->installEventFilter(this);
            auto* option = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
            connect(option, &MLOptionObject::changed, this, [this, stack] { alignRow(stack); });
            alignRow(stack);
        }

        void alignRow(QWidget* stack)
        {
            const bool compact = MLOptions::instance()->value<bool>(TOP_RIGHT_TOOLBAR, false);
            const int top = compact ? stack->y() : 0;
            if (panes->property(ThinSplitter::DividerTopProperty).toInt() == top) return;
            if (top > 0) setFixedHeight(top);
            else {
                setMinimumHeight(0);
                setMaximumHeight(QWIDGETSIZE_MAX);
            }
            panes->setProperty(ThinSplitter::DividerTopProperty, top);
            if (auto* handle = panes->handle(1)) handle->update();
        }

    protected:
        void paintEvent(QPaintEvent*) override
        {
            // Continue the native tab base through the toolbar. Leave the
            // selected tab and its join with the header to QTabBar itself.
            QStyleOptionTabBarBase base;
            base.initFrom(tabs);
            base.shape = tabs->shape();
            base.documentMode = tabs->documentMode();
            base.tabBarRect = rect();
            // Match QTabBar: styles query the overlap with a tab option.
            // Zero overlap (Windows 11) paints the full base, not an empty strip.
            QStyleOptionTab tab;
            tab.shape = base.shape;
            const int overlap = tabs->style()->pixelMetric(QStyle::PM_TabBarBaseOverlap, &tab, tabs);
            base.rect = rect();
            if (overlap > 0)
                base.rect.setTop(height() - overlap);
            QPainter painter(this);
            if (!tabs->isHidden())
                painter.setClipRegion(QRegion(rect()).subtracted(tabs->geometry()));
            tabs->style()->drawPrimitive(QStyle::PE_FrameTabBarBase, &base, &painter, tabs);
        }

        bool eventFilter(QObject* stack, QEvent* event) override
        {
            if (event->type() == QEvent::Move || event->type() == QEvent::Show
                || event->type() == QEvent::Resize) {
                alignRow(static_cast<QWidget*>(stack));
            }
            return false;
        }

    private:
        QTabBar* tabs;
        QSplitter* panes;
    };
    auto* row = new NavigationRow(contentHost, navigationTabs, sidebarSplitter, window.channelsPage->parentWidget());
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(0);
    navigationTabs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rowLayout->addWidget(navigationTabs, 1);
    rowLayout->addStretch(0);
    auto* actions = window.findChild<QWidget*>(QStringLiteral("lefttop_frame"));
    auto* sidebar = static_cast<QVBoxLayout*>(window.channelTabs->parentWidget()->layout());
    auto* placement = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
    const auto place = [this, row, rowLayout, sidebar, actions, placement] {
        const bool compact = placement->value().toBool();
        QPointer<QWidget> focus = QApplication::focusWidget();
        if (compact) rowLayout->addWidget(actions, 0, Qt::AlignRight);
        else sidebar->insertWidget(0, actions);
        row->setVisible(compact || !navigationTabs->isHidden());
        actions->show();
        if (focus && actions->isAncestorOf(focus)) focus->setFocus();
    };
    connect(placement, &MLOptionObject::changed, row, place);
    place();
    hostLayout->addWidget(row);
    // Central navigation and the right thread pane are independent siblings.
    // A channel or thread tab replaces only the left/central surface; it must
    // never hide a docked thread that happens to be open at the same time.
    contentSplitter = new ThinSplitter(Qt::Horizontal);
    contentSplitter->setObjectName(QStringLiteral("contentSplitter"));
    contentSplitter->setChildrenCollapsible(true);
    contentSplitter->setOpaqueResize(true);
    hostLayout->addWidget(contentSplitter, 1);

    navigationSurfaceStack = new QStackedWidget(contentSplitter);
    navigationSurfaceStack->setObjectName(QStringLiteral("navigationSurfaceStack"));
    navigationSurfaceStack->addWidget(mainStack);
    navigationSurfaceStack->setCurrentWidget(mainStack);
    contentSplitter->addWidget(navigationSurfaceStack);
    navigationSurfaceStack->setMinimumWidth(1);
    contentSplitter->setCollapsible(0, false);

    threadStack = new QStackedWidget(contentSplitter);
    threadStack->setObjectName(QStringLiteral("threadStack"));
    threadStack->setMinimumWidth(280);
    threadStack->hide();
    contentSplitter->addWidget(threadStack);
    contentSplitter->setStretchFactor(0, 2);
    contentSplitter->setStretchFactor(1, 1);

    sidebarSplitter->insertWidget(std::max(0, oldIndex), contentHost);
    // Stretch belongs to the replacement widget, not the former stack.
    sidebarSplitter->setStretchFactor(oldIndex, 1);
    sidebarSplitter->setCollapsible(oldIndex, false);

    // Reparenting a visible widget hides it. Establish the central surface and
    // splitter explicitly; thread presentation controls only the right sibling.
    contentHost->show();
    contentSplitter->show();
    navigationSurfaceStack->show();
    mainStack->show();
    // Before the first show, sizes() may describe a zero-sized layout.
    // Never turn that into the persisted split of the replacement hierarchy.
    if (outerSizes.size() == sidebarSplitter->count()
        && outerSizes.at(oldIndex) > 0) {
        sidebarSplitter->setSizes(outerSizes);
    } else {
        sidebarSplitter->setSizes({280, std::max(360, window.width() - 280)});
    }

    connect(navigationTabs, &QTabBar::currentChanged, this,
            [this](int index) {
        if (!switchingTabs && index >= 0) {
            activateTab(index);
        }
    });
    connect(navigationTabs, &QTabBar::tabCloseRequested,
            this, &NavigationUiController::closeTab);
    connect(navigationTabs, &QTabBar::tabMoved, this,
            [this](int from, int to) {
        tabModel.move(from, to);
        if (activeTabIndex == from) {
            activeTabIndex = to;
        } else if (from < activeTabIndex && activeTabIndex <= to) {
            --activeTabIndex;
        } else if (to <= activeTabIndex && activeTabIndex < from) {
            ++activeTabIndex;
        }
        scheduleSessionSave();
    });
    setupTabShortcuts();
}

void NavigationUiController::setupTabShortcuts()
{
    if (!navigationTabs) return;
    connect(Shortcuts::bind(&window, Shortcuts::CloseTab), &QShortcut::activated,
            this, &NavigationUiController::closeActiveTab);
    for (auto command : {Shortcuts::PreviousTab, Shortcuts::PreviousTabAlt})
        connect(Shortcuts::bind(&window, command), &QShortcut::activated,
                this, &NavigationUiController::activatePreviousTab);
    for (auto command : {Shortcuts::NextTab, Shortcuts::NextTabAlt})
        connect(Shortcuts::bind(&window, command), &QShortcut::activated,
                this, &NavigationUiController::activateNextTab);
    for (int index = 0; index < 9; ++index) {
        auto* shortcut = Shortcuts::bind(&window, Shortcuts::Command(Shortcuts::Tab1 + index));
        connect(shortcut, &QShortcut::activated, this, [this, index] {
            if (index < tabModel.count()) activateTab(index);
        });
    }
}

ChatArea* NavigationUiController::centralTabArea() const
{
    if (!navigationSurfaceStack) return nullptr;
    QWidget* surface = navigationSurfaceStack->currentWidget();
    if (surface == mainStack) {
        return mainStack ? qobject_cast<ChatArea*>(mainStack->currentWidget()) : nullptr;
    }
    return qobject_cast<ChatArea*>(surface);
}

void NavigationUiController::closeActiveTab()
{
    if (navigationTabs && tabModel.count() > 1 && activeTabIndex >= 0
        && centralTabArea()) {
        closeTab(activeTabIndex);
    }
}

void NavigationUiController::activatePreviousTab()
{
    if (!navigationTabs || tabModel.count() <= 1) return;
    const int index = tabModel.cycledIndex(activeTabIndex, -1);
    if (index >= 0 && index != activeTabIndex) activateTab(index);
}

void NavigationUiController::activateNextTab()
{
    if (!navigationTabs || tabModel.count() <= 1) return;
    const int index = tabModel.cycledIndex(activeTabIndex, 1);
    if (index >= 0 && index != activeTabIndex) activateTab(index);
}

bool NavigationUiController::canPresentBackend(const Backend& source) const
{
    return backendForAccount(accountIdForBackend(source)) == &source;
}

bool NavigationUiController::canPresentAccount(Account& account) const
{
    return window.navigationAccounts().contains(&account)
        && window.navigationAccount(account.id()) == &account
        && (!hasBoundView() || viewNavigationSession->allowsAccount(account.id()));
}

void NavigationUiController::cancelOtherNavigationRequests(const Backend* source)
{
    for (auto* account : window.navigationAccounts()) {
        if (!source || account->backend() != source)
            account->navigation().cancelPendingNavigation();
    }
}

void NavigationUiController::refreshAttachedDestination(Backend& source)
{
    if (!hasBoundView() || !canPresentBackend(source)) return;
    // Channel admission emits categoriesChanged synchronously, before the
    // outer activation has installed its ChatArea. Do not restore the same
    // destination or deferred thread surfaces from that nested notification.
    if (switchingTabs || replayingHistory || refreshingAttachedDestination)
        return;
    const QScopedValueRollback<bool> refreshing(refreshingAttachedDestination, true);
    refreshAllTabUnreadVisuals(accountIdForBackend(source));
    restoreDeferredThreadSurfaces(source);
    if (activeArea || currentLocation.accountId != accountIdForBackend(source))
        return;
    // Restore only the retained destination of the arriving account. Do not
    // reopen another account's current chat on each connection or reconnect.
    const auto location = currentLocation;
    if (location.isChat() && source.getStorage().getChannelById(location.channelId)) {
        const int index = tabModel.findDestination(location.channelId, location.rootId,
                                                   location.accountId);
        if (index >= 0) activateTab(index);
        else navigateTo(location);
    }
}

void NavigationUiController::releaseSessionViews(Account& account, bool retainAccountData)
{
    saveActiveTabLocation();
    syncViewSession();
    const QString accountId = account.id();
    const QScopedValueRollback<bool> applying(applyingViewSession, true);
    const QScopedValueRollback<bool> switching(switchingTabs, true);
    if (pendingHistoryThread && pendingHistoryThread->accountId == accountId)
        pendingHistoryThread.reset();
    if (pendingContextualThread && pendingContextualThread->accountId == accountId)
        pendingContextualThread.reset();

    // Suspension only changes the session. ChatArea and collections already
    // observe Account::sessionChanged and retain their cached sources.
    if (retainAccountData) {
        syncSplitterEdgeGutters();
        return;
    }

    // Threads may already be hidden, removed from a stack and awaiting
    // DeferredDelete, or detached top-level windows. Release those before
    // their parent channel; all of them still reference the old Storage.
    QVector<QPointer<ChatArea>> threads;
    for (auto* widget : QApplication::allWidgets()) {
        auto* area = qobject_cast<ChatArea*>(widget);
        if (area && area->isThread && area->account() == &account)
            threads.append(area);
    }
    if (currentLocation.accountId == accountId && mainStack) {
        if (auto* previous = currentChannelPage(); previous && previous->account() == &account)
            previous->onDeactivate();
        if (!emptyConversation) {
            emptyConversation = new QWidget(mainStack);
            emptyConversation->setObjectName(QStringLiteral("emptyConversationPage"));
            mainStack->addWidget(emptyConversation);
        }
        if (navigationSurfaceStack)
            navigationSurfaceStack->setCurrentWidget(mainStack);
        mainStack->setCurrentWidget(emptyConversation);
        activeArea = nullptr;
    }
    for (const auto& thread : threads) {
        if (!thread) continue;
        thread->onDeactivate();
        if (navigationSurfaceStack) navigationSurfaceStack->removeWidget(thread);
        if (threadStack) threadStack->removeWidget(thread);
        delete thread.data();
    }
    if (threadStack && !threadStack->count()) hideThreadPane();

    if (mainStack) {
        for (int i = mainStack->count() - 1; i >= 0; --i) {
            QWidget* page = mainStack->widget(i);
            auto* area = qobject_cast<ChatArea*>(page);
            auto* collection = qobject_cast<PostCollectionView*>(page);
            if ((!area || area->account() != &account)
                && (!collection || collection->account() != &account))
                continue;
            if (area)
                area->onDeactivate();
            mainStack->removeWidget(page);
            delete page;
        }
    }
    syncSplitterEdgeGutters();
}

void NavigationUiController::observeAccount(Account& account, QObject& context)
{
    const QString id = account.id();
    const QPointer<Account> owner(&account);
    connect(&account.navigation(), &AppNavigationService::navigationStarted, &context,
            [this, owner] {
        if (!owner || !owner->backend() || !canPresentBackend(*owner->backend()))
            return;
        pendingHistoryThread.reset();
        pendingContextualThread.reset();
    });
    auto& conversations = account.conversations();
    const auto refreshAll = [this, id] {
        if (!shuttingDown && (!hasBoundView() || viewNavigationSession->allowsAccount(id)))
            refreshAllTabUnreadVisuals(id);
    };
    connect(&conversations, &ConversationsManager::channelActivityChanged, &context,
            [this, id](const QString& channelId) {
        if (!shuttingDown && (!hasBoundView() || viewNavigationSession->allowsAccount(id)))
            refreshTabUnreadVisual(id, channelId);
    });
    connect(&conversations, &ConversationsManager::channelActivityReset, &context, refreshAll);
    connect(&account.following(), &FollowingModel::changed, &context,
            [this, id, refreshAll](const QString& channelId) {
        if (channelId.isEmpty())
            refreshAll();
        else if (!shuttingDown && (!hasBoundView() || viewNavigationSession->allowsAccount(id)))
            refreshTabUnreadVisual(id, channelId);
    });
}

ChatArea* NavigationUiController::currentChannelPage() const
{
    return mainStack ? qobject_cast<ChatArea*>(mainStack->currentWidget()) : nullptr;
}

Backend* NavigationUiController::backend() const
{
    return window.backendOrNull();
}

Backend* NavigationUiController::backendForAccount(const QString& accountId) const
{
    if (hasBoundView() && !viewNavigationSession->allowsAccount(accountId))
        return nullptr;
    auto* owner = window.navigationBackend(accountId);
    return owner && window.admitsNavigationBackend(*owner) ? owner : nullptr;
}

QString NavigationUiController::accountIdForBackend(const Backend& source) const
{
    auto* account = window.navigationAccountForBackend(source);
    return account ? account->id() : QString();
}

QString NavigationUiController::presentationAccountId() const
{
    const auto* owner = backend();
    return owner ? accountIdForBackend(*owner) : QString();
}

NavigationUiController::Location
NavigationUiController::captureLocation(ChatArea* area) const
{
    Location location;
    if (!area) {
        return location;
    }

    location.accountId = area->account()->id();
    location.channelId = area->getChannel().id;
    if (area->isThread) {
        location.rootId = area->root_id;
    }
    const QString pendingBookmark = area->property("sessionBookmark").toString();
    if (!pendingBookmark.isEmpty()) {
        location.postId = pendingBookmark;
        // A detached/docked thread has no tab entry. Its still-pending
        // bookmark is stored on the presenting ChatArea until materialized.
        const QVariantMap pending = area->property("sessionBookmarkAnchor").toMap();
        if (pending.value(QStringLiteral("post")).toString() == pendingBookmark
            && std::isfinite(pending.value(QStringLiteral("fraction")).toDouble())) {
            location.viewportAnchor = NavigationTabsModel::ViewportAnchor {
                pendingBookmark,
                pending.value(QStringLiteral("bottom")).toBool(),
                pending.value(QStringLiteral("fraction")).toDouble()};
            return location;
        }
        // The newly constructed ChatArea is not yet a reliable viewport
        // geometry source. Reuse the saved tab anchor while the post is being
        // fetched, rather than accidentally replacing it with the initial end.
        if (const auto* tab = tabModel.at(
                tabModel.findDestination(location.channelId, location.rootId, location.accountId));
            tab && tab->viewportAnchor
                && tab->viewportAnchor->postId == pendingBookmark) {
            location.viewportAnchor = tab->viewportAnchor;
        } else if (currentLocation.sameDestination(location)
                   && currentLocation.viewportAnchor
                   && currentLocation.viewportAnchor->postId == pendingBookmark) {
            location.viewportAnchor = currentLocation.viewportAnchor;
        }
        return location;
    }

    if (auto* log = area->chatLog()) {
        ChatLogWidget::SemanticViewportBookmark bookmark;
        if (log->captureSemanticViewportBookmark(bookmark)) {
            location.postId = bookmark.postId;
            location.viewportAnchor = NavigationTabsModel::ViewportAnchor {
                bookmark.postId,
                bookmark.point == LongListWidget::SemanticAnchorPoint::ItemBottom,
                bookmark.fraction};
            return location;
        }
        QString postId;
        if (log->captureViewportBookmark(postId)) {
            location.postId = postId;
            return location;
        }
    }

    location.postId = area->storedNavigationBookmark();
    return location;
}

NavigationUiController::Location
NavigationUiController::captureCollection(PostCollectionView* page) const
{
    Location location;
    if (!page) {
        return location;
    }

    if (!page->account()) return location;
    location.accountId = page->account()->id();
    switch (page->viewMode()) {
    case PostCollectionView::Mode::Saved:
        location.kind = Location::Kind::Saved;
        break;
    case PostCollectionView::Mode::Drafts:
        location.kind = Location::Kind::Drafts;
        break;
    case PostCollectionView::Mode::RecentMentions:
        location.kind = Location::Kind::RecentMentions;
        break;
    case PostCollectionView::Mode::Search:
        location.kind = Location::Kind::Search;
        break;
    case PostCollectionView::Mode::Pinned:
        break;
    }
    return location;
}

PostCollectionView* NavigationUiController::findCollection(const Location& location) const
{
    if (!mainStack || location.isChat()) {
        return nullptr;
    }

    for (int index = 0; index < mainStack->count(); ++index) {
        auto* page = qobject_cast<PostCollectionView*>(mainStack->widget(index));
        if (page && captureCollection(page).sameDestination(location)) {
            return page;
        }
    }
    return nullptr;
}

NavigationTabsModel::Entry
NavigationUiController::tabEntry(const Location& location) const
{
    NavigationTabsModel::Entry entry;
    entry.accountId = location.accountId;
    entry.channelId = location.channelId;
    entry.rootId = location.rootId;
    entry.postId = location.postId;
    entry.viewportAnchor = location.viewportAnchor;
    entry.title = tabTitle(location);
    return entry;
}

NavigationUiController::Location
NavigationUiController::tabLocation(const NavigationTabsModel::Entry& entry) const
{
    Location location;
    location.accountId = entry.accountId;
    location.channelId = entry.channelId;
    location.rootId = entry.rootId;
    location.postId = entry.postId;
    location.viewportAnchor = entry.viewportAnchor;
    return location;
}

QString NavigationUiController::tabTitle(const Location& location) const
{
    QString title = location.channelId;
    if (auto* account = window.navigationAccount(location.accountId)) {
        if (auto* channel = account->storage()->getChannelById(location.channelId)) {
            title = channel->display_name.trimmed();
            if (title.isEmpty()) {
                title = channel->name.trimmed();
            }
            if (title.isEmpty()) {
                title = channel->id;
            }
        }
    }

    if (!location.rootId.isEmpty()) {
        title = tr("%1 · Thread").arg(title);
    }
    return title;
}

int NavigationUiController::appendNavigationTab(const Location& location,
                                              bool deferVisibility)
{
    if (!navigationTabs || !location.isChat() || !location.valid()) {
        return -1;
    }

    const int oldCount = tabModel.count();
    const int index = tabModel.append(tabEntry(location));
    if (index < 0) {
        return -1;
    }

    const auto* entry = tabModel.at(index);
    const QString title = entry ? entry->title : tabTitle(location);
    if (index >= oldCount) {
        // Adding the first tab emits currentChanged synchronously. Callers
        // select/activate the model entry themselves, with the appropriate
        // bookmark or explicit target. Do not navigate to its default edge
        // while that entry is still being created.
        QSignalBlocker blocker(navigationTabs);
        navigationTabs->addTab(title);
    }
    setNavigationTabTitle(index, title);
    refreshTabUnreadVisual(location.accountId, location.channelId);
    if (!deferVisibility) {
        refreshTabBarVisibility();
    }
    return index;
}

void NavigationUiController::setNavigationTabTitle(
    int index, const QString& title)
{
    if (!navigationTabs || index < 0 || index >= navigationTabs->count()) {
        return;
    }

    navigationTabs->setTabText(index, title);
    navigationTabs->setTabToolTip(index, title);
}

void NavigationUiController::refreshTabUnreadVisual(const QString& accountId,
                                                    const QString& channelId)
{
    if (!navigationTabs || channelId.isEmpty()) {
        return;
    }

    auto* account = window.navigationAccount(accountId);
    auto* channel = account ? account->storage()->getChannelById(channelId) : nullptr;
    if (!channel) return;

    auto& sidebar = account->conversations();
    auto& following = account->following();
    const bool channelMarked =
        sidebar.isChannelUnread(*channel)
        || sidebar.hasUnreadMention(channelId);

    for (int index = 0; index < tabModel.count(); ++index) {
        const auto* entry = tabModel.at(index);
        if (!entry || entry->accountId != accountId
            || entry->channelId != channelId) {
            continue;
        }

        // A thread is an independent read domain. Reading it cannot consume
        // parent-channel activity, so its tab must use the same CRT/manual
        // attention state as its own Following row.
        const auto* thread = entry->rootId.isEmpty()
            ? nullptr : following.findEntry(channelId, entry->rootId);
        const bool marked = entry->rootId.isEmpty()
            ? channelMarked : thread && thread->requiresAttention();

        navigationTabs->setTabText(
            index,
            marked ? QStringLiteral("★ ") + entry->title : entry->title);
    }
}

void NavigationUiController::refreshAllTabUnreadVisuals(const QString& accountId)
{
    QSet<QString> channelIds;
    for (int index = 0; index < tabModel.count(); ++index) {
        if (const auto* entry = tabModel.at(index);
            entry && entry->accountId == accountId && !entry->channelId.isEmpty()) {
            channelIds.insert(entry->channelId);
        }
    }
    for (const QString& channelId : channelIds) {
        refreshTabUnreadVisual(accountId, channelId);
    }
}

void NavigationUiController::ensureInitialTab()
{
    if (!navigationTabs || !tabModel.isEmpty()) {
        return;
    }

    auto* area = mainStack
        ? qobject_cast<ChatArea*>(mainStack->currentWidget())
        : nullptr;
    const Location location = captureLocation(area);
    if (!location.valid()) {
        return;
    }

    const int index = appendNavigationTab(location);
    if (index < 0) {
        return;
    }

    activeTabIndex = index;
    switchingTabs = true;
    navigationTabs->setCurrentIndex(index);
    switchingTabs = false;
}

void NavigationUiController::refreshTabBarVisibility(bool allowTabs)
{
    if (navigationTabs) {
        const bool visible = allowTabs && tabModel.shouldShowTabBar();
        navigationTabs->setVisible(visible);
        navigationTabs->parentWidget()->setVisible(visible
            || MLOptions::instance()->value<bool>(TOP_RIGHT_TOOLBAR, false));
    }
}

void NavigationUiController::updateTab(int index, const Location& location)
{
    if (!navigationTabs || !location.isChat() || !location.valid()
        || !tabModel.replace(index, tabEntry(location))) {
        return;
    }
    setNavigationTabTitle(index, tabTitle(location));
    refreshTabUnreadVisual(location.accountId, location.channelId);
}

void NavigationUiController::saveActiveTabLocation()
{
    const auto* entry = tabModel.at(activeTabIndex);
    if (!entry) {
        return;
    }

    ChatArea* area = nullptr;
    if (!entry->rootId.isEmpty()) {
        area = findThreadForEntry(*entry);
    } else if (!navigationSurfaceStack
               || navigationSurfaceStack->currentWidget() == mainStack) {
        area = mainStack
            ? qobject_cast<ChatArea*>(mainStack->currentWidget())
            : nullptr;
    }

    if (!area) {
        return;
    }

    const Location location = captureLocation(area);
    const Location expected = tabLocation(*entry);
    if (location.valid() && location.sameDestination(expected)) {
        // Capture before the outgoing tab's ChatArea is destroyed. History
        // must not recapture an already hidden or deactivated presentation.
        if (currentLocation.isChat() && currentLocation.sameDestination(location)) {
            currentLocation = location;
        }
        updateTab(activeTabIndex, location);
        // Both history and tabs use the exact same measured viewport snapshot.
        // Never resurrect the previous anchor after a new scroll that could
        // not yet produce a concrete post.
        if (location.viewportAnchor) {
            tabModel.setViewportAnchor(activeTabIndex, *location.viewportAnchor);
        } else if (auto* log = area->chatLog(); log && log->source()) {
            tabModel.clearViewportAnchor(activeTabIndex);
        }
    }
}

int NavigationUiController::firstChannelTab() const
{
    for (int i = 0; i < tabModel.count(); ++i) {
        const auto* entry = tabModel.at(i);
        if (entry && entry->rootId.isEmpty()) {
            return i;
        }
    }
    return -1;
}

int NavigationUiController::tabIndexForThread(ChatArea* area) const
{
    if (!area || !area->isThread) {
        return -1;
    }
    return tabModel.findDestination(area->getChannel().id, area->root_id,
                                    area->account()->id());
}

int NavigationUiController::releaseThreadFromTabSurface(ChatArea* area)
{
    if (!area || !area->isThread
        || !area->property("threadTabbed").toBool()) {
        return -1;
    }

    const int tabIndex = tabIndexForThread(area);
    if (tabIndex < 0) {
        return -1;
    }

    // Presentation transitions own QWidget reparenting. Remove the thread from
    // the tab surface first and clear the tabbed marker so removeTab() will only
    // remove semantic/tab-bar state and cannot perform a second widget move.
    area->hide();
    if (navigationSurfaceStack
        && navigationSurfaceStack->indexOf(area) >= 0) {
        navigationSurfaceStack->removeWidget(area);
    }
    area->setProperty("threadTabbed", false);
    return tabIndex;
}

void NavigationUiController::retireTabbedThread(int index)
{
    // A hidden thread must not retain its timeline or issue new requests.
    const auto* outgoing = tabModel.at(index);
    ChatArea* old = outgoing && !outgoing->rootId.isEmpty()
        ? findThreadForEntry(*outgoing) : nullptr;
    if (old && old->property("threadTabbed").toBool()) {
        old->onDeactivate();
        old->hide();
        if (navigationSurfaceStack && navigationSurfaceStack->indexOf(old) >= 0)
            navigationSurfaceStack->removeWidget(old);
        old->setProperty("threadTabbed", false);
        // Tab state owns only the destination/bookmark. The QWidget is no
        // longer presented by either stack, so retire the active view
        // reference before closing it. Qt's WA_DeleteOnClose handles
        // destruction safely even when this transition originates in
        // a signal emitted by the thread's own child widget.
        if (activeArea == old) {
            activeArea = nullptr;
        }
        old->close();
    }
}

bool NavigationUiController::openCurrentThread(const Location& target)
{
    if (!navigationTabs) return false;
    int index = tabModel.findDestination(target.channelId, target.rootId, target.accountId);
    if (index < 0) {
        const auto* active = tabModel.at(activeTabIndex);
        if (active && !active->pinned) {
            saveActiveTabLocation();
            retireTabbedThread(activeTabIndex);
            index = activeTabIndex;
            updateTab(index, target);
        } else {
            index = appendNavigationTab(target, true);
        }
    }
    if (index < 0) return false;
    activateTab(index);
    return true;
}

void NavigationUiController::activateTab(int index, bool restoreBookmark)
{
    const auto* entry = tabModel.at(index);
    if (!entry || !navigationTabs) return;
    auto* tabAccount = window.navigationAccount(entry->accountId);
    if ((!tabAccount || !canPresentAccount(*tabAccount))
        && !(hasBoundView() && viewNavigationSession->allowsAccount(entry->accountId)))
        return;

    const auto savedDock = entry->dock;
    const bool changingTab = activeTabIndex != index;
    if (changingTab) {
        saveActiveTabLocation();

        retireTabbedThread(activeTabIndex);
    }

    // The tab and Back/Forward history carry the same runtime bookmark.
    // An explicit navigation target supersedes a passive viewport snapshot.
    Location location = tabLocation(*entry);
    if (!restoreBookmark) {
        location.postId.clear();
        location.viewportAnchor.reset();
    }
    activeTabIndex = index;

    if (navigationTabs->currentIndex() != index) {
        QSignalBlocker blocker(navigationTabs);
        navigationTabs->setCurrentIndex(index);
    }

    const bool previousSwitching = switchingTabs;
    switchingTabs = true;

    if (!location.rootId.isEmpty()) {
        // A thread-only tab is independent, but its right pane must still not
        // show a docked thread from an unrelated channel in contextual mode.
        closeThreadDockIfDifferent(location.accountId, location.channelId);
        auto* account = window.navigationAccount(location.accountId);
        const bool admitted = account && canPresentAccount(*account);
        ChatArea* area = admitted
            ? findThreadForAccount(*account, location.channelId, location.rootId)
            : nullptr;
        BackendChannel* channel = admitted
            ? account->storage()->getChannelById(location.channelId) : nullptr;
        if (!area && channel) {
            ChatArea* parent = currentChannelPage();
            if (!parent || &parent->getChannel() != channel) {
                parent = nullptr;
            }
            area = new ChatArea(account, *channel, location.rootId, parent,
                channelTree ? channelTree->teamContextFor(*channel) : QString());
            if (parent)
                parent->threadsAreas.insert(area);
        }
        if (area) {
            tabifyThread(area, index);
            currentLocation = location;
            activeArea = area;
            if (!location.postId.isEmpty()) {
                restoreSessionBookmark(area, location.postId, location.viewportAnchor);
            }
        } else if (hasBoundView()) {
            showEmptyConversation();
            recordLocation(location, nullptr);
        }
    } else {
        if (navigationSurfaceStack && mainStack) {
            navigationSurfaceStack->setCurrentWidget(mainStack);
            mainStack->show();
        }
        // A dock retired on a tab switch has no live widget. Consume its
        // bookmark once, so closing the restored pane cannot resurrect it.
        const bool returning = changingTab && !savedDock.rootId.isEmpty() && !applyingViewSession && !restoringSession;
        if (returning)
            tabModel.setDock(index, {});
        const bool resumeDock = returning && restoreBookmark && !replayingHistory
            && !pendingContextualThread && !pendingHistoryThread
            && tabAccount && canPresentAccount(*tabAccount)
            && MLOptions::instance()->value<bool>(
                THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT)
            && tabModel.findDestination(location.channelId, savedDock.rootId, location.accountId) < 0
            && !findThreadForAccount(*tabAccount, location.channelId, savedDock.rootId);
        if (resumeDock) {
            Location dock = location;
            dock.rootId = savedDock.rootId;
            dock.postId = savedDock.postId;
            dock.viewportAnchor = savedDock.viewportAnchor;
            // Treat parent and pane as a single history visit, as for a
            // contextual thread click. Restore both bookmarks passively.
            pendingContextualThread = dock;
            navigateTo(location);
            auto* parent = currentChannelPage();
            if (activeTabIndex == index && parent && parent->account() == tabAccount
                && parent->getChannel().id == location.channelId) {
                const QScopedValueRollback<int> width(restoringDockWidth, savedDock.width);
                navigateTo(dock);
            }
            if (pendingContextualThread && pendingContextualThread->sameDestination(dock))
                pendingContextualThread.reset();
        } else if (restoreBookmark || !tabAccount || !tabAccount->backend()) {
            // Explicit online targets supply their own channel context.
            navigateTo(location);
        }
    }

    switchingTabs = previousSwitching;
    refreshTabBarVisibility();
    syncSplitterEdgeGutters();
}

void NavigationUiController::removeTab(int index, bool closeThread)
{
    if (!navigationTabs) {
        return;
    }
    const auto* entryPtr = tabModel.at(index);
    if (!entryPtr) {
        return;
    }

    const NavigationTabsModel::Entry removedEntry = *entryPtr;
    const bool wasActive = index == activeTabIndex;
    if (wasActive) {
        saveActiveTabLocation();
    }

    ChatArea* thread = nullptr;
    if (!removedEntry.rootId.isEmpty()) {
        thread = findThreadForEntry(removedEntry);
        if (thread && thread->property("threadTabbed").toBool()) {
            thread->hide();
            if (navigationSurfaceStack
                && navigationSurfaceStack->indexOf(thread) >= 0) {
                navigationSurfaceStack->removeWidget(thread);
            }
            thread->setProperty("threadTabbed", false);
        }
    }

    int nextIndex = -1;
    {
        QSignalBlocker blocker(navigationTabs);
        tabModel.remove(index);
        navigationTabs->removeTab(index);

        if (tabModel.isEmpty()) {
            Location fallback;
            if (!removedEntry.rootId.isEmpty() && ThreadNavigation::currentTab()) {
                const bool openParent = closeThread && MLOptions::instance()->value<bool>(
                    THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
                if (!openParent) {
                    const auto history = historySession()->snapshot().back;
                    for (auto it = history.crbegin(); it != history.crend(); ++it) {
                        auto* owner = window.navigationAccount(it->accountId);
                        if (it->isChat() && it->rootId.isEmpty() && owner && canPresentAccount(*owner)
                            && owner->storage()->getChannelById(it->channelId)) {
                            fallback = *it;
                            break;
                        }
                    }
                }
            } else if (ChatArea* channelArea = currentChannelPage()) {
                fallback = captureLocation(channelArea);
            }
            if (!fallback.valid()) {
                fallback.accountId = removedEntry.accountId;
                fallback.channelId = removedEntry.channelId;
            }
            nextIndex = appendNavigationTab(fallback);
        } else if (wasActive) {
            nextIndex = std::min(index, tabModel.count() - 1);
        } else {
            activeTabIndex -= activeTabIndex > index ? 1 : 0;
            nextIndex = activeTabIndex;
        }

        if (nextIndex >= 0) {
            navigationTabs->setCurrentIndex(nextIndex);
        }
    }

    refreshTabBarVisibility();

    if (thread) {
        if (closeThread) {
            if (activeArea == thread) activeArea = nullptr;
            thread->close();
            thread = nullptr;
        } else {
            updateThreadButton(thread);
        }
    }

    if (wasActive && nextIndex >= 0) {
        activeTabIndex = -1;
        activateTab(nextIndex);
    }
}

void NavigationUiController::focusCentralTimeline()
{
    auto* area = centralTabArea();
    if (!area || !area->isVisible()) return;
    if (auto* log = area->chatLog())
        log->setFocus(Qt::OtherFocusReason);
}

void NavigationUiController::closeTab(int index)
{
    const auto* entry = tabModel.at(index);
    const bool closingActiveThread = index == activeTabIndex && entry && !entry->rootId.isEmpty();
    removeTab(index, true);
    if (closingActiveThread) focusCentralTimeline();
    scheduleSessionSave();
}

void NavigationUiController::tabifyThread(ChatArea* area, int tabIndex)
{
    if (!area || !area->isThread || !navigationSurfaceStack) {
        return;
    }

    ensureThreadButton(area);

    const bool wasDockedCurrent =
        threadStack && threadStack->currentWidget() == area;
    area->hide();
    if (threadStack && threadStack->indexOf(area) >= 0) {
        threadStack->removeWidget(area);
        if (wasDockedCurrent) {
            hideThreadPane();
        }
    }

    if (area->isWindow() || area->parentWidget() != navigationSurfaceStack) {
        area->setParent(navigationSurfaceStack, Qt::Widget);
    }
    if (navigationSurfaceStack->indexOf(area) < 0) {
        navigationSurfaceStack->addWidget(area);
    }

    area->setProperty("threadDetached", false);
    area->setProperty("threadTabbed", true);
    area->setSplitterEdgeGutters(false, false);
    navigationSurfaceStack->setCurrentWidget(area);
    area->show();

    activeTabIndex = tabIndex;
    updateThreadButton(area);
    recordArea(area);
    syncSplitterEdgeGutters();
}

bool NavigationUiController::activateExistingTab(
    Account& account, const QString& channelId, const QString& rootId, bool restoreBookmark)
{
    if (!canPresentAccount(account) || !navigationTabs || channelId.isEmpty())
        return false;

    int index = -1;
    const auto* activeEntry = tabModel.at(activeTabIndex);
    if (activeEntry
        && activeEntry->accountId == account.id()
        && activeEntry->channelId == channelId
        && activeEntry->rootId == rootId) {
        index = activeTabIndex;
    } else {
        index = tabModel.findDestination(channelId, rootId, account.id());
    }

    if (index < 0) {
        return false;
    }

    {
        QSignalBlocker blocker(navigationTabs);
        navigationTabs->setCurrentIndex(index);
    }
    activateTab(index, restoreBookmark);
    return true;
}

void NavigationUiController::openInTab(
    Account& account, const QString& channelId, const QString& rootId,
    const QString& postId, const QStringList& contextPostIds,
    bool reachedOldest, bool reachedNewest)
{
    if (!canPresentAccount(account)) return;
    BackendChannel* channel = account.storage()->getChannelById(channelId);
    if (!navigationTabs || !channel) {
        return;
    }

    ensureInitialTab();

    // The tab entry contains passive revisit state only. An explicit post target
    // must not be converted into a bookmark because bookmark restoration is
    // intentionally silent (no navigation highlight).
    Location destination;
    destination.accountId = account.id();
    destination.channelId = channelId;
    destination.rootId = rootId;

    // Keep the outgoing viewport unchanged until its bookmark is captured.
    // Making the second tab visible first shrinks ChatArea, moving the centre
    // onto the adjacent post and corrupting both tab and Back history anchors.
    const int index = appendNavigationTab(destination, true);
    if (index < 0) {
        return;
    }

    {
        QSignalBlocker blocker(navigationTabs);
        navigationTabs->setCurrentIndex(index);
    }
    activateTab(index, postId.isEmpty());

    if (postId.isEmpty()) {
        return;
    }

    // Use the exact explicit-post path used outside tabs. It owns context
    // installation, viewport locking and highlightPostWhenReady().
    if (auto* transport = backendForAccount(account.id())) {
        window.openChannelPostForBackend(*transport, channelId, postId, rootId, contextPostIds,
                                        reachedOldest, reachedNewest, false);
    } else if (!account.backend()) {
        auto* area = rootId.isEmpty() ? currentChannelPage()
            : findThreadForAccount(account, channelId, rootId);
        if (area && area->account() == &account && area->getChannel().id == channelId
            && area->lockNavigationToPost(postId, 0))
            area->highlightPostWhenReady(postId);
    }
}

void NavigationUiController::openCachedConversation(
    Account& account, const QString& channelId, const QString& rootId, const QString& postId)
{
    if (!canPresentAccount(account) || account.backend()
        || !account.storage()->getChannelById(channelId)) return;
    Location location;
    location.accountId = account.id();
    location.channelId = channelId;
    location.rootId = rootId;
    navigateTo(location);
    auto* area = rootId.isEmpty() ? currentChannelPage()
        : findThreadForAccount(account, channelId, rootId);
    if (rootId.isEmpty() && area && area->account() == &account
        && area->getChannel().id == channelId)
        presentChannel(area);
    if (!postId.isEmpty() && area && area->account() == &account
        && area->getChannel().id == channelId && area->lockNavigationToPost(postId, 0))
        area->highlightPostWhenReady(postId);
}

void NavigationUiController::recordArea(ChatArea* area)
{
    if (!area || !canPresentAccount(*area->account())) {
        return;
    }
    trackSessionArea(area);
    if (!area->property("headerNavigationConnected").toBool()) {
        connect(area, &ChatArea::searchInConversationRequested, this,
                [this, area](const QString& channelId) {
            if (auto* transport = area->session(); transport && canPresentBackend(*transport))
                window.openMessageSearchForBackend(*transport, channelId);
        });
        connect(area, &ChatArea::headerActionsChanged, this,
                [this, area] { ensureTabPinAction(area); });
        connect(area, &ChatArea::threadInCurrentTabRequested, this,
                [this, area](const QString& rootId) {
            auto& owner = *area->account();
            if (area != currentChannelPage() || !canPresentAccount(owner) || rootId.isEmpty()) return;
            owner.navigation().beginNavigation();
            Location target;
            target.accountId = owner.id();
            target.channelId = area->getChannel().id;
            target.rootId = rootId;
            openCurrentThread(target);
        });
        connect(area, &ChatArea::threadToggleRequested, this,
                [this, area](const QString& rootId) {
            auto& owner = *area->account();
            if (!canPresentAccount(owner) || rootId.isEmpty())
                return;
            const auto channelId = area->getChannel().id;
            auto* docked = threadStack && !threadStack->isHidden()
                ? qobject_cast<ChatArea*>(threadStack->currentWidget()) : nullptr;
            if (!ThreadNavigation::currentTab() && docked && docked->account() == &owner
                && docked->getChannel().id == channelId && docked->root_id == rootId) {
                owner.navigation().beginNavigation();
                closeThreadDockIfDifferent({}, {}, true);
                recordArea(area);
                return;
            }
            // The root was activated in its own timeline. Do not seek or
            // flash that timeline when only the thread pane should open.
            owner.navigation().openThread(channelId, rootId, false);
        });
        area->setProperty("headerNavigationConnected", true);
    }
    ensureTabPinAction(area);
    scheduleSessionSave();

    const Location next = captureLocation(area);
    if (!next.valid()) {
        return;
    }

    if (navigationTabs && !switchingTabs) {
        const int existingIndex =
            tabModel.findDestination(next.channelId, next.rootId, next.accountId);
        if (existingIndex >= 0 && existingIndex != activeTabIndex) {
            {
                QSignalBlocker blocker(navigationTabs);
                navigationTabs->setCurrentIndex(existingIndex);
            }
            activateTab(existingIndex);
            return;
        }

        if (area->isThread && area->property("threadTabbed").toBool()) {
            const int index = tabIndexForThread(area);
            if (index >= 0) {
                updateTab(index, next);
                activeTabIndex = index;
                QSignalBlocker blocker(navigationTabs);
                navigationTabs->setCurrentIndex(index);
            }
        } else if (!area->isThread) {
            int index = -1;
            if (existingIndex == activeTabIndex && activeTabIndex >= 0) {
                index = activeTabIndex;
                updateTab(index, next);
            } else if (tabModel.isEmpty()) {
                index = appendNavigationTab(next);
            } else {
                const auto* active = tabModel.at(activeTabIndex);
                if (active && !active->pinned && !active->rootId.isEmpty()
                    && ThreadNavigation::currentTab()) {
                    saveActiveTabLocation();
                    retireTabbedThread(activeTabIndex);
                    index = activeTabIndex;
                } else {
                    index = tabModel.findReusableChannelTab(activeTabIndex);
                }
                if (index >= 0) {
                    updateTab(index, next);
                } else {
                    index = appendNavigationTab(next);
                }
            }

            if (index >= 0) {
                activeTabIndex = index;
                QSignalBlocker blocker(navigationTabs);
                navigationTabs->setCurrentIndex(index);
                if (navigationSurfaceStack && mainStack) {
                    navigationSurfaceStack->setCurrentWidget(mainStack);
                }
            }
            updateTabPinAction(area);
        }
        refreshTabBarVisibility();
    }

    // A contextual thread click is one semantic navigation even when its
    // parent channel has to be admitted or switched first. Preserve the
    // outgoing Back entry until the requested thread is actually presented.
    if (pendingContextualThread) {
        if (!area->isThread
            && next.accountId == pendingContextualThread->accountId
            && next.channelId == pendingContextualThread->channelId) {
            return;
        }
        if (next.sameDestination(*pendingContextualThread)) {
            pendingContextualThread.reset();
        }
    }

    // Deferred channel activation records can arrive after
    // the thread is already docked. They must not rewrite the active thread
    // location as its parent channel and add a phantom Back step.
    if (!area->isThread && !replayingHistory && currentLocation.isChat()
        && !currentLocation.rootId.isEmpty()
        && currentLocation.accountId == next.accountId
        && currentLocation.channelId == next.channelId
        && threadStack && !threadStack->isHidden()) {
        auto* docked = qobject_cast<ChatArea*>(threadStack->currentWidget());
        if (docked && docked->account() == area->account()
            && docked->root_id == currentLocation.rootId
            && docked->getChannel().id == next.channelId) {
            return;
        }
    }

    // Back/Forward can also activate a parent before restoring its dock.
    if (pendingHistoryThread && !area->isThread
        && next.accountId == pendingHistoryThread->accountId
        && next.channelId == pendingHistoryThread->channelId) {
        return;
    }
    recordLocation(next, area);
}

void NavigationUiController::presentCollection(PostCollectionView* page)
{
    if (page && mainStack && mainStack->currentWidget() != page) {
        mainStack->setCurrentWidget(page);
        return; // currentChanged completes presentation.
    }
    // A thread tab can cover an unchanged main stack. Reopening its current
    // collection must restore the surface even without currentChanged.
    if (page) recordCollection(page);
    if (!switchingTabs && navigationSurfaceStack && mainStack)
        navigationSurfaceStack->setCurrentWidget(mainStack);
    refreshTabBarVisibility(false);
}

void NavigationUiController::recordCollection(PostCollectionView* page)
{
    const Location next = captureCollection(page);
    if (!next.valid() || next.isChat()
        || window.navigationAccount(next.accountId) != page->account()
        || (hasBoundView() && !viewNavigationSession->allowsAccount(next.accountId))) {
        return;
    }
    recordLocation(next, nullptr);
}

void NavigationUiController::recordLocation(const Location& next, ChatArea* area)
{
    if (!next.valid()) return;
    // Session restore may temporarily activate a channel before applying its
    // saved tab and history snapshot. Those QWidget events are presentation
    // activity, not new navigation; they must not rewrite the owning model.
    if (restoringSession || applyingViewSession
        || (viewNavigationSession && !sessionRestored)) {
        currentLocation = next;
        activeArea = area;
        return;
    }
    if (pendingHistoryThread
        && (!next.isChat() || next.accountId != pendingHistoryThread->accountId
            || next.channelId != pendingHistoryThread->channelId)) {
        window.beginSemanticNavigation();
        pendingHistoryThread.reset();
    }

    auto* session = historySession();
    if (!currentLocation.valid()) {
        currentLocation = next;
        activeArea = area;
        if (!replayingHistory)
            session->recordVisit(semanticLocation(next));
        updateHistoryButtons();
        return;
    }
    if (currentLocation.sameDestination(next)) {
        currentLocation = next;
        activeArea = area;
        session->updateCurrentBookmark(semanticLocation(next));
        updateHistoryButtons();
        return;
    }

    // Record the outgoing semantic anchor while its ChatArea still exists.
    // Only the session stores the Back/Forward stacks.
    if (activeArea && currentLocation.isChat()) {
        const Location latest = captureLocation(activeArea);
        if (latest.valid() && currentLocation.sameDestination(latest))
            currentLocation = latest;
    }
    if (!replayingHistory) {
        session->updateCurrentBookmark(semanticLocation(currentLocation));
        session->recordVisit(semanticLocation(next));
    } else {
        // A Back/Forward transition already updated the model history.
        session->updateCurrentBookmark(semanticLocation(next));
    }
    currentLocation = next;
    activeArea = area;
    updateHistoryButtons();
}

void NavigationUiController::updateHistoryButtons()
{
    auto* session = historySession();
    if (backButton) backButton->setEnabled(session->canGoBack());
    if (forwardButton) forwardButton->setEnabled(session->canGoForward());
    syncViewSession();
}

void NavigationUiController::goBack()
{
    auto* session = historySession();
    if (!session->canGoBack()) return;
    pendingHistoryThread.reset();
    pendingContextualThread.reset();
    window.beginSemanticNavigation();

    if (activeArea && currentLocation.isChat()) {
        const Location latest = captureLocation(activeArea);
        if (latest.valid() && currentLocation.sameDestination(latest))
            currentLocation = latest;
    }
    if (currentLocation.valid())
        session->updateCurrentBookmark(semanticLocation(currentLocation));

    const auto target = session->goBack();
    if (!target) return;
    Location destination;
    if (!presentationLocation(*target, destination)) return;
    replayingHistory = true;
    navigateTo(destination);
    replayingHistory = false;
    updateHistoryButtons();
}

void NavigationUiController::goForward()
{
    auto* session = historySession();
    if (!session->canGoForward()) return;
    pendingHistoryThread.reset();
    pendingContextualThread.reset();
    window.beginSemanticNavigation();

    if (activeArea && currentLocation.isChat()) {
        const Location latest = captureLocation(activeArea);
        if (latest.valid() && currentLocation.sameDestination(latest))
            currentLocation = latest;
    }
    if (currentLocation.valid())
        session->updateCurrentBookmark(semanticLocation(currentLocation));

    const auto target = session->goForward();
    if (!target) return;
    Location destination;
    if (!presentationLocation(*target, destination)) return;
    replayingHistory = true;
    navigateTo(destination);
    replayingHistory = false;
    updateHistoryButtons();
}

void NavigationUiController::showEmptyConversation()
{
    if (!mainStack) return;
    if (auto* previous = currentChannelPage())
        previous->onDeactivate();
    closeThreadDockIfDifferent({}, {}, true);
    if (!emptyConversation) {
        emptyConversation = new QWidget(mainStack);
        emptyConversation->setObjectName(QStringLiteral("emptyConversationPage"));
        mainStack->addWidget(emptyConversation);
    }
    if (navigationSurfaceStack)
        navigationSurfaceStack->setCurrentWidget(mainStack);
    mainStack->setCurrentWidget(emptyConversation);
    activeArea = nullptr;
}

void NavigationUiController::navigateTo(const Location& location)
{
    if (!location.valid()) return;
    if (hasBoundView() && !viewNavigationSession->allowsAccount(location.accountId)) return;
    if (!location.isChat()) {
        PostCollectionView* page = findCollection(location);
        if (!page || !mainStack) {
            return;
        }
        presentCollection(page);
        mainStack->show();
        currentLocation = location;
        activeArea = nullptr;
        return;
    }

    Backend* sourceBackend = backendForAccount(location.accountId);
    auto* account = window.navigationAccount(location.accountId);
    if (!account || !canPresentAccount(*account)) {
        if (hasBoundView() && viewNavigationSession->allowsAccount(location.accountId)) {
            showEmptyConversation();
            recordLocation(location, nullptr);
        }
        return;
    }

    BackendChannel* channel = account->storage()->getChannelById(location.channelId);
    if (!channel) {
        if (hasBoundView()) {
            showEmptyConversation();
            recordLocation(location, nullptr);
        }
        return;
    }

    ChatArea* area = nullptr;
    if (location.rootId.isEmpty()) {
        area = activateChannel(*account, *channel);
        if (!area || &area->getChannel() != channel) {
            return;
        }
        // Only history replay can explicitly restore a channel without its
        // own dock. Ordinary cross-channel retirement belongs to the host.
        if (replayingHistory && MLOptions::instance()->value<bool>(
                THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT))
            closeThreadDockIfDifferent({}, {}, true);
        recordArea(area);
    } else {
        // A Back/Forward target already represented by a thread-only tab must
        // activate that tab, not reconstruct the thread as a foreign dock.
        const int existingThreadTab = tabModel.findDestination(
            location.channelId, location.rootId, location.accountId);
        if (existingThreadTab >= 0) {
            activateTab(existingThreadTab, location.postId.isEmpty());
            currentLocation = location;
            activeArea = findThreadForAccount(*account, location.channelId, location.rootId);
            if (activeArea && !location.postId.isEmpty()) {
                restoreSessionBookmark(activeArea, location.postId,
                                       location.viewportAnchor);
            }
            return;
        }

        area = findThreadForAccount(*account, location.channelId, location.rootId);
        const bool independentThread =
            area && (area->property("threadTabbed").toBool()
                     || area->property("threadDetached").toBool());
        const bool contextualMode = MLOptions::instance()->value<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL,
            THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
        if (!independentThread && ThreadNavigation::currentTab() && openCurrentThread(location)) return;
        const bool needsParentTab = chooseThreadParentTab(
            contextualMode, tabModel, activeTabIndex,
            location.channelId, location.rootId, location.accountId).route != ThreadParentTabRoute::KeepCurrent;
        if (!independentThread
            && (needsParentTab
                || shouldOpenParentChannelForThread(*account, location.channelId))) {
            // History must obey the same cross-channel tab invariant as
            // regular navigation, even when starting from a thread-only tab.
            // MainWindow handles asynchronous channel admission and restores
            // the pending bookmark after the parent channel settles.
            if (sourceBackend) {
                pendingHistoryThread = location;
                currentLocation = location;
                activeArea = nullptr;
                window.openChannelPostForBackend(*sourceBackend, location.channelId, QString(), location.rootId,
                                                {}, false, false, true);
                return;
            }
            // The cached parent needs no asynchronous network admission.
            selectContextualThreadTab(*account, location.channelId, location.rootId);
            auto* parent = activateChannel(*account, *channel);
            if (!parent || &parent->getChannel() != channel) {
                pendingContextualThread.reset();
                return;
            }
            presentChannel(parent);
            area = findThreadForAccount(*account, location.channelId, location.rootId);
        }
        if (!area) {
            ChatArea* parent = currentChannelPage();
            if (!parent || &parent->getChannel() != channel) {
                parent = nullptr;
            }
            area = new ChatArea(account, *channel, location.rootId, parent,
                channelTree ? channelTree->teamContextFor(*channel) : QString());
            if (parent)
                parent->threadsAreas.insert(area);
        }
        if (area)
            presentThread(area);
    }

    // activateTab() may display the parent channel as a preparation step for
    // an ordinary thread click. Do not replace its actual history origin.
    if (!(pendingContextualThread && location.rootId.isEmpty()
          && location.accountId == pendingContextualThread->accountId
          && location.channelId == pendingContextualThread->channelId)) {
        currentLocation = location;
        activeArea = area;
    }
    if (location.postId.isEmpty() || !area) {
        return;
    }

    // Passive bookmarks resolve cold bodies without flashing a permalink or
    // changing the current semantic destination.
    restoreSessionBookmark(area, location.postId, location.viewportAnchor);
}

bool NavigationUiController::isConversationVisible(
    const QString& channelId, const QString& rootId) const
{
    const Backend* owner = backend();
    return owner && isConversationVisible(*owner, channelId, rootId);
}

bool NavigationUiController::isConversationVisible(
    const Backend& source, const QString& channelId, const QString& rootId) const
{
    ChatArea* area = nullptr;
    if (rootId.isEmpty()) {
        // A docked thread may be active while its parent channel remains
        // visible in the adjacent central surface.
        area = mainStack
            ? qobject_cast<ChatArea*>(mainStack->currentWidget()) : nullptr;
        if (!area || area->isThread) return false;
    } else {
        area = findThreadForBackend(source, channelId, rootId);
    }

    if (!area || area->session() != &source || area->getChannel().id != channelId
        || !area->isVisible() || !area->window()) {
        return false;
    }
    // QWidget::isActiveWindow() alone is not sufficient: all widgets inside
    // an inactive QStackedWidget may still belong to the active top-level
    // window. isVisible() is the second, essential half of this check.
    return area->window()->isActiveWindow();
}

ChatArea* NavigationUiController::findThread(const QString& channelId,
                                             const QString& rootId) const
{
    const Backend* owner = backend();
    return owner ? findThreadForBackend(*owner, channelId, rootId) : nullptr;
}

ChatArea* NavigationUiController::findThreadForEntry(const NavigationTabsModel::Entry& entry) const
{
    auto* account = window.navigationAccount(entry.accountId);
    return account ? findThreadForAccount(*account, entry.channelId, entry.rootId) : nullptr;
}

ChatArea* NavigationUiController::findThreadForBackend(
    const Backend& owner, const QString& channelId, const QString& rootId) const
{
    auto* account = window.navigationAccount(accountIdForBackend(owner));
    auto* area = account ? findThreadForAccount(*account, channelId, rootId) : nullptr;
    return area && area->session() == &owner ? area : nullptr;
}

ChatArea* NavigationUiController::findThreadForAccount(
    Account& account, const QString& channelId, const QString& rootId) const
{
    if (channelId.isEmpty() || rootId.isEmpty())
        return nullptr;

    const auto matches = [&account, &channelId, &rootId](ChatArea* area) {
        return area && area->account() == &account
            && area->isThread && area->root_id == rootId
            && area->getChannel().id == channelId;
    };

    // The two stacks own embedded thread presentations. A removed widget
    // is not an open thread, regardless of whether QObject destruction has
    // completed in the current event loop.
    for (QStackedWidget* stack : {navigationSurfaceStack, threadStack}) {
        if (!stack) continue;
        for (int i = 0; i < stack->count(); ++i) {
            auto* area = qobject_cast<ChatArea*>(stack->widget(i));
            if (matches(area)) return area;
        }
    }

    // Detached threads have independent QWidget lifetimes and are the only
    // valid thread presentations outside those stacks.
    for (QWidget* topLevelWidget : QApplication::topLevelWidgets()) {
        auto* area = qobject_cast<ChatArea*>(topLevelWidget);
        if (matches(area) && area->property("threadDetached").toBool()
            && area->isVisible()) {
            return area;
        }
    }
    return nullptr;
}

void NavigationUiController::ensureTabPinAction(ChatArea* area)
{
    if (!area) {
        return;
    }

    QMenu* menu = area->headerActionsMenu();
    if (!menu) {
        return;
    }

    auto* action = area->findChild<QAction*>(QStringLiteral("tabPinAction"));
    if (!action) {
        action = new QAction(area);
        action->setObjectName(QStringLiteral("tabPinAction"));
        // A checkable QAction makes QMenu reserve a checkmark column,
        // shifting every other menu item. Use the existing pin-tab icon
        // and a Pin/Unpin label instead.
        IconUtils::setMenuActionIcon(*action, QStringLiteral(":/icons/tab-pin"));


        connect(action, &QAction::triggered, this,
                [this, area] {
            const int index = tabModel.findDestination(
                area->getChannel().id, area->root_id, area->account()->id());
            if (const auto* entry = tabModel.at(index);
                entry && (!area->isThread || area->property("threadTabbed").toBool())) {
                tabModel.setPinned(index, !entry->pinned);
                scheduleSessionSave();
            }
            updateTabPinAction(area);
        });
    }

    // The menu can be rebuilt without replacing the ChatArea or its action.
    if (!menu->actions().contains(action)) {
        QAction* before = nullptr;
        for (QAction* candidate : menu->actions()) {
            if (candidate
                && candidate->objectName() == QStringLiteral("searchConversationAction")) {
                before = candidate;
                break;
            }
        }
        if (before) {
            menu->insertAction(before, action);
        } else {
            menu->addAction(action);
        }
    }
    updateTabPinAction(area);
}

void NavigationUiController::updateTabPinAction(ChatArea* area)
{
    if (!area) {
        return;
    }

    auto* action = area->findChild<QAction*>(QStringLiteral("tabPinAction"));
    if (!action) {
        return;
    }

    const int index = tabModel.findDestination(area->getChannel().id, area->root_id,
                                               area->account()->id());
    const auto* entry = tabModel.at(index);
    const bool available = entry && (!area->isThread || area->property("threadTabbed").toBool());
    const bool pinned = available && entry->pinned;

    action->setVisible(available);
    action->setEnabled(available);
    action->setText(pinned ? tr("Unpin tab") : tr("Pin tab"));
}

void NavigationUiController::ensureThreadButton(ChatArea* area)
{
    if (!area || !area->isThread) {
        return;
    }
    trackSessionArea(area);

    auto* layout = area->findChild<QHBoxLayout*>(QStringLiteral("propertieslLayout"));
    if (!layout) {
        return;
    }

    auto addHeaderButton = [area, layout](QToolButton* button) {
        auto* actionsButton = area->findChild<QToolButton*>(
            QStringLiteral("chatActionsButton"));
        const int actionsIndex = actionsButton ? layout->indexOf(actionsButton) : -1;
        if (actionsIndex >= 0) {
            layout->insertWidget(actionsIndex, button, 0, Qt::AlignVCenter);
        } else {
            layout->addWidget(button, 0, Qt::AlignVCenter);
        }
    };

    auto* tabButton = area->findChild<QToolButton*>(
        QStringLiteral("threadTabButton"));
    if (!tabButton) {
        tabButton = new ThemeToolButton(area);
        tabButton->setObjectName(QStringLiteral("threadTabButton"));
        tabButton->setAutoRaise(true);
        tabButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        sizeInterfaceAction(tabButton, 16);
        tabButton->setCursor(Qt::PointingHandCursor);
        addHeaderButton(tabButton);

        connect(tabButton, &QToolButton::clicked, this, [this, area] {
            QPointer<ChatArea> guard(area);
            QTimer::singleShot(0, this, [this, guard] {
                if (!guard) {
                    return;
                }
                if (guard->property("threadTabbed").toBool()) {
                    attachThread(guard);
                    return;
                }
                guard->account()->navigation().openThreadInTab(
                    guard->getChannel().id, guard->root_id);
            });
        });
    }

    auto* presentationButton = area->findChild<QToolButton*>(
        QStringLiteral("threadPresentationButton"));
    if (!presentationButton) {
        presentationButton = new ThemeToolButton(area);
        presentationButton->setObjectName(QStringLiteral("threadPresentationButton"));
        presentationButton->setAutoRaise(true);
        presentationButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        sizeInterfaceAction(presentationButton, 16);
        presentationButton->setCursor(Qt::PointingHandCursor);
        addHeaderButton(presentationButton);

        connect(presentationButton, &QToolButton::clicked, this, [this, area] {
            QPointer<ChatArea> guard(area);
            QTimer::singleShot(0, this, [this, guard] {
                if (!guard) {
                    return;
                }
                if (guard->property("threadDetached").toBool()) {
                    attachThread(guard);
                } else {
                    detachThread(guard);
                }
            });
        });
    }

    auto* closeButton = area->findChild<QToolButton*>(QStringLiteral("threadCloseButton"));
    if (!closeButton) {
        closeButton = makeCloseButton(area, tr("Close thread"));
        closeButton->setObjectName(QStringLiteral("threadCloseButton"));
        closeButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        sizeInterfaceAction(closeButton, 16);
        addHeaderButton(closeButton);

        connect(area, &ChatArea::headerPaletteChanged, this, [this, area] {
            refreshThreadButtonIcons(area);
        });
        threadCloseOwners.insert(area);
        connect(area, &QObject::destroyed, this, [this, area] {
            threadCloseOwners.remove(area);
        });
        connect(closeButton, &QToolButton::clicked, this, [this, area] {
            closeThreadFromUi(area);
        });
    }

    updateThreadButton(area);
}

void NavigationUiController::updateThreadButton(ChatArea* area)
{
    if (!area) {
        return;
    }
    updateTabPinAction(area);
    auto* button = area->findChild<QToolButton*>(
        QStringLiteral("threadPresentationButton"));
    if (!button) {
        return;
    }

    const bool detached = area->property("threadDetached").toBool();
    const QString label = detached ? tr("Attach thread") : tr("Detach thread");
    button->setToolTip(label);
    button->setAccessibleName(label);

    if (auto* tabButton = area->findChild<QToolButton*>(
            QStringLiteral("threadTabButton"))) {
        const bool tabbed = area->property("threadTabbed").toBool();
        const QString tabLabel = tabbed ? tr("Attach thread")
                                       : tr("Open thread in new tab");
        tabButton->setToolTip(tabLabel);
        tabButton->setAccessibleName(tabLabel);
    }
    refreshThreadButtonIcons(area);
}

void NavigationUiController::refreshThreadButtonIcons(ChatArea* area)
{
    const auto& palette = area->headerPalette();
    if (auto* button = area->findChild<QToolButton*>(QStringLiteral("threadPresentationButton")))
        button->setIcon(threadHeaderIcon(palette, true));
    if (auto* button = area->findChild<QToolButton*>(QStringLiteral("threadTabButton")))
        button->setIcon(threadHeaderIcon(palette, false));
    if (auto* button = area->findChild<QToolButton*>(QStringLiteral("threadCloseButton")))
        button->setIcon(IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/close"),
                                                      palette.color(QPalette::ButtonText)));
}

void NavigationUiController::attachThread(ChatArea* area)
{
    if (!area || !threadStack || !contentSplitter) {
        return;
    }

    pendingShrink.reset();
    deferredDock.reset();
    ensureThreadButton(area);

    // Replacing an already visible dock must not reset a manually dragged
    // splitter. Only a hidden or collapsed pane is a new opening.
    const auto previousSizes = contentSplitter->sizes();
    const bool wasExpanded = !threadStack->isHidden()
        && previousSizes.size() == 2 && previousSizes.at(1) > 0;
    const int channelWidth = previousSizes.value(0);
    const bool resizeWindow = !wasExpanded && channelWidth > 0 && canResizeForThreadPane();
    // Capture the original screen and window chrome before revealing the dock.
    // Showing the new pane can change the top-level minimum size and geometry.
    const int frameWidthLimit = resizeWindow ? threadFrameWidthLimit() : 0;
    const int chrome = std::max(0, window.width() - contentSplitter->width());

    const int releasedTabIndex = releaseThreadFromTabSurface(area);
    if (releasedTabIndex >= 0) {
        // Removing the tab already selects the next central destination. Do not
        // force a channel tab here: a thread tab in the central surface is fully
        // compatible with another thread docked on the right.
        removeTab(releasedTabIndex, false);
    }

    if (auto* previous = qobject_cast<ChatArea*>(threadStack->currentWidget());
        previous && previous != area) {
        // Stacked widgets historically kept every previously opened dock
        // alive, causing hundreds of hidden timelines to be saved/restored.
        // Only the currently visible dock is a presentation; persist the
        // previous draft, then release its message list and residency leases.
        previous->onDeactivate();
        previous->retireThreadSource();
        previous->setSplitterEdgeGutters(false, false);
        previous->hide();
        threadStack->removeWidget(previous);
        if (activeArea == previous) activeArea = nullptr;
        previous->close(); // WA_DeleteOnClose; safe while signals unwind
    }

    area->hide();
    if (threadStack->indexOf(area) < 0) {
        area->setParent(threadStack, Qt::Widget);
        threadStack->addWidget(area);
    }
    area->setProperty("threadDetached", false);
    area->setProperty("threadTabbed", false);
    threadStack->setCurrentWidget(area);

    // Grow before revealing the dock and suppress intermediate painting.
    const bool updatesEnabled = window.updatesEnabled();
    if (!wasExpanded && updatesEnabled)
        window.setUpdatesEnabled(false);
    QWidget* preservedPane = resizeWindow ? contentSplitter->widget(0) : nullptr;
    const int previousMaximum = preservedPane ? preservedPane->maximumWidth() : 0;
    if (preservedPane)
        preservedPane->setMaximumWidth(std::min(previousMaximum, channelWidth));
    if (resizeWindow)
        resizeForThreadPane(true, channelWidth, chrome, frameWidthLimit);
    threadStack->show();
    area->show();
    syncSplitterEdgeGutters();
    if (!wasExpanded)
        contentSplitter->refresh();
    if (preservedPane)
        preservedPane->setMaximumWidth(previousMaximum);
    if (wasExpanded) {
        contentSplitter->setSizes(previousSizes);
    } else {
        const int available = contentSplitter->contentsRect().width()
            - contentSplitter->handleWidth();
        // Use the actual split before the first paint. A saved pane can
        // be wider than the channel, even with automatic resizing disabled.
        if (restoringDockWidth > 0 && restoringDockWidth < available) {
            contentSplitter->setSizes({available - restoringDockWidth, restoringDockWidth});
        } else {
            contentSplitter->setSizes(resizeWindow
                ? preservedChannelPaneSizes(available, channelWidth, threadStack->minimumWidth(),
                                            comfortableChatPaneWidth())
                : threadPaneSizes(available, comfortableChatPaneWidth()));
        }
    }
    if (!wasExpanded && updatesEnabled)
        window.setUpdatesEnabled(true);
    updateThreadButton(area);
    recordArea(area);
}

void NavigationUiController::detachThread(ChatArea* area)
{
    if (!area || !threadStack) {
        return;
    }

    const int releasedTabIndex = releaseThreadFromTabSurface(area);

    const bool wasCurrent = threadStack->currentWidget() == area;
    area->hide();
    if (threadStack->indexOf(area) >= 0) {
        threadStack->removeWidget(area);
    }

    area->setSplitterEdgeGutters(false, false);

    // Complete the QWidget state transition before removing the semantic tab.
    // removeTab() can then activate the replacement central tab without racing
    // another reparent of this thread.
    area->setParent(nullptr, Qt::Window);
    area->setAttribute(Qt::WA_DeleteOnClose, true);
    area->setProperty("threadDetached", true);
    area->setProperty("threadTabbed", false);
    if (viewNavigationSession)
        area->setProperty("navigationViewId", viewNavigationSession->viewId());
    updateThreadButton(area);

    if (releasedTabIndex >= 0) {
        removeTab(releasedTabIndex, false);
    }

    if (wasCurrent) {
        hideThreadPane();
    }
    syncSplitterEdgeGutters();
    area->show();
    area->raise();
    area->activateWindow();
    recordArea(area);
}

int NavigationUiController::comfortableChatPaneWidth() const
{
    auto* options = MLOptions::instance();
    QFont font;
    if (!font.fromString(options->value<QString>(CHAT_FONT, QApplication::font().toString())))
        font = QApplication::font();
    const int columns = std::clamp(options->value<int>(CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT),
                                   CHAT_BUBBLE_COLUMNS_MIN, CHAT_BUBBLE_COLUMNS_MAX);
    // The post presentation owns the reading-width calculation; add only
    // pane-level chrome here (ChatArea outer margins and vertical scrollbar).
    const int paneChrome = 2 * 2
        + window.style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, &window);
    return std::max(threadStack->minimumWidth(),
        PostWidget::comfortableTimelineWidth(font, contentSplitter.data(), columns) + paneChrome);
}

bool NavigationUiController::canResizeForThreadPane() const
{
    // Restoration (including a deferred View dock) already has an established
    // window geometry. Reopening it must not repeatedly grow the window.
    return MLOptions::instance()->value<bool>(THREAD_SIDEBAR_RESIZE_WINDOW,
                                             THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT)
        && contentSplitter && window.isVisible() && !window.isMinimized()
        && !window.isMaximized() && !window.isFullScreen() && !shuttingDown
        && !restoringSession && !applyingViewSession && window.screen();
}

int NavigationUiController::threadFrameWidthLimit() const
{
    const auto* screen = window.screen();
    if (!screen)
        return 0;
    const bool positionKnown = !QApplication::platformName().startsWith(QLatin1String("wayland"));
    return availableThreadFrameWidth(window.frameGeometry().left(),
                                     screen->availableGeometry(), positionKnown);
}

void NavigationUiController::resizeForThreadPane(bool opening, int channelWidth, int chrome,
                                                 int frameWidthLimit)
{
    if (frameWidthLimit <= 0)
        return;
    const int frameExtra = std::max(0, window.frameGeometry().width() - window.width());
    const int maxClient = std::min(window.maximumWidth(), std::max(0, frameWidthLimit - frameExtra));
    const int requested = threadWindowWidth(window.width(), window.width() - chrome,
        channelWidth, contentSplitter->handleWidth(), threadStack->minimumWidth(),
        comfortableChatPaneWidth(), maxClient, opening, restoringDockWidth);
    // The visible dock can impose a larger minimum than the original window.
    // Only exceed the screen limit if the actual widget minimum requires it.
    const int minimum = std::min(window.maximumWidth(),
        std::max(window.minimumWidth(), window.minimumSizeHint().width()));
    const int target = opening ? std::max(requested, minimum)
        : std::min(window.width(), std::max(requested, minimum));

    // Change only the size. In particular, Wayland compositors own the
    // global window position; do not attempt to move the window.
    if (target != window.width()) {
        const auto before = window.size();
        const bool returning = !opening && QGuiApplication::focusWindow() != window.windowHandle()
            && QApplication::platformName().startsWith(QLatin1String("wayland"));
        window.resize(target, window.height());
        // A transient can still own keyboard focus when its action closes
        // the dock. KWin may echo the old size with the next activation.
        if (returning && window.width() == target)
            pendingShrink = PendingShrink{before, target, QDeadlineTimer(1000)};
    }
    if (window.layout())
        window.layout()->activate();
    if (window.centralWidget() && window.centralWidget()->layout())
        window.centralWidget()->layout()->activate();
    if (contentHost && contentHost->layout())
        contentHost->layout()->activate();
}

void NavigationUiController::hideThreadPane()
{
    if (!threadStack || threadStack->isHidden())
        return;
    // Capture the real channel width before hiding the dock redistributes
    // its space. A manually collapsed dock has no pane width to remove.
    const auto sizes = contentSplitter ? contentSplitter->sizes() : QList<int>();
    const bool resizeWindow = sizes.value(0) > 0 && sizes.value(1) > 0
        && canResizeForThreadPane();
    const int frameWidthLimit = resizeWindow ? threadFrameWidthLimit() : 0;
    const int chrome = resizeWindow ? std::max(0, window.width() - contentSplitter->width()) : 0;
    const bool updatesEnabled = window.updatesEnabled();
    if (updatesEnabled)
        window.setUpdatesEnabled(false);
    QWidget* preservedPane = resizeWindow ? contentSplitter->widget(0) : nullptr;
    const int previousMaximum = preservedPane ? preservedPane->maximumWidth() : 0;
    if (preservedPane)
        preservedPane->setMaximumWidth(std::min(previousMaximum, sizes.value(0)));
    threadStack->hide();
    if (contentSplitter)
        contentSplitter->refresh();
    if (resizeWindow)
        resizeForThreadPane(false, sizes.value(0), chrome, frameWidthLimit);
    if (preservedPane) {
        preservedPane->setMaximumWidth(previousMaximum);
        contentSplitter->refresh();
    }
    if (updatesEnabled)
        window.setUpdatesEnabled(true);
}

void NavigationUiController::syncSplitterEdgeGutters()
{
    ChatArea* centralArea = nullptr;
    if (navigationSurfaceStack) {
        QWidget* centralSurface = navigationSurfaceStack->currentWidget();
        if (centralSurface == mainStack) {
            centralArea = mainStack
                ? qobject_cast<ChatArea*>(mainStack->currentWidget())
                : nullptr;
        } else {
            centralArea = qobject_cast<ChatArea*>(centralSurface);
        }
    } else if (mainStack) {
        centralArea = qobject_cast<ChatArea*>(mainStack->currentWidget());
    }

    auto* threadArea = threadStack
        ? qobject_cast<ChatArea*>(threadStack->currentWidget())
        : nullptr;
    const bool threadDocked = threadStack && !threadStack->isHidden()
        && threadArea && !threadArea->property("threadDetached").toBool();

    if (centralArea) {
        // Keep central content geometry independent of dock visibility.
        centralArea->setSplitterEdgeGutters(true, false);
    }
    if (threadArea && threadDocked) {
        threadArea->setSplitterEdgeGutters(true, false);
    }
}

bool NavigationUiController::hasIndependentThreadPresentation(
    Account& account, const QString& channelId, const QString& rootId) const
{
    if (!canPresentAccount(account) || channelId.isEmpty() || rootId.isEmpty())
        return false;
    const auto* active = tabModel.at(activeTabIndex);
    if (active && active->accountId == account.id()
        && active->channelId == channelId && active->rootId == rootId) {
        return true;
    }
    const ChatArea* thread = findThreadForAccount(account, channelId, rootId);
    return thread && thread->property("threadDetached").toBool();
}

void NavigationUiController::selectContextualThreadTab(
    Account& account, const QString& channelId, const QString& rootId, bool explicitParentPost)
{
    if (!canPresentAccount(account)
        || !navigationTabs || hasIndependentThreadPresentation(account, channelId, rootId)) return;
    Location target;
    target.accountId = account.id();
    target.channelId = channelId;
    target.rootId = rootId;
    if (ThreadNavigation::currentTab() && openCurrentThread(target)) return;
    if (!MLOptions::instance()->value<bool>(THREAD_SIDEBAR_FOLLOWS_CHANNEL,
                                           THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT)) return;
    ensureInitialTab();
    const auto decision = chooseThreadParentTab(
        true, tabModel, activeTabIndex, target.channelId, target.rootId, target.accountId);
    if (decision.route != ThreadParentTabRoute::KeepCurrent
        && !pendingHistoryThread
        && (!pendingContextualThread || !pendingContextualThread->sameDestination(target))) {
        pendingContextualThread = target;
    }
    if (decision.route == ThreadParentTabRoute::KeepCurrent) {
        return;
    }
    if (decision.route == ThreadParentTabRoute::ActivateExisting) {
        activateTab(decision.index, !explicitParentPost);
        return;
    }

    if (decision.route == ThreadParentTabRoute::ReuseUnpinned) {
        const auto* entry = tabModel.at(decision.index);
        if (!entry || entry->pinned) {
            return;
        }

        if (entry->rootId.isEmpty()) {
            // ChannelTree's existing recordArea() path already replaces the
            // current unpinned channel tab. Activate a different reusable
            // channel tab first, if needed, then let MainWindow open the
            // requested parent channel normally.
            if (decision.index != activeTabIndex) {
                activateTab(decision.index, !explicitParentPost);
            }
            return;
        }

        // An unpinned thread-only tab is reusable too. Its central ChatArea
        // must be retired before changing the semantic tab entry; otherwise
        // activateTab() would see the *new* channel identity and leave the
        // old thread view alive in navigationSurfaceStack.
        if (decision.index == activeTabIndex) {
            saveActiveTabLocation();
        }
        retireTabbedThread(decision.index);

        Location parent;
        parent.accountId = target.accountId;
        parent.channelId = channelId;
        updateTab(decision.index, parent);
        if (decision.index == activeTabIndex) {
            // Force a fresh channel presentation after replacing the current
            // thread-only entry, without snapshotting its retired view again.
            activeTabIndex = -1;
        }
        activateTab(decision.index, !explicitParentPost);
        scheduleSessionSave();
        return;
    }

    // All existing tabs are pinned: preserve them and create a separate tab
    // for the thread's parent channel. Explicit thread-only tabs bypass this.
    Location parent;
    parent.accountId = target.accountId;
    parent.channelId = channelId;
    const int index = appendNavigationTab(parent, true);
    if (index >= 0) {
        activateTab(index, !explicitParentPost);
    }
}

bool NavigationUiController::shouldOpenParentChannelForThread(
    Account& account, const QString& channelId) const
{
    if (!MLOptions::instance()->value<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL,
            THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT)) {
        return false;
    }

    const bool centralSurfaceIsMainStack = mainStack && navigationSurfaceStack
        && navigationSurfaceStack->currentWidget() == mainStack;
    auto* centralArea = centralSurfaceIsMainStack
        ? qobject_cast<ChatArea*>(mainStack->currentWidget()) : nullptr;
    return shouldOpenThreadParentChannel(true, centralSurfaceIsMainStack,
                                         centralArea ? centralArea->getChannel().id : QString(),
                                         channelId,
                                         centralArea ? centralArea->account()->id() : QString(),
                                         account.id());
}

void NavigationUiController::closeThreadDockIfDifferent(const QString& accountId,
                                                         const QString& channelId,
                                                         bool force)
{
    if (!threadStack || threadStack->isHidden()) return;
    auto* docked = qobject_cast<ChatArea*>(threadStack->currentWidget());
    if (!docked || (!force && !shouldCloseThreadDockForChannel(
            MLOptions::instance()->value<bool>(
                THREAD_SIDEBAR_FOLLOWS_CHANNEL,
                THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT),
            channelId, docked->getChannel().id, accountId,
            docked->account()->id()))) {
        return;
    }

    if (!force && !applyingViewSession && !restoringSession && !replayingHistory) {
        const int parent = tabModel.findDestination(
            docked->getChannel().id, {}, docked->account()->id());
        // Explicit targets may activate the channel after activateTab returns.
        if (parent >= 0 && parent != activeTabIndex) {
            const auto previous = captureLocation(docked);
            tabModel.setDock(parent, NavigationTabsModel::DockBookmark {
                previous.rootId, previous.postId, previous.viewportAnchor,
                contentSplitter ? contentSplitter->sizes().value(1) : 0});
        }
    }

    // Closing, rather than merely hiding, releases the old timeline and avoids
    // restoring an unrelated dock from the session snapshot. Drafts are saved
    // by the regular ChatArea deactivation path.
    closeThreadView(docked);
    scheduleSessionSave();
}

void NavigationUiController::closeThreadFromUi(ChatArea* area)
{
    if (!area) return;
    if (area->property("threadTabbed").toBool()) {
        const int index = tabIndexForThread(area);
        if (index >= 0) {
            closeTab(index);
            return;
        }
    }

    const bool wasActive = activeArea == area;
    closeThreadView(area);
    if (wasActive) {
        // A new tab can already own the surface when the queued close settles.
        const QPointer<ChatArea> channel = currentChannelPage();
        QTimer::singleShot(0, this, [this, channel] {
            if (!shuttingDown && channel && centralTabArea() == channel && !activeArea)
                recordArea(channel);
        });
    }
}

ChatArea* NavigationUiController::escapeThread(QWidget* target) const
{
    if (!target) return nullptr;
    if (target->window() != &window) {
        auto* detached = qobject_cast<ChatArea*>(target->window());
        return detached && threadCloseOwners.contains(detached)
            && detached->isThread && detached->isVisible()
            && detached->property("threadDetached").toBool() ? detached : nullptr;
    }

    auto* central = centralTabArea();
    const bool visibleThreadTab = central && central->isThread && central->isVisible();
    if (visibleThreadTab && (central == target || central->isAncestorOf(target)))
        return central;
    if (threadStack && threadStack->isVisible()) {
        auto* docked = qobject_cast<ChatArea*>(threadStack->currentWidget());
        if (docked && docked->isThread && docked->isVisible()) return docked;
    }
    return visibleThreadTab ? central : nullptr;
}

void NavigationUiController::closeThreadView(ChatArea* area)
{
    const bool current = threadStack && threadStack->currentWidget() == area;
    if (current) {
        // Removing the last page can redistribute splitter space immediately.
        // Measure and shrink before either child changes visibility.
        hideThreadPane();
        area->onDeactivate();
    }
    if (threadStack && threadStack->indexOf(area) >= 0) {
        area->hide();
        threadStack->removeWidget(area);
    }
    area->setSplitterEdgeGutters(false, false);
    if (activeArea == area) activeArea = nullptr;
    area->close();
    if (current) {
        syncSplitterEdgeGutters();
        // Hiding the dock can move Qt focus to the first sidebar row.
        focusCentralTimeline();
    }
}

bool NavigationUiController::needsUnreadChannelContext(
    Account& account, const BackendChannel& channel, const QString& postId, const QString& rootId) const
{
    if (!mainStack || !canPresentAccount(account))
        return false;
    const auto& pages = ChannelPageHost::instance(*mainStack);
    auto* page = pages.pageFor(channel);
    if (!rootId.isEmpty()) {
        if (ThreadNavigation::currentTab()
            || hasIndependentThreadPresentation(account, channel.id, rootId)
            || tabModel.findDestination(channel.id, rootId, account.id()) >= 0)
            return false;
        if (pages.currentPage() && pages.currentPage() != page
            && !shouldOpenParentChannelForThread(account, channel.id))
            return false;
    }
    return !page || !page->hasChannelPostPosition(postId);
}

ChatArea* NavigationUiController::activateChannel(Account& account, BackendChannel& channel,
                                                   const ChannelPostTarget* target)
{
    if (!mainStack || !canPresentAccount(account)
        || account.storage()->channelMembershipUnconfirmed(channel.id)) return nullptr;
    if (!channelTree)
        return ChannelPageHost::instance(*mainStack).activate(account, channel, {}, target);
    return channelTree->activateConversation(account, channel,
        channelTree->selectChannelForAccount(channel.id, account.id()), target);
}

void NavigationUiController::editScheduledPost(Account& account, const QJsonObject& post)
{
    const auto channelId = post.value(QStringLiteral("channel_id")).toString();
    const auto rootId = post.value(QStringLiteral("root_id")).toString();
    if (!canPresentAccount(account) || !account.backend()
        || !account.storage()->getChannelById(channelId)
        || account.storage()->channelMembershipUnconfirmed(channelId))
        return;
    const QPointer<Account> owner(&account);
    if (rootId.isEmpty()) account.navigation().openChannel(channelId);
    else account.navigation().openThread(channelId, rootId);
    if (!owner) return;
    auto* area = rootId.isEmpty() ? currentChannelPage()
        : findThreadForAccount(*owner, channelId, rootId);
    if (area && area->account() == owner && area->getChannel().id == channelId
        && area->root_id == rootId && area->isVisible())
        area->editScheduledPost(post);
}

void NavigationUiController::presentChannel(ChatArea* area)
{
    if (!area || area->isThread) {
        return;
    }

    if (navigationSurfaceStack && mainStack) {
        navigationSurfaceStack->setCurrentWidget(mainStack);
        mainStack->show();
    }

    recordArea(area);
    refreshTabBarVisibility();
    syncSplitterEdgeGutters();
}

ChatArea* NavigationUiController::visibleParentForDock(ChatArea* thread) const
{
    if (!thread || pendingHistoryThread || !threadStack || threadStack->isHidden()
        || threadStack->currentWidget() != thread
        || (navigationSurfaceStack && navigationSurfaceStack->currentWidget() != mainStack))
        return nullptr;
    auto* parent = currentChannelPage();
    return parent && !parent->isThread && parent->account() == thread->account()
            && &parent->getChannel() == &thread->getChannel() ? parent : nullptr;
}

void NavigationUiController::presentThread(ChatArea* area)
{
    if (!area || !area->isThread) {
        return;
    }

    ensureThreadButton(area);
    if (area->property("threadTabbed").toBool()) {
        const int index = tabIndexForThread(area);
        if (index >= 0) {
            {
                QSignalBlocker blocker(navigationTabs);
                navigationTabs->setCurrentIndex(index);
            }
            activateTab(index);
        }
        return;
    }
    if (area->property("threadDetached").toBool()) {
        if (viewNavigationSession)
            area->setProperty("navigationViewId", viewNavigationSession->viewId());
        area->show();
        area->raise();
        area->activateWindow();
        recordArea(area);
        return;
    }

    const bool restoringHistory = pendingHistoryThread
        && pendingHistoryThread->accountId == area->account()->id()
        && pendingHistoryThread->channelId == area->getChannel().id
        && pendingHistoryThread->rootId == area->root_id;
    if (!restoringHistory) {
        pendingHistoryThread.reset();
        attachThread(area);
        return;
    }

    const Location target = *pendingHistoryThread;
    const bool wasReplaying = replayingHistory;
    replayingHistory = true;
    attachThread(area);
    replayingHistory = wasReplaying;
    currentLocation = target;
    activeArea = area;

    // MainWindow may call goToNewest() immediately after presenting a freshly
    // materialized thread. Apply the passive history bookmark afterwards so
    // its exact viewport anchor wins, without a permalink highlight.
    QPointer<ChatArea> guard(area);
    QTimer::singleShot(0, this, [this, guard, target] {
        if (!pendingHistoryThread
            || !pendingHistoryThread->sameDestination(target)) {
            return;
        }
        pendingHistoryThread.reset();
        if (guard && currentLocation.sameDestination(target)
            && !target.postId.isEmpty()) {
            restoreSessionBookmark(guard, target.postId, target.viewportAnchor);
        }
    });
}

bool NavigationUiController::eventFilter(QObject* watched, QEvent* event)
{
    if (shuttingDown)
        return QObject::eventFilter(watched, event);
    // Search/hints have their own scoped shortcuts. Native popups and modal
    // dialogs must keep Escape, and an active editor operation takes priority.
    if (event && event->type() == QEvent::KeyPress
        && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) {
        auto* key = static_cast<QKeyEvent*>(event);
        auto* target = qobject_cast<QWidget*>(watched);
        if (window.handleSidebarSearchKey(target, key)) {
            key->accept();
            return true;
        }
        if (key->key() == Qt::Key_Escape && key->modifiers() == Qt::NoModifier) {
            auto* collection = mainStack
                ? qobject_cast<PostCollectionView*>(mainStack->currentWidget()) : nullptr;
            if (collection && collection->isVisible() && target && target->window() == collection->window()
                && collection->viewMode() == PostCollectionView::Mode::Search) {
                auto* editor = dynamic_cast<InteractiveTextEdit*>(target);
                if (editor && editor->completionPopupVisible()) return false;
                if (!key->isAutoRepeat()) {
                    if (historySession()->canGoBack()) goBack();
                    else showEmptyConversation();
                }
                return true;
            }
            auto* thread = escapeThread(target);
            // Dragging across posts can leave focus in the composer or sidebar.
            // Only consider visible panes belonging to this window.
            const bool inMainWindow = target && target->window() == &window;
            if (key->isAutoRepeat() && (inMainWindow || thread)) {
                key->accept();
                return true;
            }
            auto* first = inMainWindow ? centralTabArea() : thread;
            auto* second = inMainWindow && threadStack && threadStack->isVisible()
                ? qobject_cast<ChatArea*>(threadStack->currentWidget()) : nullptr;
            if (second && (second == target || second->isAncestorOf(target)))
                std::swap(first, second);
            for (auto* area : {first, second}) {
                if (area && area->isVisible() && area->cancelMessageSelection()) {
                    key->accept();
                    return true;
                }
            }
            if (thread) {
                for (auto* parent = target; parent; parent = parent->parentWidget()) {
                    // The focused composer handles Escape first, including
                    // the idle transition to the timeline without losing drafts.
                    if (qobject_cast<OutgoingPostCreator*>(parent)) return false;
                    if (auto* area = qobject_cast<ChatArea*>(parent)) {
                        if (auto* editor = area->composer()) {
                            if (target->objectName() == QStringLiteral("sendButton")
                                && editor->isRecordingVoiceMessage()) return false;
                        }
                        break;
                    }
                }
                const QPointer<ChatArea> guard(thread);
                QTimer::singleShot(0, this, [this, guard] {
                    if (!shuttingDown && guard && guard->isVisible())
                        closeThreadFromUi(guard);
                });
                key->accept();
                return true;
            }
        }
    }
    if (pendingShrink && watched == &window && event && event->type() == QEvent::Resize) {
        const auto shrink = *pendingShrink;
        pendingShrink.reset();
        const auto* resize = static_cast<QResizeEvent*>(event);
        // Only the first native reversal of our exact resize qualifies.
        // A different size (including a manual resize) supersedes it.
        if (resize->spontaneous() && resize->size() == shrink.expanded
            && resize->oldSize().width() == shrink.target && !shrink.expiry.hasExpired()) {
            QMetaObject::invokeMethod(this, [this, shrink] {
                if (!shuttingDown && threadStack && threadStack->isHidden()
                    && window.size() == shrink.expanded && canResizeForThreadPane())
                    window.resize(shrink.target, window.height());
            }, Qt::QueuedConnection);
        }
    }
    if (event && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
        auto* area = qobject_cast<ChatArea*>(watched);
        if (area && area->property("sessionTracked").toBool()
            && area->property("threadDetached").toBool()) scheduleSessionSave();
    }
    if (watched == navigationTabs && event
        && event->type() == QEvent::MouseButtonRelease) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::MiddleButton) {
            const int index = navigationTabs->tabAt(mouse->pos());
            if (index >= 0) {
                // Thread tabs may need reparenting as they close. Let Qt finish
                // dispatching the tab-bar mouse gesture before changing parents.
                QTimer::singleShot(0, this, [this, index] { closeTab(index); });
                event->accept();
                return true;
            }
        }
    }

    if (event && event->type() == QEvent::Show) {
        auto* area = qobject_cast<ChatArea*>(watched);
        if (area && area->isThread
            && !area->property("threadDetached").toBool()
            && !area->property("threadTabbed").toBool()
            && (!threadStack || threadStack->indexOf(area) < 0)) {
            QPointer<ChatArea> guard(area);
            QTimer::singleShot(0, this, [this, guard] {
                if (guard
                    && !guard->property("threadDetached").toBool()
                    && !guard->property("threadTabbed").toBool()) {
                    attachThread(guard);
                }
            });
        }
    }

    return QObject::eventFilter(watched, event);
}

} // namespace Mattermost

