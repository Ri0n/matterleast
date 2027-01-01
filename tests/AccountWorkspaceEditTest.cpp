#include <QtTest>
#include <QAbstractItemModel>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QTimer>
#include <QFrame>
#include <QPushButton>
#include <QAbstractButton>
#include <QLayout>
#include <QTreeView>

#include "backend/AccountManager.h"
#include "backend/Account.h"
#include "ViewTabFixture.h"
#include "ui/ServersSidebarPage.h"
#include "workspaces/WorkspaceTreeModel.h"

using namespace Mattermost;

namespace {

WorkspaceLayout topology()
{
    WorkspaceLayout layout;
    layout.accounts = {
        {QStringLiteral("a"), QStringLiteral("Alpha"),
         QStringLiteral("https://one.example.org"),
         QStringLiteral("remote-a"), QStringLiteral("alpha")},
        {QStringLiteral("b"), QStringLiteral("Beta"),
         QStringLiteral("https://two.example.org"),
         QStringLiteral("remote-b"), QStringLiteral("beta")}
    };
    layout.profiles = {
        {QStringLiteral("both"), QStringLiteral("Simultaneous"),
         {QStringLiteral("a"), QStringLiteral("b")}}
    };
    layout.views = {
        {QStringLiteral("combined"), QStringLiteral("both"),
         QStringLiteral("Combined"), {QStringLiteral("a"), QStringLiteral("b")}},
        {QStringLiteral("second"), QStringLiteral("both"),
         QStringLiteral("Beta"), {QStringLiteral("b")}}
    };
    layout.activeViewId = QStringLiteral("combined");
    return layout;
}

} // namespace

class AccountWorkspaceEditTest final : public QObject
{
    Q_OBJECT
private slots:
    void openThreadTabLookupIncludesUnpinnedTabsInActiveProfile()
    {
        auto initial = topology();
        initial.views[0].id = QStringLiteral("notification-combined");
        initial.views[1].id = QStringLiteral("notification-secondary");
        initial.activeViewId = initial.views[0].id;
        initial.profiles.append({QStringLiteral("other-profile"), QStringLiteral("Other"),
                                 {QStringLiteral("b")}});
        initial.views.append({QStringLiteral("other-view"), QStringLiteral("other-profile"),
                              QStringLiteral("Other"), {QStringLiteral("b")}});
        QVERIFY(initial.validate());
        AccountManager manager;
        QVERIFY(manager.load(initial.toJson()));
        ViewNavigationSession::Location thread;
        thread.accountId = QStringLiteral("b");
        thread.channelId = QStringLiteral("channel");
        thread.rootId = QStringLiteral("root");
        auto* inactiveProfile = manager.viewSession(QStringLiteral("other-view"));
        QVERIFY(inactiveProfile);
        QVERIFY(Test::appendViewTab(*inactiveProfile, thread, QString(), true));
        QVERIFY(!manager.hasOpenThreadTab(thread.accountId, thread.channelId, thread.rootId));

        auto* inactiveView = manager.viewSession(QStringLiteral("notification-secondary"));
        QVERIFY(inactiveView);
        QVERIFY(Test::appendViewTab(*inactiveView, thread));
        auto state = inactiveView->snapshot();
        QVERIFY(manager.hasOpenThreadTab(thread.accountId, thread.channelId, thread.rootId));
        state.tabs[state.activeTab].pinned = true;
        QVERIFY(inactiveView->restoreSnapshot(state));
        QVERIFY(manager.hasOpenThreadTab(thread.accountId, thread.channelId, thread.rootId));
        QVERIFY(!manager.hasOpenThreadTab(QStringLiteral("a"), thread.channelId, thread.rootId));
        QVERIFY(!manager.hasOpenThreadTab(thread.accountId, QStringLiteral("other"), thread.rootId));
        QVERIFY(!manager.hasOpenThreadTab(thread.accountId, thread.channelId, QStringLiteral("other")));
        QVERIFY(!manager.hasOpenThreadTab(thread.accountId, thread.channelId, QString()));
        state.tabs[state.activeTab].pinned = false;
        QVERIFY(inactiveView->restoreSnapshot(state));
        QVERIFY(manager.hasOpenThreadTab(thread.accountId, thread.channelId, thread.rootId));
        QVERIFY(inactiveView->restoreSnapshot({}));
        QVERIFY(!manager.hasOpenThreadTab(thread.accountId, thread.channelId, thread.rootId));
    }

    void accountAliasesAndViewOrderUpdateIncrementally()
    {
        AccountManager manager;
        const auto initial = topology();
        QVERIFY(initial.validate());
        QVERIFY(manager.load(initial.toJson()));
        QSignalSpy resets(manager.workspaceTreeModel(),
                          &QAbstractItemModel::modelReset);
        QSignalSpy moved(manager.workspaceTreeModel(),
                         &QAbstractItemModel::rowsMoved);
        QSignalSpy changed(&manager, &AccountManager::layoutChanged);
        auto edited = manager.layout();
        edited.accounts[0].name = QStringLiteral("Work account");
        edited.views[0].accountIds.swapItemsAt(0, 1);
        QString error;
        QVERIFY2(manager.applyLayoutEdits(edited, &error), qPrintable(error));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(moved.count(), 1);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(manager.layout().account(QStringLiteral("a"))->name,
                 QStringLiteral("Work account"));
        const QModelIndex profile = manager.workspaceTreeModel()->index(0, 0);
        const QModelIndex combined = manager.workspaceTreeModel()->index(0, 0, profile);
        const QModelIndex firstServer = manager.workspaceTreeModel()->index(0, 0, combined);
        QCOMPARE(firstServer.data(WorkspaceTreeModel::AccountIdRole).toString(),
                 QStringLiteral("b"));
    }

    void removingServerFromViewDiscardsOnlyItsNavigation()
    {
        AccountManager manager;
        QVERIFY(manager.load(topology().toJson()));
        auto* session = manager.viewSession(QStringLiteral("combined"));
        QVERIFY(session);
        ViewNavigationSession::Location alpha;
        alpha.accountId = QStringLiteral("a");
        alpha.channelId = QStringLiteral("channel");
        ViewNavigationSession::Location beta = alpha;
        beta.accountId = QStringLiteral("b");
        QVERIFY(Test::appendViewTab(*session, alpha));
        QVERIFY(Test::appendViewTab(*session, beta));
        QSignalSpy reset(session, &QAbstractItemModel::modelReset);
        QSignalSpy removed(session, &QAbstractItemModel::rowsRemoved);

        auto edited = manager.layout();
        edited.views[0].accountIds.removeAll(QStringLiteral("a"));
        QString error;
        QVERIFY2(manager.applyLayoutEdits(edited, &error), qPrintable(error));
        QCOMPARE(reset.count(), 0);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(session->rowCount(), 1);
        QCOMPARE(session->tabs().at(0)->accountId, QStringLiteral("b"));
        QVERIFY(!Test::appendViewTab(*session, alpha));
        QCOMPARE(manager.viewSession(QStringLiteral("second"))->rowCount(), 0);
    }

    void verifiedRemoteAccountIdentityCannotBeEditedFromLayout()
    {
        AccountManager manager;
        QVERIFY(manager.load(topology().toJson()));
        auto edited = manager.layout();
        edited.accounts[0].serverBaseUrl = QStringLiteral("https://unrelated.example.org");
        QString error;
        QSignalSpy changed(&manager, &AccountManager::layoutChanged);
        QVERIFY(!manager.applyLayoutEdits(edited, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(changed.count(), 0);
        QCOMPARE(manager.layout().account(QStringLiteral("a"))->serverBaseUrl,
                 QStringLiteral("https://one.example.org"));
    }

    void invalidViewMembershipDoesNotChangeCatalog()
    {
        AccountManager manager;
        QVERIFY(manager.load(topology().toJson()));
        auto edited = manager.layout();
        edited.views[0].accountIds.clear();
        QString error;
        QSignalSpy resets(manager.workspaceTreeModel(),
                          &QAbstractItemModel::modelReset);
        QVERIFY(!manager.applyLayoutEdits(edited, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(manager.layout().views[0].accountIds.size(), 2);
        QCOMPARE(resets.count(), 0);
    }

    void layoutEditorShowsAllAccountsAndEditsMembershipInOneDialog()
    {
        auto initial = topology();
        initial.profiles = {
            {QStringLiteral("first-profile"), QStringLiteral("Alpha"), {QStringLiteral("a")}},
            {QStringLiteral("second-profile"), QStringLiteral("Beta"), {QStringLiteral("b")}}
        };
        initial.views = {
            {QStringLiteral("first-view"), QStringLiteral("first-profile"),
             QStringLiteral("Alpha"), {QStringLiteral("a")}},
            {QStringLiteral("second-view"), QStringLiteral("second-profile"),
             QStringLiteral("Beta"), {QStringLiteral("b")}}
        };
        initial.activeViewId = QStringLiteral("first-view");
        AccountManager manager;
        QVERIFY(manager.load(initial.toJson()));
        ServersSidebarPage page(manager);
        auto* edit = page.findChild<QAbstractButton*>(QStringLiteral("serversEditLayout"));
        QVERIFY(edit);
        QSignalSpy changed(&manager, &AccountManager::layoutChanged);
        for (bool save : {false, true}) {
            QTimer::singleShot(0, &page, [&] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                // Close on an early assertion failure, too.
                QTimer::singleShot(0, dialog, &QDialog::reject);
                auto* profiles = dialog->findChild<QComboBox*>(
                    QStringLiteral("serverLayoutProfiles"));
                auto* connected = dialog->findChild<QListWidget*>(
                    QStringLiteral("serverLayoutProfileMembers"));
                auto* visible = dialog->findChild<QListWidget*>(
                    QStringLiteral("serverLayoutMembers"));
                QVERIFY(profiles);
                QVERIFY(connected);
                QVERIFY(visible);
                QCOMPARE(connected->count(), 2);
                QCOMPARE(visible->count(), 1);
                profiles->setCurrentIndex(profiles->findData(QStringLiteral("second-profile")));
                QCOMPARE(connected->count(), 2);
                QCOMPARE(connected->item(0)->data(Qt::UserRole).toString(), QStringLiteral("a"));
                QCOMPARE(connected->item(0)->checkState(), Qt::Unchecked);
                QCOMPARE(visible->count(), 1);
                connected->item(0)->setCheckState(Qt::Checked);
                QCOMPARE(visible->count(), 2);
                QCOMPARE(visible->item(0)->data(Qt::UserRole).toString(), QStringLiteral("b"));
                QCOMPARE(visible->item(1)->checkState(), Qt::Unchecked);
                visible->item(1)->setCheckState(Qt::Checked);
                QCOMPARE(manager.layout().toJson(), initial.toJson());
                QCOMPARE(changed.count(), 0);
                if (save) {
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    QVERIFY(buttons);
                    buttons->button(QDialogButtonBox::Save)->click();
                }
            });
            edit->click();
            if (!save)
                QCOMPARE(manager.layout().toJson(), initial.toJson());
        }
        QCOMPARE(changed.count(), 1);
        QCOMPARE(manager.layout().profiles[1].accountIds,
                 (QStringList{QStringLiteral("b"), QStringLiteral("a")}));
        QCOMPARE(manager.layout().views[1].accountIds,
                 (QStringList{QStringLiteral("b"), QStringLiteral("a")}));
        QCOMPARE(manager.layout().activeViewId, initial.activeViewId);
    }

    void inlineServerActionsHandleClicksWithoutOpeningServer()
    {
        AccountManager manager;
        QVERIFY(manager.load(topology().toJson()));
        ServersSidebarPage page(manager);
        page.resize(350, 450);
        page.show();
        QCoreApplication::processEvents();
        auto* tree = page.findChild<QTreeView*>(
            QStringLiteral("serversWorkspaceTree"));
        QVERIFY(tree);
        const QModelIndex profile = tree->model()->index(0, 0);
        const QModelIndex view = tree->model()->index(0, 0, profile);
        const QModelIndex server = tree->model()->index(0, 0, view);
        QVERIFY(server.isValid());
        QCOMPARE(server.data(WorkspaceTreeModel::NodeKindRole).toInt(),
                 int(WorkspaceTreeModel::AccountNode));
        const QRect row = tree->visualRect(server);
        QVERIFY(row.width() >= 60);
        QVERIFY(row.height() > 0);
        QSignalSpy settings(&page, &ServersSidebarPage::serverSettingsRequested);
        QSignalSpy connectRequested(&page, &ServersSidebarPage::retryRequested);
        QSignalSpy openRequested(&page, &ServersSidebarPage::viewOpenRequested);
        auto* account = manager.account(server.data(WorkspaceTreeModel::AccountIdRole).toString());
        QVERIFY(account);
        QSignalSpy stateChanged(account, &Account::stateChanged);
        QObject::connect(&page, &ServersSidebarPage::serverSettingsRequested, &manager,
                         [&manager, account](const QString& id) {
            QCOMPARE(manager.beginAccountEdit(id), account);
        });
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(row.right() - 15, row.center().y()));
        QCOMPARE(settings.count(), 1);
        QCOMPARE(openRequested.count(), 0);
        QCOMPARE(account->state(), AccountConnectionState::Disconnected);
        QCOMPARE(stateChanged.count(), 0);
        QCOMPARE(server.data(WorkspaceTreeModel::ConnectionStateRole).toInt(),
                 int(AccountConnectionState::Disconnected));
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(row.right() - 45, row.center().y()));
        QCOMPARE(connectRequested.count(), 1);
        QCOMPARE(openRequested.count(), 0);

        // The same account occurs in two views. Opening a server row must
        // select that exact view, not the first/current view containing it.
        QVERIFY(manager.activateView(QStringLiteral("second")));
        QObject::connect(&page, &ServersSidebarPage::viewOpenRequested, &manager,
                         [&manager](const QString& viewId, const QString& accountId) {
            QVERIFY(manager.activateView(viewId, accountId));
        });
        const QModelIndex combinedBeta = tree->model()->index(1, 0, view);
        const QRect betaRow = tree->visualRect(combinedBeta);
        QVERIFY(betaRow.height() > 0);
        tree->setCurrentIndex(combinedBeta);
        QVERIFY(QMetaObject::invokeMethod(tree, "doubleClicked", Qt::DirectConnection,
                                         Q_ARG(QModelIndex, combinedBeta)));
        QCOMPARE(openRequested.count(), 1);
        QCOMPARE(openRequested.at(0).at(0).toString(), QStringLiteral("combined"));
        QCOMPARE(openRequested.at(0).at(1).toString(), QStringLiteral("b"));
        QCOMPARE(manager.activeViewId(), QStringLiteral("combined"));
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("b"));
        QVERIFY(!manager.activateView(QStringLiteral("second"), QStringLiteral("a")));
        QCOMPARE(manager.activeViewId(), QStringLiteral("combined"));

        const QModelIndex secondView = tree->model()->index(1, 0, profile);
        const QModelIndex secondBeta = tree->model()->index(0, 0, secondView);
        tree->setCurrentIndex(secondBeta);
        QVERIFY(QMetaObject::invokeMethod(tree, "doubleClicked", Qt::DirectConnection,
                                         Q_ARG(QModelIndex, secondBeta)));
        QCOMPARE(manager.activeViewId(), QStringLiteral("second"));
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("b"));
    }

    void serversPageUsesSharedTreeAndProvidesLayoutControls()
    {
        AccountManager manager;
        QVERIFY(manager.load(topology().toJson()));
        ServersSidebarPage page(manager);
        auto* tree = page.findChild<QTreeView*>(QStringLiteral("serversWorkspaceTree"));
        QVERIFY(tree);
        QCOMPARE(tree->model(), manager.workspaceTreeModel());
        QCOMPARE(tree->frameShape(), QFrame::NoFrame);
        QCOMPARE(tree->model()->rowCount(), 1);
        auto* layouts = page.findChild<QAbstractButton*>(QStringLiteral("serversEditLayout"));
        auto* add = page.findChild<QAbstractButton*>(QStringLiteral("serversAdd"));
        auto* toolbar = page.findChild<QWidget*>(QStringLiteral("serversToolbar"));
        QVERIFY(layouts);
        QVERIFY(add);
        QVERIFY(toolbar);
        // The layout assigns the toolbar height when the page is shown.
        page.show();
        QTRY_COMPARE(toolbar->height(), 34);
        QCOMPARE(page.layout()->count(), 2); // Toolbar + tree; no footer controls.
        QVERIFY(add->text().isEmpty());
        QVERIFY(layouts->text().isEmpty());
        QCOMPARE(add->iconSize(), QSize(20, 20));
        QCOMPARE(layouts->iconSize(), QSize(20, 20));
        QVERIFY(!page.findChild<QPushButton*>(QStringLiteral("serversOpen")));
        QVERIFY(!page.findChild<QPushButton*>(QStringLiteral("serversSettings")));
        QVERIFY(!page.findChild<QPushButton*>(QStringLiteral("serversConnect")));
        QSignalSpy addRequested(&page, &ServersSidebarPage::addServerRequested);
        add->click();
        QCOMPARE(addRequested.count(), 1);
    }
};

QTEST_MAIN(AccountWorkspaceEditTest)
#include "AccountWorkspaceEditTest.moc"
