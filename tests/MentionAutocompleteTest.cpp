#include <QJsonObject>
#include <QtTest>

#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendChannelMember.h"
#include "backend/types/BackendUser.h"
#include "chat-area/outgoing-post/MentionAutocomplete.h"
#include "widgets/TextCompletionRange.h"
#include "backend/emoji/EmojiInfo.h"

using namespace Mattermost;

namespace {

QJsonObject userJson(const QString& id,
                     const QString& username,
                     const QString& firstName = {},
                     const QString& lastName = {},
                     const QString& nickname = {})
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
        {QStringLiteral("nickname"), nickname},
        {QStringLiteral("notify_props"), QJsonObject {}},
        {QStringLiteral("props"), QJsonObject {}},
        {QStringLiteral("timezone"), QJsonObject {}},
    };
}

void addChannelMember(Storage& storage,
                      BackendChannel& channel,
                      const QString& userId)
{
    channel.members.insert(
        userId,
        BackendChannelMember(
            storage,
            QJsonObject {
                {QStringLiteral("user_id"), userId},
                {QStringLiteral("last_viewed_at"), 0},
                {QStringLiteral("msg_count"), 0},
                {QStringLiteral("mention_count"), 0},
                {QStringLiteral("scheme_admin"), false},
            }));
}

} // namespace

class MentionAutocompleteTest : public QObject
{
    Q_OBJECT

private slots:
    void cyrillicPrefixMatchesLatinLoginAtWordBoundary()
    {
        BackendUser user(userJson("u", "unit.test"));
        QVERIFY(mentionUserMatchesPrefix(user, "ТЕСТ"));
        QVERIFY(!mentionUserMatchesPrefix(user, "ест"));
    }

    void completionRangeReplacesTheFullToken()
    {
        const QString text = QStringLiteral("hello @aliXce later");
        const auto range = textCompletionRange(text, 10, {QStringLiteral("@"), QStringLiteral("~")});
        QVERIFY(range.valid());
        QCOMPARE(range.query, QStringLiteral("ali"));
        QCOMPARE(text.mid(range.queryStart, range.queryEnd - range.queryStart), QStringLiteral("aliXce"));
        QVERIFY(!textCompletionRange(QStringLiteral("email@example"), 13, {QStringLiteral("@")}).valid());
    }

    void emojiCompletionPreservesPunctuationAndUsesCanonicalNames()
    {
        const QStringList prefixes{QStringLiteral(":")};
        const QString input = QStringLiteral(":thinking_face:,");
        const auto range = textCompletionRange(input, 6, prefixes);
        QVERIFY(range.valid());
        QCOMPARE(range.query, QStringLiteral("think"));
        QCOMPARE(input.mid(range.queryStart, range.queryEnd - range.queryStart), QStringLiteral("thinking_face:"));
        QVERIFY(!textCompletionRange(input, input.size() - 1, prefixes).valid());
        const auto names = EmojiInfo::matchingNames(QStringLiteral("think"), 25);
        QVERIFY(names.contains(QStringLiteral("thinking_face")));
        QVERIFY(EmojiInfo::matchingNames(QStringLiteral("think"), 1).size() <= 1);
    }

    void matchingUsesMattermostStylePrefixes()
    {
        BackendUser user(userJson(
            QStringLiteral("user-id"),
            QStringLiteral("rick.target-user"),
            QStringLiteral("Alice"),
            QStringLiteral("Example Person"),
            QStringLiteral("The Boss")));

        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("rick")));
        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("target")));
        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("user")));
        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("ali")));
        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("exa")));
        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("person")));
        QVERIFY(mentionUserMatchesPrefix(user, QStringLiteral("boss")));
        QVERIFY(!mentionUserMatchesPrefix(user, QStringLiteral("arget")));
        QVERIFY(!mentionUserMatchesPrefix(user, QStringLiteral("lice")));
    }

    void teamlessMentionContextIsExplicitAndAccountScoped()
    {
        AccountManager manager;
        auto* account = manager.createAccount();
        auto& storage = *account->storage();
        auto* first = storage.addTeam({{"id", "first"}});
        auto* second = storage.addTeam({{"id", "second"}});
        QVERIFY(first && second);
        QVERIFY(storage.addTeamChannel(*first, {{"id", "one"}, {"type", "O"}, {"team_id", "first"},
                                                {"name", "channel-one"}}));
        QVERIFY(storage.addTeamChannel(*second, {{"id", "two"}, {"type", "O"}, {"team_id", "second"},
                                                 {"name", "channel-two"}}));
        BackendChannel foreign(*manager.createAccount()->storage(),
            QJsonObject{{"id", "conversation"}, {"type", "D"}});
        QVERIFY(mentionTeamFor(foreign, "first").isEmpty());
        BackendChannel room(storage, QJsonObject{{"id", "room"}, {"type", "O"}, {"team_id", "first"}});
        QCOMPARE(mentionTeamFor(room, "second"), QStringLiteral("first"));
        for (const auto& type : QStringList{"D", "G"}) {
            BackendChannel channel(storage, QJsonObject{{"id", "conversation"}, {"type", type}});
            QVERIFY(mentionTeamFor(channel, {}).isEmpty());
            QVERIFY(mentionTeamFor(channel, "unknown").isEmpty());
            QCOMPARE(mentionTeamFor(channel, "first"), QStringLiteral("first"));
            ComposerAutocomplete completion(*account, channel, "first", {}, {}, nullptr);
            completion.setQuery("~", "channel");
            const auto before = completion.candidates("~");
            QCOMPARE(before.size(), 1);
            QVERIFY(before.first().insertText.contains("channel-one"));
            completion.setTeamContext("second");
            const auto after = completion.candidates("~");
            QCOMPARE(after.size(), 1);
            QVERIFY(after.first().insertText.contains("channel-two"));
            completion.setTeamContext({});
            QVERIFY(completion.candidates("~").isEmpty());
        }
    }

    void threadPeoplePrecedeChannelMembersAndBroadcasts()
    {
        AccountManager manager;
        auto* account = manager.createAccount();
        Storage& storage = *account->storage();
        BackendChannel channel(storage, QJsonObject{{"id", "channel-a"}, {"type", "O"}});
        for (int i = 0; i < 30; ++i) {
            const auto id = QStringLiteral("member-%1").arg(i);
            QVERIFY(storage.addUser(userJson(id, id)));
            addChannelMember(storage, channel, id);
        }
        for (const auto& id : QStringList{"person-a", "person-b", "person-c"}) {
            QVERIFY(storage.addUser(userJson(id, id)));
            addChannelMember(storage, channel, id);
        }
        channel.addPost({{"id", "root-a"}, {"user_id", "person-a"}, {"channel_id", channel.id},
                         {"participants", QJsonArray{"person-a", "person-b"}}});
        channel.addPost({{"id", "reply-a"}, {"root_id", "root-a"}, {"channel_id", channel.id},
                         {"user_id", "person-c"}});
        ComposerAutocomplete thread(*account, channel, {}, "root-a", {}, nullptr);
        ComposerAutocomplete main(*account, channel, {}, {}, {}, nullptr);
        const auto tokens = [](ComposerAutocomplete& provider, const QString& query) {
            provider.setQuery("@", query);
            QStringList names;
            for (const auto& row : provider.candidates("@"))
                names.append(row.insertText);
            return names;
        };
        const auto names = tokens(thread, {});
        QCOMPARE(names.mid(0, 3), (QStringList{"person-a", "person-b", "person-c"}));
        QCOMPARE(names.count("person-a"), 1);
        QVERIFY(names.at(3).startsWith("member-"));
        QVERIFY(names.indexOf("channel") > 3);
        QVERIFY(tokens(main, {}).first().startsWith("member-"));
        QCOMPARE(tokens(thread, "person-c"), QStringList{"person-c"});
        QCOMPARE(tokens(thread, "here").value(0), QStringLiteral("here"));
    }

    void localCandidatesAreBoundedToChannelMembers()
    {
        Backend backend;
        Storage& storage = backend.getStorage();
        BackendChannel channel(
            storage,
            QJsonObject {
                {QStringLiteral("id"), QStringLiteral("channel-id")},
                {QStringLiteral("type"), QStringLiteral("O")},
            });

        for (int index = 0; index < 40; ++index) {
            const QString id = QStringLiteral("member-%1").arg(index);
            BackendUser* user = storage.addUser(userJson(
                id,
                QStringLiteral("alex.member.%1").arg(index),
                QStringLiteral("Alex"),
                QStringLiteral("Member")));
            QVERIFY(user);
            addChannelMember(storage, channel, id);
        }

        // Populate the global cache with many matching users that are not in the
        // channel. The composer-local path must not enumerate or return them.
        for (int index = 0; index < 1000; ++index) {
            BackendUser* user = storage.addUser(userJson(
                QStringLiteral("global-%1").arg(index),
                QStringLiteral("alex.global.%1").arg(index),
                QStringLiteral("Alex"),
                QStringLiteral("Global")));
            QVERIFY(user);
        }

        const QVector<const BackendUser*> users =
            localMentionUsers(channel, QStringLiteral("alex"), 25);

        QCOMPARE(users.size(), 25);
        for (const BackendUser* user : users) {
            QVERIFY(user);
            QVERIFY(channel.members.contains(user->id));
            QVERIFY(!user->id.startsWith(QStringLiteral("global-")));
        }
    }
};

QTEST_MAIN(MentionAutocompleteTest)
#include "MentionAutocompleteTest.moc"
