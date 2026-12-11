#include <QtTest>

#include <QHBoxLayout>
#include <QJsonObject>
#include <QMenu>
#include <QStandardPaths>
#include <QToolButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QWheelEvent>
#include <QContextMenuEvent>
#include <QVBoxLayout>

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/Storage.h"
#include "channel-tree/ChannelTree.h"
#include "options/MLOptions.h"
#include "ui/TeamSelectorLabel.h"
#include "ui/SidebarTabWidget.h"
#include <QAction>

using namespace Mattermost;

class TeamToolbarTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        // The production application sets identity before MLOptions creates
        // The Windows native settings store requires an organization name.
        QCoreApplication::setOrganizationName(QStringLiteral("MatterLeast-Tests"));
        QCoreApplication::setApplicationName(QStringLiteral("TeamToolbarTest"));
    }

    void narrowingTabsKeepsServersReachable()
    {
        SidebarTabWidget tabs;
        tabs.setDocumentMode(true);
        QPixmap icon(16, 16);
        icon.fill(Qt::blue);
        tabs.addTab(new QWidget, QIcon(icon), QString());
        tabs.addTab(new QWidget, QStringLiteral("Channels"));
        tabs.addTab(new QWidget, QStringLiteral("Unread"));
        tabs.addTab(new QWidget, QStringLiteral("Attention"));
        tabs.resize(600, 200);
        tabs.show();
        auto* bar = tabs.tabBar();
        QTRY_VERIFY(bar->isVisible());
        const int wide = bar->tabRect(1).width();
        tabs.resize(tabs.minimumSizeHint().width(), 200);
        QTRY_VERIFY(bar->tabRect(1).width() < wide);
        for (int i = 0; i < bar->count(); ++i) {
            QVERIFY(bar->rect().contains(bar->tabRect(i)));
        }
        tabs.setCurrentIndex(3);
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, bar->tabRect(0).center());
        QCOMPARE(tabs.currentIndex(), 0);
        QCOMPARE(bar->tabText(1), QStringLiteral("Channels"));
    }

    void mergedToolbarUsesExplicitAccountAndTeam()
    {
        AccountManager manager;
        auto& alice = AccountTestSession::createAccount(manager, QStringLiteral("alice"));
        auto& bob = AccountTestSession::createAccount(manager, QStringLiteral("bob"));
        auto aliceSession = AccountTestSession::create(alice);
        auto bobSession = AccountTestSession::create(bob);
        QWidget window;
        auto* layout = new QVBoxLayout(&window);
        auto* selector = new TeamSelectorLabel(&window);
        selector->setObjectName(QStringLiteral("teamSelectorLabel"));
        auto* tree = new ChannelTree(&window);
        tree->setObjectName(QStringLiteral("channelList"));
        layout->addWidget(selector);
        auto* toolbar = selector->createTeamToolbar(&window);
        layout->addWidget(toolbar);
        layout->addWidget(tree);
        QVERIFY(tree->registerAccount(alice));
        QVERIFY(tree->registerAccount(bob));
        QVERIFY(tree->setVisibleAccountRoots({alice.id(), bob.id()}));
        for (auto* session : {aliceSession.get(), bobSession.get()}) {
            auto* team = session->getStorage().addTeam(QJsonObject{
                {"id", "same-team"}, {"name", "same"}, {"display_name", "Same team"}
            });
            QVERIFY(team);
            tree->addTeam(*session, *team);
        }
        auto* add = toolbar->findChild<QToolButton*>(QStringLiteral("teamToolbarAdd"));
        QVERIFY(add && add->menu());
        auto* menu = add->menu();
        const auto refresh = [menu] { return QMetaObject::invokeMethod(menu, "aboutToShow"); };
        QVERIFY(refresh());
        auto* chats = menu->findChild<QAction*>(QStringLiteral("teamToolbarStartConversationAction"));
        auto* channels = menu->findChild<QAction*>(QStringLiteral("teamToolbarBrowseChannelsAction"));
        auto* teams = menu->findChild<QAction*>(QStringLiteral("teamToolbarAddTeamAction"));
        QVERIFY(chats && chats->isEnabled() && chats->menu());
        QVERIFY(channels && channels->isEnabled() && channels->menu());
        QVERIFY(teams && teams->isEnabled() && teams->menu());
        QCOMPARE(chats->menu()->actions().size(), 2);
        QCOMPARE(teams->menu()->actions().size(), 2);
        QCOMPARE(channels->menu()->actions().size(), 2);
        for (int i = 0; i < 2; ++i) {
            const auto id = i == 0 ? alice.id() : bob.id();
            QCOMPARE(chats->menu()->actions().at(i)->property("accountId").toString(), id);
            QCOMPARE(teams->menu()->actions().at(i)->property("accountId").toString(), id);
            auto* accountMenu = channels->menu()->actions().at(i);
            QVERIFY(accountMenu->menu());
            const auto actions = accountMenu->menu()->actions();
            QCOMPARE(actions.size(), 1);
            QCOMPARE(actions.first()->property("accountId").toString(), id);
            QCOMPARE(actions.first()->property("teamId").toString(), QStringLiteral("same-team"));
        }

        QVERIFY(refresh());
        QCOMPARE(channels->menu()->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly).size(), 2);
        auto* second = aliceSession->getStorage().addTeam(QJsonObject{
            {"id", "another-team"}, {"name", "another"}, {"display_name", "Another team"}
        });
        QVERIFY(second);
        tree->addTeam(*aliceSession, *second);
        selector->refreshPresentation();
        QTRY_COMPARE(toolbar->findChildren<QToolButton*>(QStringLiteral("teamToolbarTeamButton")).size(), 3);
        QVERIFY(TeamSelectorLabel::activateTeam(&window, QStringLiteral("another-team"), alice.id()));
        QCOMPARE(tree->selectedTeamForAccount(alice.id()), QStringLiteral("another-team"));
        QCOMPARE(tree->selectedTeamForAccount(bob.id()), QStringLiteral("same-team"));
        // Overflow scrolling must not change the per-account team selection.
        auto* strip = toolbar->findChild<QScrollArea*>(QStringLiteral("teamButtonScrollArea"));
        QVERIFY(strip);
        strip->setFixedWidth(90);
        window.show();
        auto* horizontal = strip->horizontalScrollBar();
        QTRY_VERIFY(horizontal->maximum() > 0);
        horizontal->setValue(horizontal->minimum());
        const QPoint pos = strip->viewport()->rect().center();
        QWheelEvent wheel(QPointF(pos), QPointF(strip->viewport()->mapToGlobal(pos)),
            QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(strip->viewport(), &wheel);
        QTRY_VERIFY(horizontal->value() > horizontal->minimum());
        QCOMPARE(tree->selectedTeamForAccount(alice.id()), QStringLiteral("another-team"));
        QCOMPARE(tree->selectedTeamForAccount(bob.id()), QStringLiteral("same-team"));
        QToolButton* other = nullptr;
        for (auto* button : toolbar->findChildren<QToolButton*>(QStringLiteral("teamToolbarTeamButton"))) {
            if (button->property("accountId").toString() == alice.id()
                && button->property("teamId").toString() == QLatin1String("same-team"))
                other = button;
        }
        QVERIFY(other);
        other->click();
        QCOMPARE(tree->selectedTeamForAccount(alice.id()), QStringLiteral("same-team"));
        QContextMenuEvent context(QContextMenuEvent::Mouse, pos, strip->viewport()->mapToGlobal(pos));
        QApplication::sendEvent(strip->viewport(), &context);
        auto* selection = toolbar->findChild<QMenu*>(QStringLiteral("teamToolbarSelectionMenu"));
        QVERIFY(selection);
        QCOMPARE(selection->actions().size(), 2);
        auto* accountMenu = selection->actions().first()->menu();
        QVERIFY(accountMenu);
        for (auto* action : accountMenu->actions()) {
            if (action->property("teamId").toString() == QLatin1String("another-team"))
                action->trigger();
        }
        selection->hide();
        QCOMPARE(tree->selectedTeamForAccount(alice.id()), QStringLiteral("another-team"));
        QCOMPARE(tree->selectedTeamForAccount(bob.id()), QStringLiteral("same-team"));
        const auto& roots = tree->sidebarModel()->teamRows();
        QVERIFY(tree->isNodeHidden(roots.value({alice.id(), QStringLiteral("same-team")})));
        QVERIFY(!tree->isNodeHidden(roots.value({bob.id(), QStringLiteral("same-team")})));
        bobSession.reset();
        QVERIFY(refresh());
        QCOMPARE(chats->menu()->actions().size(), 1);
        QCOMPARE(channels->menu()->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly).size(), 1);
        QCOMPARE(chats->menu()->actions().first()->property("accountId").toString(), alice.id());
        QVERIFY(tree->setVisibleAccountRoots({alice.id()}));
        selector->refreshPresentation();
        QVERIFY(refresh());
        QVERIFY(chats->isEnabled() && !chats->menu());
        QVERIFY(channels->isEnabled() && !channels->menu());
        QVERIFY(teams->isEnabled() && !teams->menu());
    }

    void teamButtonsSwitchAndPersistThroughExistingController()
    {
        auto* settings = MLOptions::instance();
        const QString key = QStringLiteral("sidebar/active_team_id");
        const QString previous = settings->value<QString>(key);
        const QString scopedKey = QStringLiteral("sidebar/active_team/toolbar");
        struct Restore {
            MLOptions* settings;
            QString key, previous, scopedKey, scopedPrevious;
            ~Restore() {
                settings->setValue(key, previous);
                settings->setValue(scopedKey, scopedPrevious);
            }
        } restore {settings, key, previous, scopedKey, settings->value<QString>(scopedKey)};
        settings->setValue(scopedKey, QString());
        settings->setValue(key, QStringLiteral("team-alpha"));
        QCOMPARE(settings->value<QString>(key), QStringLiteral("team-alpha"));

        SingleAccountTestSession fixture(QStringLiteral("toolbar"));
        auto& [manager, account, session, backend] = fixture;
        backend.getStorage().addUser(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("test-user")},
            {QStringLiteral("username"), QStringLiteral("test-user")}
        }, true);
        QWidget window;
        auto* layout = new QVBoxLayout(&window);
        auto* selector = new TeamSelectorLabel(&window);
        selector->setObjectName(QStringLiteral("teamSelectorLabel"));
        layout->addWidget(selector);
        auto* tree = new ChannelTree(&window);
        tree->setObjectName(QStringLiteral("channelList"));
        auto* unreadOnly = new QToolButton(&window);
        unreadOnly->setCheckable(true);
        unreadOnly->setObjectName(QStringLiteral("channelsUnreadFilterButton"));
        auto* toolbar = selector->createTeamToolbar(&window, unreadOnly);
        layout->addWidget(toolbar);
        QCOMPARE(unreadOnly->parentWidget(), toolbar);
        auto* toolbarLayout = qobject_cast<QHBoxLayout*>(toolbar->layout());
        QVERIFY(toolbarLayout);
        QCOMPARE(toolbarLayout->itemAt(0)->widget(), static_cast<QWidget*>(unreadOnly));
        layout->addWidget(tree);
        QVERIFY(tree->setVisibleAccountRoots({account.id()}));
        QVERIFY(tree->registerAccount(account));
        tree->populateSidebars(backend);

        auto addRoot = [&](const QString& id, const QString& display) {
            BackendTeam* team = backend.getStorage().addTeam(QJsonObject {
                {"id", id}, {"name", display}, {"display_name", display}
            });
            QVERIFY(team);
            tree->addTeam(backend, *team);
        };
        addRoot(QStringLiteral("team-alpha"), QStringLiteral("Alpha team"));
        addRoot(QStringLiteral("team-beta"), QStringLiteral("Beta team"));
        window.resize(320, 420);
        window.show();
        QTRY_COMPARE(toolbar->findChildren<QToolButton*>(
            QStringLiteral("teamToolbarTeamButton")).size(), 2);
        QCOMPARE(selector->activeTeamId(), QStringLiteral("team-alpha"));
        // Teams remain left-aligned directly after the unread toggle,
        // rather than floating in the center of the available strip.
        const auto buttons = toolbar->findChildren<QToolButton*>(
            QStringLiteral("teamToolbarTeamButton"));
        QVERIFY(!buttons.isEmpty());
        const QPoint firstButtonTopLeft = buttons.first()->mapTo(toolbar, QPoint(0, 0));
        const int unreadRight = unreadOnly->mapTo(
            toolbar, QPoint(unreadOnly->width(), 0)).x();
        QVERIFY(firstButtonTopLeft.x() >= unreadRight);
        QVERIFY2(firstButtonTopLeft.x() - unreadRight <= 30,
                 "Team pills must stay left-aligned after the unread toggle");

        QToolButton* beta = nullptr;
        for (QToolButton* button : toolbar->findChildren<QToolButton*>(
                 QStringLiteral("teamToolbarTeamButton"))) {
            if (button->property("teamId").toString() == QLatin1String("team-beta")) {
                beta = button;
            }
        }
        QVERIFY(beta);
        QVERIFY(!beta->isChecked());
        auto* add = toolbar->findChild<QToolButton*>(
            QStringLiteral("teamToolbarAdd"));
        QVERIFY(add);
        QVERIFY(!add->icon().isNull());
        QVERIFY(add->menu());
        QCOMPARE(add->popupMode(), QToolButton::InstantPopup);
        QVERIFY(!toolbar->findChild<QToolButton*>(QStringLiteral("teamToolbarBrowse")));
        QVERIFY(add->menu()->findChild<QAction*>(QStringLiteral("teamToolbarStartConversationAction")));
        QVERIFY(add->menu()->findChild<QAction*>(QStringLiteral("teamToolbarBrowseChannelsAction")));
        QVERIFY(add->menu()->findChild<QAction*>(QStringLiteral("teamToolbarAddTeamAction")));
        QVERIFY(!beta->text().isEmpty());
        QCOMPARE(beta->text(), QStringLiteral("Beta team"));
        QVERIFY(toolbar->findChild<QWidget*>(
            QStringLiteral("teamToolbarSeparator")));

        QTest::mouseClick(beta, Qt::LeftButton);
        QCOMPARE(selector->activeTeamId(), QStringLiteral("team-beta"));
        QCOMPARE(settings->value<QString>(key), QStringLiteral("team-beta"));
        QCOMPARE(tree->rootIndex().data(ChannelTree::ItemTeamIdRole).toString(),
                 QStringLiteral("team-beta"));
        QTRY_COMPARE(toolbar->findChildren<QToolButton*>(
            QStringLiteral("teamToolbarTeamButton")).size(), 2);
        bool betaChecked = false;
        for (QToolButton* button : toolbar->findChildren<QToolButton*>(
                 QStringLiteral("teamToolbarTeamButton"))) {
            if (button->property("teamId").toString() == QLatin1String("team-beta")) {
                betaChecked = button->isChecked();
            }
        }
        QVERIFY(betaChecked);

        QFont enlarged = window.font();
        enlarged.setPointSize(30);
        window.setFont(enlarged);
        QTRY_VERIFY(toolbar->height() >= toolbar->fontMetrics().height() + 14);
        for (auto* button : toolbar->findChildren<QToolButton*>(
                 QStringLiteral("teamToolbarTeamButton"))) {
            QVERIFY(button->height() >= button->fontMetrics().height() + 8);
        }
    }
};

QTEST_MAIN(TeamToolbarTest)
#include "TeamToolbarTest.moc"
