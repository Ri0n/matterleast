#pragma once

#include <optional>

#include <QByteArray>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace Mattermost {

// Pure persisted workspace topology. No Backend, widgets or credentials.
// The same account ID can be used by multiple profiles and multiple views.
class WorkspaceLayout final
{
public:
    struct SavedSearch {
        QString id;
        QString name;
        QString terms;
        QString teamId; // Empty means all teams of the owning account.
        bool operator==(const SavedSearch& other) const
        {
            return id == other.id && name == other.name && terms == other.terms && teamId == other.teamId;
        }
    };
    struct Account {
        QString id;             // Stable local identity across restarts.
        QString name;           // Display label, not a network identity.
        QString serverBaseUrl = {};  // Non-secret origin including installation path.
        QString serverUserId = {};   // Server-assigned account ID.
        QString loginName = {};      // Username/email for keyring lookup.
        QVector<SavedSearch> savedSearches = {}; // Last known server state plus local pending changes.
        QJsonObject pendingSavedSearches = {}; // ID -> encoded value, or null for deletion.

        QStringList mirrors = {};

        // Explicit edits await authentication. Only the verified fields above
        // may identify a token, local cache or live account.
        QString configuredServerBaseUrl = {};
        QString configuredLoginName = {};
        QStringList configuredMirrors = {};

        bool hasPendingConfiguration() const { return !configuredServerBaseUrl.isEmpty(); }
        QString connectionServer() const { return hasPendingConfiguration() ? configuredServerBaseUrl : serverBaseUrl; }
        QString connectionLogin() const { return hasPendingConfiguration() ? configuredLoginName : loginName; }
        QStringList connectionMirrors() const { return hasPendingConfiguration() ? configuredMirrors : mirrors; }
        void clearPendingConfiguration()
        {
            configuredServerBaseUrl.clear();
            configuredLoginName.clear();
            configuredMirrors.clear();
        }

        // Imported v1 accounts have no connection metadata yet.
        bool hasConnectionIdentity() const
        {
            return !serverBaseUrl.isEmpty() && !serverUserId.isEmpty()
                && !loginName.isEmpty();
        }
    };
    static std::optional<QStringList> parseMirrors(const QString& text);
    struct Profile {
        QString id;
        QString name;
        QStringList accountIds; // All sessions kept connected.
    };
    struct View {
        QString id;
        QString profileId;
        QString name;
        QStringList accountIds; // Visible subset of profile accounts.
        // Shared DM/GM sorting is view-local and never written to a server's
        // Direct Messages category. A singleton view ignores this setting.
        QString directMessagesSorting = QStringLiteral("recent");
        QJsonObject sidebarCollapsed = {}; // Local branch overrides, keyed by semantic identity.
    };
    struct Transition {
        QString targetProfileId;
        QString targetViewId;
        QStringList disconnectAccountIds;
        QStringList connectAccountIds;
        QStringList visibleAccountIds;
    };

    QVector<Account> accounts;
    QVector<Profile> profiles;
    QVector<View> views;
    QString activeViewId;

    bool validate(QString* error = nullptr) const;

    // A plan is declarative: the caller disconnects before connecting and
    // reports transport errors separately. This method never changes state.
    std::optional<Transition> transitionTo(const QString& viewId) const;

    // Select the desired view only; does not start/stop any connection.
    bool selectView(const QString& viewId);

    // Pure, transactional catalog operations. They create no network clients,
    // widgets or account managers; the runtime AccountManager owns that state.
    const Account* account(const QString& accountId) const;
    QStringList activeProfileAccountIds() const;
    bool saveSearch(const QString& accountId, const QString& teamId,
                    const QString& terms, const QString& name);
    bool removeSavedSearch(const QString& accountId, const QString& searchId);
    static QString savedSearchCategory() { return QStringLiteral("matterleast_saved_searches"); }
    bool applySavedSearchPreferences(const QString& accountId, const QJsonArray& preferences,
                                     bool snapshot, bool deleted = false);
    bool acknowledgeSavedSearch(const QString& accountId, const QString& searchId, const QJsonValue& value);
    // Return no account if the origin is ambiguous anywhere in the catalog.
    const Account* uniqueAccountForServer(const QString& serverBaseUrl) const;
    bool configureAccount(const QString& id, const QString& server, const QString& login,
                          const QString& displayName, const QStringList& mirrors);
    bool removeConfiguredAccount(const QString& id);
    QString upsertAuthenticatedAccount(const QString& serverBaseUrl,
                                       const QString& serverUserId,
                                       const QString& loginName,
                                       const QString& displayName,
                                       const QString& newId = {});
    bool resolveUnconfiguredAccount(const QString& accountId,
                                    const QString& serverBaseUrl,
                                    const QString& serverUserId,
                                    const QString& loginName);
    bool selectAccount(const QString& accountId);

    // Staged editor operations; temporary incomplete memberships are allowed
    // until validateEdit() succeeds. These methods do not touch live sessions.
    QString addProfile(const QString& name, const QString& initialAccountId);
    QString addView(const QString& profileId, const QString& name);
    bool removeProfile(const QString& profileId);
    bool removeView(const QString& viewId);
    bool setProfileMember(const QString& profileId, const QString& accountId, bool included);
    bool setViewMember(const QString& viewId, const QString& accountId, bool included, int position = -1);
    bool moveProfile(const QString& profileId, int offset);
    bool moveView(const QString& viewId, int offset);
    bool moveViewMember(const QString& viewId, const QString& accountId, int offset);
    bool validateEdit(QString* error = nullptr) const;

    // Version 2 adds non-secret remote identity; version 1 remains readable.
    // Tokens and passwords never enter the layout.
    QByteArray toJson() const;
    static std::optional<WorkspaceLayout> fromJson(const QByteArray& json,
                                                    QString* error = nullptr);

private:
    void appendIndependentAccount(const Account& account);
    const Profile* findProfile(const QString& id) const;
    const View* findView(const QString& id) const;
};

} // namespace Mattermost
