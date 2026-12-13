#include <set>

#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QtTest>

#include "backend/Backend.h"
#include "backend/UserDiscovery.h"
#include "backend/types/BackendUser.h"
#include "channel-tree-dialogs/UserListDialog.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "channel-tree-dialogs/DirectoryListWidgets.h"
#include "info-dialogs/UserProfileDialog.h"

using namespace Mattermost;

namespace {

QJsonObject userJson(const QString& id,
                     const QString& username,
                     const QString& firstName,
                     const QString& lastName)
{
    return QJsonObject {
        {QStringLiteral("id"), id},
        {QStringLiteral("create_at"), 1},
        {QStringLiteral("update_at"), 1},
        {QStringLiteral("delete_at"), 0},
        {QStringLiteral("username"), username},
        {QStringLiteral("email"), username + QStringLiteral("@example.invalid")},
        {QStringLiteral("first_name"), firstName},
        {QStringLiteral("last_name"), lastName},
        {QStringLiteral("nickname"), QString()},
        {QStringLiteral("notify_props"), QJsonObject {}},
        {QStringLiteral("props"), QJsonObject {}},
        {QStringLiteral("timezone"), QJsonObject {}},
    };
}

FilterListDialogConfig dialogConfig()
{
    FilterListDialogConfig config;
    config.title = QStringLiteral("People");
    config.description = QStringLiteral("People");
    config.filterLabelText = QStringLiteral("Search");
    config.buttons = QDialogButtonBox::NoButton;
    return config;
}

class TestUserListDialog final : public UserListDialog
{
public:
    explicit TestUserListDialog(QWidget* parent = nullptr)
        : UserListDialog(parent)
    {
    }

    using UserListDialog::create;
};

} // namespace

class UserSearchDialogTest : public QObject
{
    Q_OBJECT

private slots:
    void rebuildClearsHiddenRowState()
    {
        BackendUser alice(userJson(
            QStringLiteral("alice-id"),
            QStringLiteral("alice"),
            QStringLiteral("Alice"),
            QStringLiteral("Example")));
        BackendUser bob(userJson(
            QStringLiteral("bob-id"),
            QStringLiteral("bob"),
            QStringLiteral("Bob"),
            QStringLiteral("Example")));

        std::set<UserListEntry> entries {
            UserListEntry(&alice),
            UserListEntry(&bob),
        };

        TestUserListDialog dialog;
        dialog.create(dialogConfig(), entries,
                      {QStringLiteral("Full Name"), QStringLiteral("Status")});

        auto* table = dialog.findChild<QListWidget*>(QStringLiteral("listWidget"));
        QVERIFY(table);
        QCOMPARE(table->count(), 2);
        dialog.resize(500, 400);
        dialog.show();
        const auto avatar = DirectoryItemDelegate::avatarRect(table->visualItemRect(table->item(0)));
        const auto selectedBefore = table->selectedItems();
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, avatar.center());
        QTRY_VERIFY(dialog.findChild<UserProfileDialog*>());
        dialog.findChild<UserProfileDialog*>()->close();
        QCOMPARE(table->selectedItems(), selectedBefore);

        table->item(0)->setHidden(true);
        QVERIFY(table->item(0)->isHidden());

        dialog.create(dialogConfig(), entries,
                      {QStringLiteral("Full Name"), QStringLiteral("Status")});

        QCOMPARE(table->count(), 2);
        QVERIFY(!table->item(0)->isHidden());
        QVERIFY(!table->item(1)->isHidden());
    }

    void participantMatchingDoesNotOpenSupersetGroup()
    {
        const QSet<QString> selected{QStringLiteral("alice"), QStringLiteral("bob")};
        const auto superset = UserDiscovery::actions(selected, QStringLiteral("gm"),
            {"alice", "bob", "charlie"}, {});
        QVERIFY(!superset.open);
        QVERIFY(superset.canCreate);
        const auto exact = UserDiscovery::actions(selected, QStringLiteral("gm"),
            {"bob", "alice"}, {});
        QVERIFY(exact.open);
        QVERIFY(!exact.create);
        const QSet<QString> tooMany{"a", "b", "c", "d", "e", "f", "g", "h"};
        const auto oversized = UserDiscovery::actions(tooMany, {}, {}, {});
        QVERIFY(oversized.create);
        QVERIFY(oversized.tooMany);
        QVERIFY(!oversized.canCreate);
    }

    void usernameMatchSurvivesFourthCharacter()
    {
        Backend backend;
        auto& storage = backend.getStorage();
        storage.addUser(
            userJson(QStringLiteral("self-id"),
                     QStringLiteral("self"),
                     QStringLiteral("Self"),
                     QStringLiteral("User")),
            true);
        BackendUser* remote = storage.addUser(
            userJson(QStringLiteral("remote-id"),
                     QStringLiteral("rionuser"),
                     QStringLiteral("Alice"),
                     QStringLiteral("Example")));
        QVERIFY(remote);

        // UserSearchDialog only needs the key to treat this as an existing DM
        // while rendering; the channel pointer is not dereferenced during search.
        storage.directChannelsByUser.insert(remote->id, nullptr);

        UserDiscovery discovery(backend, {}, UserDiscovery::Mode::ConversationPicker);
        discovery.setSearchText(QStringLiteral("rion"));
        const auto projection = discovery.project({}, {});
        QCOMPARE(projection.users.size(), 1);
        QCOMPARE(projection.users.first().user, static_cast<const BackendUser*>(remote));
        discovery.cancelSearch();

        UserSearchOptions options;
        UserSearchDialog dialog(backend, dialogConfig(), options);

        auto* edit = dialog.findChild<QLineEdit*>(QStringLiteral("filterLineEdit"));
        auto* table = dialog.findChild<QListWidget*>(QStringLiteral("listWidget"));
        QVERIFY(edit);
        QVERIFY(table);

        // The query matches username/email but not the visible "Alice Example"
        // cell. The old generic FilterListDialog path hid the row by column 0.
        QTest::keyClicks(edit, QStringLiteral("rion"));

        QCOMPARE(edit->text(), QStringLiteral("rion"));
        QCOMPARE(table->count(), 1);
        QVERIFY(!table->item(0)->isHidden());
        QVERIFY(table->item(0));
        QCOMPARE(table->item(0)->text(), QStringLiteral("Alice Example"));
    }
};

QTEST_MAIN(UserSearchDialogTest)
#include "UserSearchDialogTest.moc"
