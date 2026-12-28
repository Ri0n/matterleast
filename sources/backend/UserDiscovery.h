#pragma once

#include <QMap>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include "UserProfileService.h"

namespace Mattermost {

class UserDiscovery final : public QObject {
    Q_OBJECT
public:
    enum class Mode { UserSelection, ConversationPicker, ChannelMembers };
    static constexpr int MaxRemoteGroupParticipants = 7;
    struct Candidate {
        const BackendUser* user;
        bool disabled;
        QString conversationId;
    };
    struct Group {
        QString id;
        QString displayName;
        QStringList participants;
    };
    struct Projection {
        QVector<Candidate> users;
        QVector<Group> groups;
    };

    UserDiscovery(Backend& backend, UserSearchOptions options, Mode mode,
                  QObject* parent = nullptr);
    bool active() const { return active_; }
    void setSearchText(const QString& text);
    void cancelSearch();
    void deactivate();
    Projection project(const QSet<QString>& selected, const QSet<QString>& disabled);
    QStringList participantIdsForChannel(const BackendChannel& channel) const;
    void ensureGroupParticipants(BackendChannel& channel, std::function<void()> callback = {});
    static bool exactlyMatches(const QSet<QString>& selected, const QStringList& participants);
    struct Actions {
        bool open = false;
        bool create = false;
        bool canCreate = false;
        bool tooMany = false;
    };
    static Actions actions(const QSet<QString>& selected, const QString& conversationId,
                           const QStringList& participants, const QString& userId);
    void createConversation(QStringList userIds, std::function<void(QString)> done,
                            std::function<void(const QString&)> failed = {});

signals:
    void resultsChanged();
    void membersIdentified(const QSet<QString>& ids);
    void groupParticipantsChanged();
    void retired();

private:
    void retire();
    void performSearch();
    bool matchesSearch(const BackendUser& user) const;
    bool matchesSearch(const BackendChannel& channel) const;

    Backend& backend;
    const UserSearchOptions searchOptions;
    const Mode mode;
    QTimer searchTimer;
    QString searchTerm;
    QStringList directoryUsers;
    quint64 searchGeneration = 0;
    bool active_ = true;
    QVector<const BackendUser*> lastServerUsers;
    QSet<QString> hydratedGroupChannels;
    QSet<QString> pendingGroupMemberLoads;
    QMap<QString, QVector<std::function<void()>>> groupMemberWaiters;
};

} // namespace Mattermost
