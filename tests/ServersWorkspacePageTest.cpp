#include <QtTest>
#include <QAbstractItemModel>
#include <QMenu>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTimer>
#include <QLineEdit>
#include <QPushButton>
#include <QAbstractButton>
#include <QTabWidget>
#include <QTcpServer>
#include <QSystemTrayIcon>
#include <QTreeView>
#include <QStandardItemModel>
#include <QScopeGuard>
#include "ui/FocusColor.h"

#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "login/LoginDialog.h"
#include "mainwindow.h"
#include "ui/ServersSidebarPage.h"
#include "workspaces/WorkspaceTreeModel.h"

using namespace Mattermost;

class ServersWorkspacePageTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("servers-workspace-page-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

    void noServerStillHasTheMainWindowServersTab()
    {
        AccountManager accounts;
        QVERIFY(accounts.load({}));
        QSystemTrayIcon tray;
        MainWindow page(nullptr, tray);
        page.installServersSidebar(accounts);
        page.showServersSidebar();
        auto* tabs = page.findChild<QTabWidget*>(
            QStringLiteral("sidebarTabs"));
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->tabText(2), QStringLiteral("Activity"));
        QCOMPARE(tabs->tabText(0), QString());
        QVERIFY(!tabs->tabIcon(0).isNull());
        QCOMPARE(tabs->tabText(1), QStringLiteral("Channels"));
        QCOMPARE(tabs->currentIndex(), 0);

        auto* tree = page.findChild<QTreeView*>(
            QStringLiteral("serversWorkspaceTree"));
        QVERIFY(tree);
        auto* toolbar = tabs->findChild<QWidget*>("serversToolbar");
        auto* activity = tabs->findChild<QWidget*>("activityFilterToolbar");
        auto* list = tabs->findChild<QAbstractItemView*>("unreadSidebarList");
        QVERIFY(toolbar && activity && list);
        page.show();
        QTRY_COMPARE(toolbar->height(), activity->height());
        QCOMPARE(toolbar->width(), tabs->currentWidget()->width());
        QCOMPARE(tree->geometry().top(), toolbar->geometry().bottom() + 1);
        QCOMPARE(toolbar->palette().window(), activity->palette().window());
        QCOMPARE(tree->viewport()->palette().base(), list->viewport()->palette().base());
        QCOMPARE(tree->model(), accounts.workspaceTreeModel());
        QCOMPARE(tree->model()->rowCount(), 0);

        QSignalSpy add(&page, &MainWindow::addServerRequested);
        auto* button = page.findChild<QAbstractButton*>(
            QStringLiteral("serversAdd"));
        QVERIFY(button);
        QVERIFY(button->text().isEmpty());
        QCOMPARE(button->iconSize(), QSize(20, 20)); // qrc icons live in the app binary.
        button->click();
        QCOMPARE(add.count(), 1);
    }

    void serverToolbarFitsResizedActions()
    {
        AccountManager accounts;
        QVERIFY(accounts.load({}));
        ServersSidebarPage page(accounts);
        page.resize(300, 480);
        page.show();
        auto* toolbar = page.findChild<QWidget*>(QStringLiteral("serversToolbar"));
        QVERIFY(toolbar);
        auto* add = toolbar->findChild<QAbstractButton*>(QStringLiteral("serversAdd"));
        auto* edit = toolbar->findChild<QAbstractButton*>(QStringLiteral("serversEditLayout"));
        QVERIFY(add && edit);
        for (const int height : {28, 52, 28}) {
            add->setFixedSize(height + 2, height);
            edit->setFixedSize(height, height);
            QTRY_COMPARE(toolbar->height(), height + 6);
            QTRY_VERIFY(toolbar->rect().contains(add->geometry()));
            QTRY_VERIFY(toolbar->rect().contains(edit->geometry()));
        }
    }

    void serverRowColors()
    {
        AccountManager accounts;
        QVERIFY(accounts.load({}));
        QStandardItemModel model;
        model.appendRow(new QStandardItem(QStringLiteral("View A")));
        ServersSidebarPage page(accounts);
        auto* tree = page.findChild<QTreeView*>("serversWorkspaceTree");
        QVERIFY(tree);
        tree->setModel(&model);
        const auto saved = selectionColors();
        const auto restore = qScopeGuard([saved] { selectionColors() = saved; });
        auto& colors = selectionColors();
        colors.sidebarHover = QColor("#345678");
        colors.sidebarSelected = QColor("#987654");
        page.resize(260, 300);
        page.show();
        auto* viewport = tree->viewport();
        QTRY_VERIFY(viewport->isVisible());
        const auto row = tree->visualRect(model.index(0, 0));
        const auto pixel = [viewport](int x, int y) {
            return viewport->grab(QRect(x, y, 1, 1)).toImage().pixelColor(0, 0);
        };
        tree->clearSelection();
        QTest::mouseMove(viewport, row.center());
        QTRY_COMPARE_WITH_TIMEOUT(pixel(2, row.center().y()), colors.sidebarHover, 500);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, row.center());
        QTRY_COMPARE_WITH_TIMEOUT(pixel(viewport->width() - 5, row.center().y()), colors.sidebarSelected, 500);
        QCOMPARE(pixel(viewport->width() - 4, row.center().y()), viewport->palette().highlight().color());
        for (const QColor& base : {QColor("#eeeeee"), QColor("#222222")}) {
            QPalette surface;
            surface.setColor(QPalette::Base, base);
            page.applySidebarPalette({}, surface);
            QCOMPARE(pixel(3, viewport->height() - 5), base);
        }
    }

    void saveRestartEditAndRemoveUnverifiedServer()
    {
        AccountManager accounts;
        QVERIFY(accounts.load({}));
        LoginDialog dialog(nullptr);
        dialog.setAttribute(Qt::WA_DeleteOnClose, false);
        dialog.configureNewAccount(accounts);
        dialog.show();
        auto* save = dialog.findChild<QPushButton*>("saveWithoutLogin");
        QVERIFY(save && save->isVisible());
        save->click();
        QVERIFY(accounts.empty());
        QVERIFY(dialog.isVisible());
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const auto endpoint = QStringLiteral("http://127.0.0.1:%1/base").arg(server.serverPort());
        dialog.findChild<QLineEdit*>("domain_lineEdit")->setText(endpoint);
        dialog.findChild<QLineEdit*>("serverDisplayName")->setText("Server A");
        dialog.findChild<QLineEdit*>("username_lineEdit")->setText("user-a");
        save->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QVERIFY(!dialog.submittedNewCredentials());
        QCOMPARE(accounts.allAccounts().size(), 1);
        auto* item = accounts.allAccounts().first();
        QVERIFY(!item->backend() && !item->loginInProgress());
        QVERIFY(item->record()->isConfigured() && !item->record()->hasConnectionIdentity());
        const auto id = item->id();

        AccountManager restored;
        QVERIFY(restored.load(accounts.layout().toJson()));
        ServersSidebarPage page(restored);
        page.resize(320, 480);
        page.show();
        auto* tree = page.findChild<QTreeView*>("serversWorkspaceTree");
        QVERIFY(tree);
        const QPersistentModelIndex row(tree->model()->index(0, 0));
        QCOMPARE(row.data(WorkspaceTreeModel::NodeKindRole).toInt(), int(WorkspaceTreeModel::AccountNode));
        QCOMPARE(row.data(WorkspaceTreeModel::AccountIdRole).toString(), id);
        QCOMPARE(row.data().toString(), QStringLiteral("Server A"));
        QCOMPARE(row.data(WorkspaceTreeModel::ConnectionStateRole).toInt(),
                 int(AccountConnectionState::AuthenticationRequired));
        QVERIFY(row.data(Qt::ToolTipRole).toString().contains(endpoint));
        QSignalSpy edits(&page, &ServersSidebarPage::serverSettingsRequested);
        QSignalSpy resets(tree->model(), &QAbstractItemModel::modelReset);
        QTRY_VERIFY(tree->visualRect(row).isValid());
        auto bounds = tree->visualRect(row);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(bounds.right() - 45, bounds.center().y()));
        QCOMPARE(edits.size(), 1);
        QCOMPARE(edits.first().first().toString(), id);
        auto* target = restored.beginAccountEdit(id);
        QVERIFY(target);
        LoginDialog editor(nullptr, endpoint, "user-a", target);
        editor.setAttribute(Qt::WA_DeleteOnClose, false);
        editor.configureExistingAccount(target->record()->name, {});
        editor.findChild<QLineEdit*>("serverDisplayName")->setText("Server B");
        editor.findChild<QPushButton*>("saveWithoutLogin")->click();
        QCOMPARE(editor.result(), int(QDialog::Accepted));
        QVERIFY(row.isValid());
        QCOMPARE(row.data().toString(), QStringLiteral("Server B"));
        QCOMPARE(resets.size(), 0);

        QTimer::singleShot(0, &page, [&page] {
            auto* menu = page.findChild<QMenu*>();
            QVERIFY(menu);
            menu->close();
            auto* remove = menu->findChild<QAction*>("removeAccount");
            QVERIFY(remove && remove->isEnabled());
            QTimer::singleShot(0, &page, [&page] {
                auto* question = page.findChild<QMessageBox*>();
                QVERIFY(question);
                question->button(QMessageBox::Yes)->click();
            });
            remove->trigger();
        });
        emit tree->customContextMenuRequested(tree->visualRect(row).center());
        QVERIFY(restored.empty());
        QVERIFY(!row.isValid());
        QCOMPARE(tree->model()->rowCount(), 0);
        QCOMPARE(resets.size(), 0);
    }

    void addingServerSubmitsCredentialsWithoutOwningBackend()
    {
        // Keep the dialog's optional login-method probe on loopback too.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const auto endpoint = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        AccountManager accounts;
        LoginDialog dialog(nullptr, endpoint);
        dialog.setAttribute(Qt::WA_DeleteOnClose, false);
        dialog.configureNewAccount(accounts);
        QSignalSpy accepted(&dialog, &QDialog::accepted);
        auto* login = dialog.findChild<QLineEdit*>(
            QStringLiteral("username_lineEdit"));
        auto* password = dialog.findChild<QLineEdit*>(
            QStringLiteral("password_lineEdit"));
        QVERIFY(login);
        QVERIFY(password);
        login->setText(QStringLiteral("tester"));
        password->setText(QStringLiteral("nonsecret-test-password"));
        auto* button = dialog.findChild<QPushButton*>(
            QStringLiteral("login_pushButton"));
        QVERIFY(button);
        button->click();
        QCOMPARE(accepted.count(), 1);
        QVERIFY(password->text().isEmpty());
        QCOMPARE(accounts.allAccounts().size(), 1);
        auto* added = accounts.allAccounts().first();
        QCOMPARE(added->record()->serverBaseUrl, endpoint);
        QVERIFY(added->loginInProgress());
        added->cancelLogin();
    }
};

QTEST_MAIN(ServersWorkspacePageTest)
#include "ServersWorkspacePageTest.moc"
