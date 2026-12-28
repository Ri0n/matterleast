#include <QtTest>
#include "backend/DirectoryPolicy.h"

#include <QJsonObject>

#include "backend/RecentMentionsPolicy.h"
#include "backend/types/BackendUser.h"

using namespace Mattermost;

namespace {

QJsonObject userJson(qulonglong pictureVersion, qulonglong updateAt,
                     const QString& firstName = QStringLiteral("Alice"))
{
    return QJsonObject {
        {QStringLiteral("id"), QStringLiteral("user-id")},
        {QStringLiteral("create_at"), 1},
        {QStringLiteral("update_at"), static_cast<qint64>(updateAt)},
        {QStringLiteral("delete_at"), 0},
        {QStringLiteral("username"), QStringLiteral("alice")},
        {QStringLiteral("email"), QStringLiteral("alice@example.invalid")},
        {QStringLiteral("first_name"), firstName},
        {QStringLiteral("last_name"), QStringLiteral("Example")},
        {QStringLiteral("last_picture_update"), static_cast<qint64>(pictureVersion)},
        {QStringLiteral("notify_props"), QJsonObject {}},
        {QStringLiteral("props"), QJsonObject {}},
        {QStringLiteral("timezone"), QJsonObject {}},
    };
}

} // namespace

class BackendUserTest : public QObject
{
    Q_OBJECT

private slots:
    void directoryFiltersUseBoundedActiveUserQueries()
    {
        using namespace DirectoryPolicy;
        QVERIFY(dns("unit.example.invalid"));
        QVERIFY(!dns("unit..invalid"));
        QVERIFY(!dns("unit.example.invalid/extra"));
        QVERIFY(exact({}).isEmpty());
        QVERIFY(exact({"user-a", "a*)(cn=*)"}).isEmpty());
        QVERIFY(exact({"u1","u2","u3","u4","u5","u6","u7"}).isEmpty());
        QCOMPARE(escaped(QString::fromUtf8("Я*()\\")), QStringLiteral("\\d0\\af\\2a\\28\\29\\5c"));
        QVERIFY(exact({"user-a"}).contains("userAccountControl:1.2.840.113556.1.4.803:=2"));
        QVERIFY(!exact({"user-a"}).contains('*'));
        QVERIFY(byEmail("unit@example.invalid").contains("(mail="));
        QVERIFY(byEmail("missing-domain").isEmpty());
        QVERIFY(byEmail("a@b@c").isEmpty());
        QVERIFY(!byEmail("a*)(cn=*)@example.invalid").contains("(cn="));
        QVERIFY(prefix("ab", false).isEmpty());
        QVERIFY(prefix("a-b", false).isEmpty());
        QVERIFY(prefix("abc*(", true).isEmpty());
        QVERIFY(prefix("one two three four", true).isEmpty());
        QVERIFY(!prefix("abc", true).contains("description"));
        QVERIFY(!prefix("unit", false).contains("description"));
        QVERIFY(prefix("unit name", true).contains("description=" + escaped("name unit") + "*"));
        QVERIFY(personalName("Internal notes").isEmpty());
        QVERIFY(personalName(QStringLiteral("Тестовый Первый (отдел)")).isEmpty());
        QCOMPARE(personalName(QStringLiteral("Тестовый Первый")), QStringLiteral("Тестовый Первый"));
    }

    void directoryProfileFiltersDuplicates()
    {
        DirectoryPolicy::Profile fields;
        fields.name = "A   USER";
        fields.position = " role a ";
        fields.email = "USER@EXAMPLE.INVALID";
        fields.department = "Role A Group";
        fields.manager = "User A";
        fields.matchedLogin = "user";
        fields.removeDuplicates("User", "A", {}, "user", "user@example.invalid", "Role A");
        QVERIFY(fields.name.isEmpty());
        QVERIFY(fields.position.isEmpty());
        QVERIFY(fields.email.isEmpty());
        QCOMPARE(fields.department, QStringLiteral("Role A Group"));
        QCOMPARE(fields.manager, QStringLiteral("User A"));
        QCOMPARE(fields.matchedLogin, QStringLiteral("user"));
        fields.email = "other@example.invalid";
        fields.removeDuplicates({}, {}, {}, {}, "user@example.invalid", {});
        QCOMPARE(fields.email, QStringLiteral("other@example.invalid"));
    }

    void directoryNameFormatsRespectSourceAndKeepProfilesFull()
    {
        using namespace DirectoryPolicy;
        const QString full = QStringLiteral("Тестовый Первый Второй");
        const QString display = QStringLiteral("User A");
        const QString common = QStringLiteral("Account A");
        QCOMPARE(formatName(full, display, common, Automatic), full);
        QCOMPARE(formatName(full, display, common, Display, Initials), display);
        QCOMPARE(formatName(full, display, common, Common, GivenFirst), common);
        QCOMPARE(formatName({}, display, common, Automatic), display);
        QCOMPARE(formatName({}, {}, common, Automatic), common);
        QCOMPARE(formatName(full, display, common, Russian, FamilyFirst), QStringLiteral("Тестовый Первый"));
        QCOMPARE(formatName(full, display, common, Automatic, GivenFirst), QStringLiteral("Первый Тестовый"));
        QCOMPARE(formatName(full, display, common, Automatic, Initials), QStringLiteral("Тестовый П. В."));
        QCOMPARE(formatName(QStringLiteral("Тестовый Первый"), {}, {}, Russian, Initials),
                 QStringLiteral("Тестовый П."));
    }

    void parsesPictureVersion()
    {
        BackendUser user(userJson(1234, 100));

        QCOMPARE(user.last_picture_update, uint64_t(1234));
        QCOMPARE(user.avatar_picture_update, uint64_t(0));
    }

    void profileUpdateChangesPictureVersionButNotLoadedAvatarVersion()
    {
        BackendUser user(userJson(1234, 100));
        user.avatar = AvatarData(QByteArrayLiteral("opaque encoded bytes"));
        const QString digest = user.avatar.contentDigest();
        user.avatar_picture_update = 1234;

        BackendUser updated(userJson(5678, 200, QStringLiteral("Alicia")));
        QSignalSpy pictureChanged(&user, &BackendUser::onPictureVersionChanged);
        QString changes;
        user.updateFrom(updated, changes);
        QCOMPARE(pictureChanged.count(), 1);
        user.updateFrom(updated, changes);
        QCOMPARE(pictureChanged.count(), 1);

        QCOMPARE(user.last_picture_update, uint64_t(5678));
        QCOMPARE(user.avatar_picture_update, uint64_t(1234));
        QCOMPARE(user.avatar.bytes(), QByteArrayLiteral("opaque encoded bytes"));
        QCOMPARE(user.avatar.contentDigest(), digest);
        QCOMPARE(user.update_at, uint64_t(200));
        QCOMPARE(user.first_name, QStringLiteral("Alicia"));
        QVERIFY(changes.contains(QStringLiteral("last_picture_update")));
    }

    void parsesStringAndBooleanNotificationFlags()
    {
        QJsonObject json = userJson(1234, 100);
        json.insert(QStringLiteral("notify_props"), QJsonObject {
            {QStringLiteral("channel"), QStringLiteral("true")},
            {QStringLiteral("desktop_sound"), QStringLiteral("TRUE")},
            {QStringLiteral("email"), true},
            {QStringLiteral("first_name"), QStringLiteral("true")},
            {QStringLiteral("mention_keys"), QStringLiteral("alpha,,beta")},
        });

        const BackendUser user(json);
        QVERIFY(user.notify_preps.channel);
        QVERIFY(user.notify_preps.desktop_sound);
        QVERIFY(user.notify_preps.email);
        QVERIFY(user.notify_preps.first_name);
        QCOMPARE(user.notify_preps.mention_keys,
                 QStringList({QStringLiteral("alpha"), QStringLiteral("beta")}));
    }

    void recentMentionsUseQuotedPersonalMentionKeys()
    {
        QJsonObject json = userJson(1234, 100);
        json.insert(QStringLiteral("notify_props"), QJsonObject {
            {QStringLiteral("first_name"), QStringLiteral("true")},
            {QStringLiteral("mention_keys"),
             QStringLiteral("custom-hyphen,@channel,@all,@here,@alice")},
        });

        const BackendUser user(json);
        QCOMPARE(RecentMentionsPolicy::searchTerms(user),
                 QStringLiteral("\"custom-hyphen\" \"@alice\" \"Alice\""));
    }
};

QTEST_GUILESS_MAIN(BackendUserTest)

#include "BackendUserTest.moc"
