// SPDX-License-Identifier: MIT
#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "Settings.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/ChannelTree.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ComposerMetrics.h"
#include "options/AppearanceScheme.h"
#include "options/MLOptions.h"
#include "post-collection/PostCollectionView.h"
#include "ui/ApplicationAppearance.h"
#include "ui/FocusColor.h"
#include "ui/ServersSidebarPage.h"
#include "ui/ThemeIconWidgets.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

namespace Mattermost {

Account* MainWindow::destinationAccount() const
{
    auto* tree = ui->channelList;
    // A tab in a merged view can belong to a different server than the header.
    Account* account = nullptr;
    if (auto* collection = qobject_cast<PostCollectionView*>(ui->chatAreaStackedWidget->currentWidget()))
        account = collection->account();
    else if (auto* chat = tree->getCurrentPage())
        account = chat->account();
    if (account && tree->accountVisible(account->id()))
        return account;
    if (auto* selected = backendOrNull()) {
        auto* owner = navigationAccountForBackend(*selected);
        if (owner && tree->accountVisible(owner->id()))
            return owner;
    }
    return tree->accountForId(tree->boundAccountId());
}

void MainWindow::refreshDestinationBar()
{
    if (destinationButtons.isEmpty())
        return;
    auto* tree = ui->channelList;
    auto* account = destinationAccount();
    const QString id = account ? account->id() : QString();
    int active = SidebarItem::NoDestination;
    if (auto* page = qobject_cast<PostCollectionView*>(ui->chatAreaStackedWidget->currentWidget())) {
        if (account && page->account() == account) {
            switch (page->viewMode()) {
            case PostCollectionView::Mode::Saved: active = SidebarItem::SavedDestination; break;
            case PostCollectionView::Mode::Drafts: active = SidebarItem::DraftsDestination; break;
            case PostCollectionView::Mode::RecentMentions: active = SidebarItem::RecentMentionsDestination; break;
            default: break;
            }
        }
    } else if (auto* chat = tree->getCurrentPage()) {
        if (account && chat->account() == account
            && account->storage()->sidebarPersonalChannel() == &chat->getChannel())
            active = SidebarItem::PersonalDestination;
    }
    for (auto it = destinationButtons.cbegin(); it != destinationButtons.cend(); ++it) {
        auto* button = it.value();
        auto* row = tree->destinationRow(id, it.key());
        button->setEnabled(row || tree->visibleAccountRoots().size() > 1);
        button->setChecked(it.key() == active);
        QString title = button->accessibleName();
        if (it.key() == SidebarItem::DraftsDestination) {
            const int count = row ? row->data(SidebarItem::DraftCountRole).toInt() : 0;
            button->setProperty(ThemeIconCountProperty, count);
            button->update();
            if (count > 0)
                title += QStringLiteral(" (%1)").arg(count);
        }
        if (tree->visibleAccountRoots().size() > 1 && row) {
            auto* team = row->parentNode();
            auto* root = team ? team->parentNode() : nullptr;
            if (root && !root->text().isEmpty())
                title += QLatin1Char('\n') + root->text();
        }
        button->setToolTip(title);
        button->setAccessibleDescription(title);
    }
}

QWidget* MainWindow::createDestinationBar(QWidget* parent)
{
    auto* bar = new QWidget(parent);
    bar->setObjectName(QStringLiteral("sidebarDestinationBar"));
    auto* layout = new QVBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    setButtonZone(bar, ButtonZone::Destination);
    followApplicationAppearance(bar, [bar] {
        const auto& background = selectionColors().destinationBackground;
        QPalette palette;
        if (background.isValid()) palette.setColor(QPalette::Window, background);
        bar->setPalette(palette);
        bar->setAutoFillBackground(background.isValid());
    });
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(0);
    layout->addLayout(buttons);

    auto* tree = ui->channelList;
    const auto add = [&](int destination, const QString& name, const QString& title) {
        auto* button = new ThemeIconButton(bar);
        button->setObjectName(name);
        button->setAccessibleName(title);
        button->setProperty(ThemeIconToolbarProperty, true);
        button->setProperty(ThemeIconFullSelectionProperty, true);
        button->setCheckable(true);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        // The bookmark fills 13/16 of its canvas, the other glyphs about 18/24.
        sizeInterfaceAction(button, destination == SidebarItem::SavedDestination ? 19 : 21);
        buttons->addWidget(button, 1);
        destinationButtons.insert(destination, button);

        // Keep all account-scoped destinations reachable in merged views.
        const auto chooseAccount = [tree, button, destination] {
            auto* menu = new QMenu(button);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                auto* root = tree->topLevelItem(i);
                if (root->data(SidebarItem::KindRole).toInt() != SidebarItem::AccountRoot)
                    continue;
                const QString id = root->data(SidebarItem::AccountIdRole).toString();
                if (tree->destinationRow(id, destination))
                    menu->addAction(root->text(), tree, [tree, id, destination] {
                        tree->openDestination(id, destination);
                    });
            }
            if (menu->isEmpty())
                delete menu;
            else
                menu->popup(button->mapToGlobal(QPoint(0, -menu->sizeHint().height())));
        };
        button->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(button, &QWidget::customContextMenuRequested, button, chooseAccount);
        connect(button, &QPushButton::clicked, this, [this, tree, destination, chooseAccount] {
            auto* account = destinationAccount();
            if (account && tree->destinationRow(account->id(), destination))
                tree->openDestination(account->id(), destination);
            else
                chooseAccount();
            refreshDestinationBar();
        });
        return button;
    };
    add(SidebarItem::PersonalDestination, QStringLiteral("sidebarPersonal"), ChannelTree::tr("Personal"))
        ->setIcon(ChannelIcons::member());
    add(SidebarItem::DraftsDestination, QStringLiteral("sidebarDrafts"), ChannelTree::tr("Drafts"))
        ->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/edit"));
    add(SidebarItem::SavedDestination, QStringLiteral("sidebarSaved"), ChannelTree::tr("Saved"))
        ->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/bookmark"));
    add(SidebarItem::RecentMentionsDestination, QStringLiteral("sidebarMentions"), ChannelTree::tr("Recent Mentions"))
        ->setIcon(ChannelIcons::mentions());

    auto* chatFont = MLOptions::instance()->optionObject<QString>(CHAT_FONT, QApplication::font().toString());
    const auto resizeBar = [bar, chatFont] {
        QFont chat;
        const auto serialized = chatFont->value().toString();
        if (serialized.isEmpty() || !chat.fromString(serialized))
            chat = QApplication::font();
        // ChatArea has a two-pixel bottom margin and two pixels above the composer.
        bar->setFixedHeight(ComposerMetrics::defaultHeight(chat, QApplication::font()) + 4);
    };
    followInterfaceFont(bar, [resizeBar](const QFont&) { resizeBar(); });
    connect(chatFont, &MLOptionObject::changed, bar, resizeBar);
    connect(ui->chatAreaStackedWidget, &QStackedWidget::currentChanged, this, &MainWindow::refreshDestinationBar);
    connect(tree, &ChannelTree::teamSidebarPopulated, this, &MainWindow::refreshDestinationBar);
    connect(tree, &ChannelTree::teamSelectionChanged, this, &MainWindow::refreshDestinationBar);
    connect(tree->model(), &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex&, const QModelIndex&, const QVector<int>& roles) {
        if (roles.contains(SidebarItem::DraftCountRole))
            QTimer::singleShot(0, this, &MainWindow::refreshDestinationBar);
    });
    connect(tree->model(), &QAbstractItemModel::rowsRemoved, this, [this](const QModelIndex& parent) {
        if (!parent.isValid() || parent.data(SidebarItem::KindRole).toInt() == SidebarItem::AccountRoot)
            QTimer::singleShot(0, this, &MainWindow::refreshDestinationBar);
    });
    connect(tree->model(), &QAbstractItemModel::modelReset, this, &MainWindow::refreshDestinationBar);
    refreshDestinationBar();
    return bar;
}

void MainWindow::refreshSidebarBackground()
{
    const auto scheme = effectiveApplicationColorScheme();
    QPalette surface, tab;
    const auto headerRole = documentHeaderRole();
    if (headerRole != QPalette::Window) {
        const auto colors = AppearancePalette::forScheme(scheme);
        tab.setColor(headerRole, colors.sidebarHeader);
        tab.setColor(QPalette::ToolTipText, colors.sidebarHeaderText);
        if (!AppearanceScheme::desktopChatUsesBase(scheme, AppearanceCatalog::current()))
            surface.setColor(QPalette::Base, colors.sidebarBackground);
        surface.setColor(QPalette::Text, colors.sidebarText);
        if (colors.advancedSelection) surface.setColor(QPalette::Mid, colors.selection.sidebarDivider);
    }
    channelTabs->tabBar()->setPalette(tab);
    const auto header = documentHeaderPalette(channelTabs->tabBar()->palette());
    sidebarFilterRow->setPalette(header);
    if (serversPage) serversPage->applySidebarPalette(header, surface);
    QPalette filter;
    filter.setColor(QPalette::Base, Qt::transparent);
    for (auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        auto hint = sidebarFilterRow->palette().color(group, QPalette::PlaceholderText);
        hint.setAlphaF(hint.alphaF() * 0.78);
        filter.setColor(group, QPalette::PlaceholderText, hint);
    }
    sidebarFilterEdit->setPalette(filter);
    for (auto* toolbar : {unreadFilterButton->parentWidget(), _unreadFollowingButton->parentWidget()}) {
        toolbar->setPalette(header);
    }

    // Keep the frame, scroll bars and surrounding controls on their native palette.
    for (auto* viewport : {ui->channelList->viewport(), recentChannels->viewport()}) {
        // Breeze can disable filling when polishing a Window-role viewport.
        viewport->setAutoFillBackground(true);
        viewport->setPalette(surface);
    }
}

} // namespace Mattermost
